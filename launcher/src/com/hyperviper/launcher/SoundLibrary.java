// SPDX-License-Identifier: GPL-3.0-or-later
package com.hyperviper.launcher;

import android.content.Context;
import android.database.Cursor;
import android.media.AudioFormat;
import android.media.MediaCodec;
import android.media.MediaExtractor;
import android.media.MediaFormat;
import android.net.Uri;
import android.provider.OpenableColumns;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.Comparator;
import java.util.List;
import java.util.Locale;

/** Imported MP3 files, decoded once to mono 16-bit PCM in the launcher's private folder. */
final class SoundLibrary {
    static final int MAX_SECONDS = 30;
    private static final int MAX_BYTES = 48000 * 2 * MAX_SECONDS;

    static final class Entry {
        String id = "", name = "";
        int rate = 44100;
        long bytes = 0;
    }

    private SoundLibrary() {}

    static File dir(Context context) {
        File d = new File(context.getFilesDir(), "sounds");
        if (!d.exists()) d.mkdirs();
        return d;
    }

    static synchronized List<Entry> list(Context context) {
        List<Entry> out = new ArrayList<>();
        File[] files = dir(context).listFiles();
        if (files == null) return out;
        for (File f : files) {
            String n = f.getName();
            if (!n.endsWith(".pcm")) continue;
            String id = n.substring(0, n.length() - 4);
            Entry e = new Entry();
            e.id = id;
            e.bytes = f.length();
            e.name = readText(new File(dir(context), id + ".name"));
            if (e.name.isEmpty()) e.name = id;
            try {
                e.rate = Integer.parseInt(readText(new File(dir(context), id + ".rate")).trim());
            } catch (NumberFormatException ignored) {
                e.rate = 44100;
            }
            if (e.rate < 4000 || e.rate > 192000) e.rate = 44100;
            out.add(e);
        }
        out.sort(Comparator.comparing(e -> e.name.toLowerCase(Locale.ROOT)));
        return out;
    }

    static File pcmFile(Context context, String id) {
        if (id == null || !id.matches("[A-Za-z0-9_-]+")) return null;
        File f = new File(dir(context), id + ".pcm");
        return f.exists() ? f : null;
    }

    static synchronized void delete(Context context, String id) {
        if (id == null || !id.matches("[A-Za-z0-9_-]+")) return;
        new File(dir(context), id + ".pcm").delete();
        new File(dir(context), id + ".rate").delete();
        new File(dir(context), id + ".name").delete();
    }

    private static String readText(File f) {
        try {
            return new String(Files.readAllBytes(f.toPath()), StandardCharsets.UTF_8);
        } catch (IOException e) {
            return "";
        }
    }

    private static String displayName(Context context, Uri uri) {
        try (Cursor c = context.getContentResolver().query(uri, new String[] {OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (c != null && c.moveToFirst()) {
                String s = c.getString(0);
                if (s != null && !s.trim().isEmpty()) return s.trim();
            }
        } catch (Exception ignored) {
            // fall back to the last part of the URI
        }
        String last = uri.getLastPathSegment();
        return last == null || last.trim().isEmpty() ? "sound.mp3" : last;
    }

    private static String cleanName(String s) {
        StringBuilder b = new StringBuilder();
        for (int i = 0; i < s.length() && b.length() < 40; i++) {
            char c = s.charAt(i);
            if (c == '.' && i > 0 && s.substring(i).toLowerCase(Locale.ROOT).matches("\\.(mp3|m4a|wav|ogg|aac|flac)$")) break;
            b.append(c < 32 ? ' ' : c);
        }
        String out = b.toString().trim();
        return out.isEmpty() ? "Sound" : out;
    }

    /** Decodes an audio URI to mono 16-bit PCM. Runs off the main thread. */
    static Entry importUri(Context context, Uri uri) throws IOException {
        String name = cleanName(displayName(context, uri));
        MediaExtractor extractor = new MediaExtractor();
        MediaCodec codec = null;
        try {
            extractor.setDataSource(context, uri, null);
            int track = -1;
            MediaFormat format = null;
            for (int i = 0; i < extractor.getTrackCount(); i++) {
                MediaFormat f = extractor.getTrackFormat(i);
                String mime = f.getString(MediaFormat.KEY_MIME);
                if (mime != null && mime.startsWith("audio/")) {
                    track = i;
                    format = f;
                    break;
                }
            }
            if (track < 0 || format == null) throw new IOException("No audio track in this file.");
            extractor.selectTrack(track);
            String mime = format.getString(MediaFormat.KEY_MIME);
            if (mime == null) throw new IOException("Unknown audio type.");
            codec = MediaCodec.createDecoderByType(mime);
            codec.configure(format, null, null, 0);
            codec.start();

            int rate = format.containsKey(MediaFormat.KEY_SAMPLE_RATE) ? format.getInteger(MediaFormat.KEY_SAMPLE_RATE) : 44100;
            int channels = format.containsKey(MediaFormat.KEY_CHANNEL_COUNT) ? format.getInteger(MediaFormat.KEY_CHANNEL_COUNT) : 1;
            boolean pcmFloat = isFloatEncoding(format);
            ByteArrayOutputStream pcm = new ByteArrayOutputStream();
            MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
            boolean inputDone = false;
            int spins = 0;
            while (++spins < 12000) {
                if (!inputDone) {
                    int in = codec.dequeueInputBuffer(20_000);
                    if (in >= 0) {
                        ByteBuffer buf = codec.getInputBuffer(in);
                        int size = buf == null ? -1 : extractor.readSampleData(buf, 0);
                        if (size < 0) {
                            codec.queueInputBuffer(in, 0, 0, 0, MediaCodec.BUFFER_FLAG_END_OF_STREAM);
                            inputDone = true;
                        } else {
                            codec.queueInputBuffer(in, 0, size, extractor.getSampleTime(), 0);
                            extractor.advance();
                        }
                    }
                }
                int out = codec.dequeueOutputBuffer(info, 20_000);
                if (out == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) {
                    MediaFormat now = codec.getOutputFormat();
                    if (now.containsKey(MediaFormat.KEY_SAMPLE_RATE)) rate = now.getInteger(MediaFormat.KEY_SAMPLE_RATE);
                    if (now.containsKey(MediaFormat.KEY_CHANNEL_COUNT)) channels = now.getInteger(MediaFormat.KEY_CHANNEL_COUNT);
                    pcmFloat = isFloatEncoding(now);
                    continue;
                }
                if (out >= 0) {
                    ByteBuffer buf = codec.getOutputBuffer(out);
                    if (buf != null && info.size > 0) {
                        buf.position(info.offset);
                        buf.limit(info.offset + info.size);
                        byte[] data = new byte[info.size];
                        buf.get(data);
                        if (pcmFloat) downmixFloat(data, channels, pcm);
                        else downmix(data, channels, pcm);
                    }
                    codec.releaseOutputBuffer(out, false);
                    if ((info.flags & MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0) break;
                    if (pcm.size() >= MAX_BYTES) break;
                } else if (out == MediaCodec.INFO_TRY_AGAIN_LATER && inputDone) {
                    // keep waiting briefly for the last output buffers
                }
            }
            if (rate < 4000 || rate > 192000) rate = 44100;
            ByteArrayOutputStream limited = pcm;
            if (pcm.size() > MAX_BYTES) {
                limited = new ByteArrayOutputStream(MAX_BYTES);
                limited.write(pcm.toByteArray(), 0, MAX_BYTES);
            }
            if (limited.size() < 64) throw new IOException("This file has no playable audio.");
            String id = Long.toString(System.currentTimeMillis(), 36);
            int extra = 0;
            while (new File(dir(context), id + ".pcm").exists()) id = Long.toString(System.currentTimeMillis(), 36) + "_" + (++extra);
            try (FileOutputStream out = new FileOutputStream(new File(dir(context), id + ".pcm"))) {
                limited.writeTo(out);
            }
            Files.write(new File(dir(context), id + ".rate").toPath(), Integer.toString(rate).getBytes(StandardCharsets.UTF_8));
            Files.write(new File(dir(context), id + ".name").toPath(), name.getBytes(StandardCharsets.UTF_8));
            Entry e = new Entry();
            e.id = id;
            e.name = name;
            e.rate = rate;
            e.bytes = limited.size();
            return e;
        } catch (IllegalArgumentException | IllegalStateException e) {
            throw new IOException("This file could not be decoded: " + e.getMessage());
        } finally {
            if (codec != null) {
                try { codec.stop(); } catch (Exception ignored) {}
                try { codec.release(); } catch (Exception ignored) {}
            }
            try { extractor.release(); } catch (Exception ignored) {}
        }
    }

    private static boolean isFloatEncoding(MediaFormat format) {
        return format.containsKey(MediaFormat.KEY_PCM_ENCODING)
                && format.getInteger(MediaFormat.KEY_PCM_ENCODING) == AudioFormat.ENCODING_PCM_FLOAT;
    }

    // Some decoders hand out 32-bit float frames instead of 16-bit PCM; convert them to mono 16-bit.
    private static void downmixFloat(byte[] data, int channels, ByteArrayOutputStream out) {
        if (channels < 1) channels = 1;
        int frames = data.length / (4 * channels);
        byte[] mono = new byte[frames * 2];
        int p = 0;
        for (int i = 0; i < frames; i++) {
            float sum = 0;
            for (int c = 0; c < channels; c++, p += 4) {
                int bits = (data[p] & 0xFF) | ((data[p + 1] & 0xFF) << 8)
                        | ((data[p + 2] & 0xFF) << 16) | (data[p + 3] << 24);
                sum += Float.intBitsToFloat(bits);
            }
            float avg = sum / channels;
            int s = Math.max(-32768, Math.min(32767, Math.round(avg * 32767f)));
            mono[i * 2] = (byte) s;
            mono[i * 2 + 1] = (byte) (s >> 8);
        }
        out.write(mono, 0, mono.length);
    }

    private static void downmix(byte[] data, int channels, ByteArrayOutputStream out) {
        if (channels <= 1) {
            out.write(data, 0, data.length & ~1);
            return;
        }
        int frames = data.length / (2 * channels);
        java.nio.ByteBuffer in = ByteBuffer.wrap(data).order(ByteOrder.LITTLE_ENDIAN);
        byte[] mono = new byte[frames * 2];
        ByteBuffer res = ByteBuffer.wrap(mono).order(ByteOrder.LITTLE_ENDIAN);
        for (int i = 0; i < frames; i++) {
            int sum = 0;
            for (int c = 0; c < channels; c++) sum += in.getShort();
            res.putShort((short) (sum / channels));
        }
        out.write(mono, 0, mono.length);
    }
}
