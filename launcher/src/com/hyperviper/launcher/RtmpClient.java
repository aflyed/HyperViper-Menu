// SPDX-License-Identifier: GPL-3.0-or-later
package com.hyperviper.launcher;

import java.io.BufferedInputStream;
import java.io.BufferedOutputStream;
import java.io.ByteArrayOutputStream;
import java.io.EOFException;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.InetSocketAddress;
import java.net.Socket;
import java.net.SocketTimeoutException;
import java.nio.charset.StandardCharsets;
import java.security.SecureRandom;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

import javax.net.ssl.SNIHostName;
import javax.net.ssl.SNIServerName;
import javax.net.ssl.SSLParameters;
import javax.net.ssl.SSLSocket;
import javax.net.ssl.SSLSocketFactory;

/**
 * Small RTMP client that publishes one H.264 video stream (no audio) as FLV/AVC tags.
 * Works with plain rtmp:// and TLS rtmps:// servers. It is written from the public RTMP 1.0
 * specification and AMF0 format, with no third-party library.
 *
 * Not verified against live TikTok or YouTube ingest servers from this build environment. The
 * handshake, chunking and connect/publish sequence can be tested against a local fake server.
 */
public final class RtmpClient {
    /** Client to server chunk size. We keep the RTMP default and never send Set Chunk Size. */
    private static final int OUT_CHUNK = 128;
    private static final int CSID_CONTROL = 2;
    private static final int CSID_COMMAND = 3;
    private static final int CSID_VIDEO = 4;

    private static final int MSG_SET_CHUNK_SIZE = 1;
    private static final int MSG_ACK = 3;
    private static final int MSG_USER_CONTROL = 4;
    private static final int MSG_WINDOW_ACK_SIZE = 5;
    private static final int MSG_SET_PEER_BANDWIDTH = 6;
    private static final int MSG_VIDEO = 9;
    private static final int MSG_DATA_AMF0 = 18;
    private static final int MSG_COMMAND_AMF0 = 20;

    private final String host, app, streamName, tcUrl;
    private final boolean tls;
    private final int port;

    private Socket socket;
    private InputStream in;
    private OutputStream out;
    private Reader reader;
    private int streamId;
    private long lastTimestampMs = -1;
    private boolean connected;
    private boolean headerSent;
    private final Object writeLock = new Object();

    /**
     * Splits a full RTMP URL into {scheme, host, port, app, stream}. The stream key is normally
     * appended to the base URL, for example rtmp://a.rtmp.youtube.com/live2/KEY ->
     * host a.rtmp.youtube.com, app live2, stream KEY.
     */
    static String[] splitUrl(String url) {
        if (url == null) throw new IllegalArgumentException("RTMP URL is empty");
        String u = url.trim();
        int sep = u.indexOf("://");
        if (sep < 0) throw new IllegalArgumentException("RTMP URL must start with rtmp:// or rtmps://");
        String scheme = u.substring(0, sep).toLowerCase();
        if (!scheme.equals("rtmp") && !scheme.equals("rtmps"))
            throw new IllegalArgumentException("RTMP URL must start with rtmp:// or rtmps://");
        String rest = u.substring(sep + 3);
        int slash = rest.indexOf('/');
        String authority = slash < 0 ? rest : rest.substring(0, slash);
        String path = slash < 0 ? "" : rest.substring(slash + 1);
        if (authority.isEmpty()) throw new IllegalArgumentException("RTMP URL has no host");
        // Drop user info if someone pasted it, though RTMP URLs rarely have it.
        int at = authority.lastIndexOf('@');
        if (at >= 0) authority = authority.substring(at + 1);
        String host = authority;
        int defaultPort = scheme.equals("rtmps") ? 443 : 1935;
        int port = defaultPort;
        boolean explicitPort = false;
        if (authority.startsWith("[")) {  // IPv6 literal
            int close = authority.indexOf(']');
            if (close < 0) throw new IllegalArgumentException("Bad IPv6 host in RTMP URL");
            host = authority.substring(1, close);
            if (close + 1 < authority.length() && authority.charAt(close + 1) == ':') {
                port = parsePort(authority.substring(close + 2), defaultPort);
                explicitPort = true;
            }
        } else {
            int colon = authority.lastIndexOf(':');
            if (colon >= 0) {
                host = authority.substring(0, colon);
                port = parsePort(authority.substring(colon + 1), defaultPort);
                explicitPort = true;
            }
        }
        if (host.isEmpty()) throw new IllegalArgumentException("RTMP URL has no host");
        // Split the path into app (first non-empty part) and the rest (stream name).
        String[] pieces = path.split("/");
        List<String> clean = new ArrayList<>();
        for (String p : pieces) if (!p.isEmpty()) clean.add(p);
        String app = clean.isEmpty() ? "live" : clean.get(0);
        StringBuilder stream = new StringBuilder();
        for (int i = 1; i < clean.size(); i++) {
            if (stream.length() > 0) stream.append('/');
            stream.append(clean.get(i));
        }
        // tcUrl is the URL of the application, without the stream key.
        String hostForUrl = host.contains(":") ? "[" + host + "]" : host;
        String tcUrl = scheme + "://" + hostForUrl + (explicitPort ? ":" + port : "") + "/" + app;
        return new String[] {scheme, host, Integer.toString(port), app, stream.toString(), tcUrl};
    }

    private static int parsePort(String s, int fallback) {
        if (s.isEmpty()) return fallback;
        try {
            int p = Integer.parseInt(s);
            if (p <= 0 || p > 65535) throw new NumberFormatException();
            return p;
        } catch (NumberFormatException e) {
            throw new IllegalArgumentException("Bad port in RTMP URL: " + s);
        }
    }

    /** Joins a base RTMP URL and a stream key without duplicating slashes. */
    public static String joinUrl(String base, String key) {
        String b = base == null ? "" : base.trim();
        String k = key == null ? "" : key.trim();
        if (k.isEmpty()) return b;
        if (b.isEmpty()) return k;
        while (b.endsWith("/")) b = b.substring(0, b.length() - 1);
        while (k.startsWith("/")) k = k.substring(1);
        return b + "/" + k;
    }

    /**
     * Returns an AVCDecoderConfigurationRecord for the FLV AVC sequence header. MediaCodec
     * normally puts one in csd-0 already; if a device gives Annex B SPS/PPS instead, this builds
     * the record from those NAL units. Returns null when no usable data is present.
     */
    static byte[] normalizeAvcConfig(byte[] csd0, byte[] csd1) {
        if (csd0 == null || csd0.length < 4) return null;
        if (csd0.length >= 7 && csd0[0] == 1) return csd0;
        ByteArrayOutputStream all = new ByteArrayOutputStream();
        all.write(csd0, 0, csd0.length);
        if (csd1 != null) all.write(csd1, 0, csd1.length);
        byte[] b = all.toByteArray();
        byte[] sps = null, pps = null;
        for (byte[] nalu : splitAnnexB(b)) {
            if (nalu.length == 0) continue;
            int type = nalu[0] & 0x1F;
            if (type == 7 && sps == null) sps = nalu;
            else if (type == 8 && pps == null) pps = nalu;
        }
        if (sps == null || pps == null || sps.length < 4) return null;
        byte[] out = new byte[11 + sps.length + pps.length];
        int p = 0;
        out[p++] = 1;                     // configurationVersion
        out[p++] = sps[1];                // AVCProfileIndication
        out[p++] = sps[2];                // profile_compatibility
        out[p++] = sps[3];                // AVCLevelIndication
        out[p++] = (byte) 0xFF;           // lengthSizeMinusOne = 3 (4-byte NALU lengths)
        out[p++] = (byte) 0xE1;           // one SPS
        out[p++] = (byte) ((sps.length >> 8) & 0xFF);
        out[p++] = (byte) (sps.length & 0xFF);
        System.arraycopy(sps, 0, out, p, sps.length);
        p += sps.length;
        out[p++] = 1;                     // one PPS
        out[p++] = (byte) ((pps.length >> 8) & 0xFF);
        out[p++] = (byte) (pps.length & 0xFF);
        System.arraycopy(pps, 0, out, p, pps.length);
        return out;
    }

    private static List<byte[]> splitAnnexB(byte[] b) {
        List<byte[]> nalus = new ArrayList<>();
        int naluStart = -1;
        int i = 0;
        while (i + 2 < b.length) {
            int scLen = 0;
            if (b[i] == 0 && b[i + 1] == 0 && b[i + 2] == 1) scLen = 3;
            else if (i + 3 < b.length && b[i] == 0 && b[i + 1] == 0 && b[i + 2] == 0 && b[i + 3] == 1) scLen = 4;
            if (scLen > 0) {
                if (naluStart >= 0 && i > naluStart) {
                    byte[] nalu = new byte[i - naluStart];
                    System.arraycopy(b, naluStart, nalu, 0, nalu.length);
                    nalus.add(nalu);
                }
                naluStart = i + scLen;
                i += scLen;
            } else {
                i++;
            }
        }
        if (naluStart >= 0 && naluStart < b.length) {
            byte[] nalu = new byte[b.length - naluStart];
            System.arraycopy(b, naluStart, nalu, 0, nalu.length);
            nalus.add(nalu);
        }
        return nalus;
    }

    public RtmpClient(String fullUrl) {
        String[] p = splitUrl(fullUrl);
        tls = p[0].equals("rtmps");
        host = p[1];
        port = Integer.parseInt(p[2]);
        app = p[3];
        streamName = p[4];
        tcUrl = p[5];
        if (streamName.isEmpty()) throw new IllegalArgumentException("RTMP URL has no stream key");
    }

    public synchronized boolean isConnected() {
        return connected && socket != null && socket.isConnected() && !socket.isClosed();
    }

    public String targetDescription() {
        return (tls ? "rtmps://" : "rtmp://") + host + ":" + port + "/" + app + "/(key)";
    }

    private Socket openSocket() throws IOException {
        Socket s;
        if (tls) {
            s = SSLSocketFactory.getDefault().createSocket();
            s.connect(new InetSocketAddress(host, port), 8000);
            SSLSocket ssl = (SSLSocket) s;
            try {
                SSLParameters params = ssl.getSSLParameters();
                params.setEndpointIdentificationAlgorithm("HTTPS");
                try {
                    List<SNIServerName> names = new ArrayList<>();
                    names.add(new SNIHostName(host));
                    params.setServerNames(names);
                } catch (IllegalArgumentException ignored) {
                    // Host is an IP address, so SNI does not apply.
                }
                ssl.setSSLParameters(params);
            } catch (Exception ignored) {
                // Hostname verification is best effort; older TLS stacks may not support it.
            }
            ssl.startHandshake();
        } else {
            s = new Socket();
            s.connect(new InetSocketAddress(host, port), 8000);
        }
        s.setSoTimeout(8000);
        s.setTcpNoDelay(true);
        return s;
    }

    /** Connects, performs the RTMP handshake and publishes the stream. Throws on any error. */
    public synchronized void connect() throws IOException {
        closeQuietly();
        headerSent = false;
        lastTimestampMs = -1;
        Socket s = openSocket();
        socket = s;
        in = new BufferedInputStream(s.getInputStream(), 64 * 1024);
        out = new BufferedOutputStream(s.getOutputStream(), 64 * 1024);
        try {
            handshake();
            reader = new Reader(in);
            Map<String, Object> props = new LinkedHashMap<>();
            props.put("app", app);
            props.put("type", "nonprivate");
            props.put("flashVer", "FMLE/3.0 (compatible; FMSc/1.0)");
            props.put("tcUrl", tcUrl);
            sendCommand(CSID_COMMAND, 0, "connect", 1.0, props);
            waitForResult(1.0, 9000);

            sendCommand(CSID_COMMAND, 0, "releaseStream", 2.0, (Object) null, streamName);
            sendCommand(CSID_COMMAND, 0, "FCPublish", 3.0, (Object) null, streamName);
            sendCommand(CSID_COMMAND, 0, "createStream", 4.0, (Object) null);
            List<Object> result = waitForResult(4.0, 9000);
            double sid = 0;
            for (int i = 2; i < result.size(); i++) {
                if (result.get(i) instanceof Double) {
                    sid = (Double) result.get(i);
                    break;
                }
            }
            if (sid <= 0 || sid > 0x7FFFFFFF) throw new IOException("RTMP server returned an invalid stream id");
            streamId = (int) sid;
            sendCommand(CSID_COMMAND, streamId, "publish", 5.0, (Object) null, streamName, "live");
            // Many servers answer with onStatus NetStream.Publish.Start; wait a little for it, but
            // some just start accepting media. An explicit error is always thrown.
            waitForPublish(2500);
            connected = true;
        } catch (IOException e) {
            closeQuietly();
            throw e;
        } catch (RuntimeException e) {
            closeQuietly();
            throw new IOException("RTMP setup failed: " + e.getMessage(), e);
        }
    }

    private void handshake() throws IOException {
        byte[] c1 = new byte[1536];
        new SecureRandom().nextBytes(c1);
        for (int i = 0; i < 8; i++) c1[i] = 0;  // time = 0, zero field = 0 (simple handshake)
        out.write(0x03);
        out.write(c1);
        out.flush();
        int s0 = in.read();
        if (s0 != 0x03) throw new IOException("RTMP server does not speak RTMP (handshake byte " + s0 + ")");
        byte[] s1 = readFully(1536);
        readFully(1536);  // S2, not checked (simple handshake)
        out.write(s1);    // C2 echoes S1
        out.flush();
    }

    private static byte[] readFully(InputStream in, int n) throws IOException {
        byte[] b = new byte[n];
        int off = 0;
        while (off < n) {
            int r = in.read(b, off, n - off);
            if (r < 0) throw new EOFException("RTMP connection closed during handshake");
            off += r;
        }
        return b;
    }

    private byte[] readFully(int n) throws IOException {
        return readFully(in, n);
    }

    /** Sends metadata and the AVC sequence header (AVCDecoderConfigurationRecord). */
    public synchronized void writeAvcConfig(byte[] avcConfig, int width, int height, int fps) throws IOException {
        if (avcConfig == null || avcConfig.length < 7 || avcConfig[0] != 1)
            throw new IOException("Invalid AVC decoder configuration");
        if (!isConnected()) throw new IOException("RTMP is not connected");
        Map<String, Object> meta = new LinkedHashMap<>();
        meta.put("width", (double) width);
        meta.put("height", (double) height);
        meta.put("framerate", (double) fps);
        meta.put("videocodecid", 7.0);
        meta.put("encoder", "HyperViper Launcher");
        ByteArrayOutputStream data = new ByteArrayOutputStream(128);
        Amf0.writeString(data, "@setDataFrame");
        Amf0.writeString(data, "onMetaData");
        Amf0.writeEcmaArray(data, meta);
        sendMessage(CSID_COMMAND, MSG_DATA_AMF0, streamId, 0, data.toByteArray());
        byte[] payload = new byte[5 + avcConfig.length];
        payload[0] = 0x17;  // key frame, AVC
        payload[1] = 0x00;  // AVC sequence header
        payload[2] = 0;
        payload[3] = 0;
        payload[4] = 0;
        System.arraycopy(avcConfig, 0, payload, 5, avcConfig.length);
        sendMessage(CSID_VIDEO, MSG_VIDEO, streamId, 0, payload);
        lastTimestampMs = 0;
        headerSent = true;
    }

    /**
     * Sends one H.264 access unit in AVCC (length-prefixed NALU) format as MediaCodec produces it.
     * Timestamps are milliseconds and must not go backwards; the first frame should be a keyframe.
     */
    public synchronized void writeVideo(byte[] data, long timestampMs, boolean keyframe) throws IOException {
        if (data == null || data.length == 0) return;
        if (!isConnected() || !headerSent) throw new IOException("RTMP is not ready");
        long ts = Math.max(timestampMs, lastTimestampMs);
        if (ts > 0xFFFFFFL) ts &= 0xFFFFFFL;  // extended timestamps are not implemented (> 4.6 hours)
        if (lastTimestampMs < 0 || ts >= lastTimestampMs) lastTimestampMs = ts;
        byte[] payload = new byte[5 + data.length];
        payload[0] = keyframe ? (byte) 0x17 : (byte) 0x27;  // frame type + codec id 7 (AVC)
        payload[1] = 0x01;  // AVC NALU
        payload[2] = 0;
        payload[3] = 0;
        payload[4] = 0;
        System.arraycopy(data, 0, payload, 5, data.length);
        sendMessage(CSID_VIDEO, MSG_VIDEO, streamId, ts, payload);
    }

    public synchronized void close() {
        closeQuietly();
    }

    private void closeQuietly() {
        connected = false;
        Socket s = socket;
        socket = null;
        if (s != null) {
            try {
                s.close();
            } catch (IOException ignored) {
                // already gone
            }
        }
        in = null;
        out = null;
        reader = null;
    }

    // ---- AMF0 commands ----

    private void sendCommand(int csid, int msgStreamId, String name, Double txn, Object... values) throws IOException {
        ByteArrayOutputStream b = new ByteArrayOutputStream(128);
        Amf0.writeString(b, name);
        if (txn != null) Amf0.writeNumber(b, txn);
        for (Object v : values) Amf0.writeValue(b, v);
        sendMessage(csid, MSG_COMMAND_AMF0, msgStreamId, 0, b.toByteArray());
    }

    private List<Object> waitForResult(double txn, long timeoutMs) throws IOException {
        long deadline = System.currentTimeMillis() + timeoutMs;
        while (true) {
            long left = deadline - System.currentTimeMillis();
            if (left <= 0) throw new IOException("RTMP server did not answer (timeout)");
            Message m = reader.next((int) Math.min(left, 4000));
            if (m == null) continue;
            if (m.typeId != MSG_COMMAND_AMF0 && m.typeId != MSG_DATA_AMF0) continue;
            List<Object> vals;
            try {
                vals = Amf0.decodeAll(m.payload);
            } catch (RuntimeException e) {
                continue;
            }
            if (vals.isEmpty() || !(vals.get(0) instanceof String)) continue;
            String name = (String) vals.get(0);
            double t = vals.size() > 1 && vals.get(1) instanceof Double ? (Double) vals.get(1) : Double.NaN;
            if (name.equals("_error") && (t == txn || Double.isNaN(t)))
                throw new IOException("RTMP server refused the stream: " + describe(vals));
            if (name.equals("_result") && t == txn) return vals;
            if (name.equals("onStatus") && isStatusError(vals))
                throw new IOException("RTMP server error: " + describe(vals));
        }
    }

    private void waitForPublish(long timeoutMs) throws IOException {
        long deadline = System.currentTimeMillis() + timeoutMs;
        while (true) {
            long left = deadline - System.currentTimeMillis();
            if (left <= 0) return;
            Message m = reader.next((int) Math.min(left, 1000));
            if (m == null) continue;
            if (m.typeId != MSG_COMMAND_AMF0) continue;
            List<Object> vals;
            try {
                vals = Amf0.decodeAll(m.payload);
            } catch (RuntimeException e) {
                continue;
            }
            if (vals.isEmpty() || !(vals.get(0) instanceof String)) continue;
            String name = (String) vals.get(0);
            if (name.equals("_error")) throw new IOException("RTMP server refused publish: " + describe(vals));
            if (name.equals("onStatus")) {
                if (isStatusError(vals)) throw new IOException("RTMP publish failed: " + describe(vals));
                String text = describe(vals);
                if (text.contains("Publish.Start") || text.contains("NetStream.Publish.Start")) return;
            }
        }
    }

    @SuppressWarnings("unchecked")
    private static boolean isStatusError(List<Object> vals) {
        for (Object v : vals) {
            if (v instanceof Map) {
                Object level = ((Map<String, Object>) v).get("level");
                if ("error".equals(level)) return true;
            }
        }
        return false;
    }

    @SuppressWarnings("unchecked")
    private static String describe(List<Object> vals) {
        StringBuilder b = new StringBuilder();
        for (Object v : vals) {
            if (v instanceof String) b.append(b.length() > 0 ? " " : "").append(v);
            else if (v instanceof Map) {
                Map<String, Object> m = (Map<String, Object>) v;
                for (String k : new String[] {"code", "level", "description"}) {
                    Object x = m.get(k);
                    if (x != null) b.append(b.length() > 0 ? " " : "").append(k).append('=').append(x);
                }
            }
        }
        return b.toString().trim();
    }

    // ---- Chunk stream ----

    private void sendMessage(int csid, int typeId, int msgStreamId, long timestampMs, byte[] payload) throws IOException {
        OutputStream o = out;
        if (o == null || socket == null || socket.isClosed()) throw new IOException("RTMP connection is closed");
        int len = payload.length;
        int ts = (int) (timestampMs & 0xFFFFFFL);
        synchronized (writeLock) {
            int sent = 0;
            boolean first = true;
            do {
                if (first) {
                    o.write(csid & 0x3F);  // fmt 0
                    writeUInt24(o, ts);
                    writeUInt24(o, len);
                    o.write(typeId & 0xFF);
                    o.write(msgStreamId & 0xFF);
                    o.write((msgStreamId >>> 8) & 0xFF);
                    o.write((msgStreamId >>> 16) & 0xFF);
                    o.write((msgStreamId >>> 24) & 0xFF);
                } else {
                    o.write(0xC0 | (csid & 0x3F));  // fmt 3 continuation
                }
                int n = Math.min(OUT_CHUNK, len - sent);
                if (n > 0) o.write(payload, sent, n);
                sent += n;
                first = false;
            } while (sent < len);
            o.flush();
        }
    }

    private static void writeUInt24(OutputStream o, int v) throws IOException {
        o.write((v >>> 16) & 0xFF);
        o.write((v >>> 8) & 0xFF);
        o.write(v & 0xFF);
    }

    private static final class Message {
        int typeId, msgStreamId;
        long timestamp;
        byte[] payload;
    }

    private static final class ChunkState {
        long timestamp, delta;
        int msgLen, typeId, msgStreamId;
        boolean extended, inProgress;
        final ByteArrayOutputStream buffer = new ByteArrayOutputStream();
    }

    /** Reassembles incoming chunks and hides protocol-control messages from the caller. */
    private final class Reader {
        private final InputStream input;
        private int peerChunkSize = 128;
        private final Map<Integer, ChunkState> streams = new HashMap<>();

        Reader(InputStream input) {
            this.input = input;
        }

        /** Returns the next command/data message, or null if the read timed out. */
        Message next(int timeoutMs) throws IOException {
            Socket s = socket;
            if (s == null) throw new IOException("RTMP connection is closed");
            s.setSoTimeout(Math.max(1, timeoutMs));
            while (true) {
                int b;
                try {
                    b = input.read();
                } catch (SocketTimeoutException e) {
                    return null;
                }
                if (b < 0) throw new EOFException("RTMP server closed the connection");
                int fmt = (b >>> 6) & 3;
                int csid = b & 0x3F;
                if (csid == 0) csid = 64 + readByte();
                else if (csid == 1) csid = 64 + readByte() + (readByte() << 8);
                ChunkState st = streams.get(csid);
                if (st == null) {
                    st = new ChunkState();
                    streams.put(csid, st);
                }
                if (fmt == 0) {
                    long ts = readUInt24();
                    st.msgLen = (int) readUInt24();
                    st.typeId = readByte();
                    st.msgStreamId = readLe32();
                    st.extended = ts == 0xFFFFFFL;
                    if (st.extended) ts = readBe32() & 0xFFFFFFFFL;
                    st.timestamp = ts;
                    st.delta = 0;
                    st.buffer.reset();
                    st.inProgress = true;
                } else if (fmt == 1) {
                    long delta = readUInt24();
                    st.msgLen = (int) readUInt24();
                    st.typeId = readByte();
                    st.extended = delta == 0xFFFFFFL;
                    if (st.extended) delta = readBe32() & 0xFFFFFFFFL;
                    st.delta = delta;
                    st.timestamp += delta;
                    st.buffer.reset();
                    st.inProgress = true;
                } else if (fmt == 2) {
                    long delta = readUInt24();
                    st.extended = delta == 0xFFFFFFL;
                    if (st.extended) delta = readBe32() & 0xFFFFFFFFL;
                    st.delta = delta;
                    st.timestamp += delta;
                    st.buffer.reset();
                    st.inProgress = true;
                } else {
                    if (!st.inProgress) {
                        // A new message reusing the previous header type.
                        if (st.extended) readBe32();
                        st.timestamp += st.delta;
                        st.buffer.reset();
                        st.inProgress = true;
                    } else if (st.extended) {
                        readBe32();
                    }
                }
                int remaining = st.msgLen - st.buffer.size();
                if (remaining < 0) throw new IOException("RTMP chunk overflows its message");
                int n = Math.min(peerChunkSize, remaining);
                if (n > 0) {
                    byte[] chunk = readFully(input, n);
                    st.buffer.write(chunk, 0, n);
                }
                if (st.buffer.size() < st.msgLen) continue;
                st.inProgress = false;
                int type = st.typeId;
                byte[] payload = st.buffer.toByteArray();
                st.buffer.reset();
                if (type == MSG_SET_CHUNK_SIZE) {
                    if (payload.length >= 4) {
                        int size = ((payload[0] & 0xFF) << 24) | ((payload[1] & 0xFF) << 16) | ((payload[2] & 0xFF) << 8) | (payload[3] & 0xFF);
                        size &= 0x7FFFFFFF;
                        if (size >= 1) peerChunkSize = size;
                    }
                    continue;
                }
                if (type == MSG_USER_CONTROL) {
                    if (payload.length >= 6) {
                        int event = ((payload[0] & 0xFF) << 8) | (payload[1] & 0xFF);
                        if (event == 6) {  // ping request -> ping response
                            byte[] pong = new byte[6];
                            pong[0] = 0;
                            pong[1] = 7;
                            System.arraycopy(payload, 2, pong, 2, 4);
                            try {
                                sendMessage(CSID_CONTROL, MSG_USER_CONTROL, 0, 0, pong);
                            } catch (IOException ignored) {
                                // the next write will report the connection error
                            }
                        }
                    }
                    continue;
                }
                if (type == MSG_ACK || type == MSG_WINDOW_ACK_SIZE || type == MSG_SET_PEER_BANDWIDTH) continue;
                if (type == MSG_COMMAND_AMF0 || type == MSG_DATA_AMF0) {
                    Message m = new Message();
                    m.typeId = type;
                    m.msgStreamId = st.msgStreamId;
                    m.timestamp = st.timestamp;
                    m.payload = payload;
                    return m;
                }
            }
        }

        private int readByte() throws IOException {
            int b = input.read();
            if (b < 0) throw new EOFException("RTMP connection closed");
            return b;
        }

        private long readUInt24() throws IOException {
            int a = readByte(), b = readByte(), c = readByte();
            return ((long) a << 16) | (b << 8) | c;
        }

        private int readBe32() throws IOException {
            return (readByte() << 24) | (readByte() << 16) | (readByte() << 8) | readByte();
        }

        private int readLe32() throws IOException {
            return readByte() | (readByte() << 8) | (readByte() << 16) | (readByte() << 24);
        }
    }

    // ---- AMF0 encoding/decoding ----

    static final class Amf0 {
        private Amf0() {}

        static void writeNumber(OutputStream o, double v) throws IOException {
            long bits = Double.doubleToLongBits(v);
            o.write(0x00);
            for (int i = 7; i >= 0; i--) o.write((int) ((bits >>> (i * 8)) & 0xFF));
        }

        static void writeBoolean(OutputStream o, boolean v) throws IOException {
            o.write(0x01);
            o.write(v ? 1 : 0);
        }

        static void writeString(OutputStream o, String s) throws IOException {
            byte[] b = s.getBytes(StandardCharsets.UTF_8);
            o.write(0x02);
            o.write((b.length >>> 8) & 0xFF);
            o.write(b.length & 0xFF);
            o.write(b);
        }

        static void writeNull(OutputStream o) throws IOException {
            o.write(0x05);
        }

        static void writeValue(OutputStream o, Object v) throws IOException {
            if (v == null) writeNull(o);
            else if (v instanceof String) writeString(o, (String) v);
            else if (v instanceof Number) writeNumber(o, ((Number) v).doubleValue());
            else if (v instanceof Boolean) writeBoolean(o, (Boolean) v);
            else if (v instanceof Map) writeObject(o, castMap(v));
            else writeNull(o);
        }

        @SuppressWarnings("unchecked")
        static Map<String, Object> castMap(Object v) {
            return (Map<String, Object>) v;
        }

        static void writeObject(OutputStream o, Map<String, Object> m) throws IOException {
            o.write(0x03);
            writeObjectBody(o, m);
        }

        static void writeEcmaArray(OutputStream o, Map<String, Object> m) throws IOException {
            o.write(0x08);
            o.write(0);
            o.write(0);
            o.write(0);
            o.write(0);
            writeObjectBody(o, m);
        }

        private static void writeObjectBody(OutputStream o, Map<String, Object> m) throws IOException {
            for (Map.Entry<String, Object> e : m.entrySet()) {
                byte[] k = e.getKey().getBytes(StandardCharsets.UTF_8);
                o.write((k.length >>> 8) & 0xFF);
                o.write(k.length & 0xFF);
                o.write(k);
                writeValue(o, e.getValue());
            }
            o.write(0);
            o.write(0);
            o.write(0x09);
        }

        static List<Object> decodeAll(byte[] b) {
            int[] pos = {0};
            List<Object> out = new ArrayList<>();
            while (pos[0] < b.length) {
                Object v = decode(b, pos);
                out.add(v);
            }
            return out;
        }

        private static Object decode(byte[] b, int[] pos) {
            if (pos[0] >= b.length) throw new IllegalArgumentException("AMF0 truncated");
            int type = b[pos[0]++] & 0xFF;
            switch (type) {
                case 0x00: {  // number
                    long bits = 0;
                    for (int i = 0; i < 8; i++) bits = (bits << 8) | (b[pos[0]++] & 0xFF);
                    return Double.longBitsToDouble(bits);
                }
                case 0x01:  // boolean
                    return b[pos[0]++] != 0;
                case 0x02: {  // string
                    int len = ((b[pos[0]++] & 0xFF) << 8) | (b[pos[0]++] & 0xFF);
                    String s = new String(b, pos[0], len, StandardCharsets.UTF_8);
                    pos[0] += len;
                    return s;
                }
                case 0x03:  // object
                    return decodeObject(b, pos, false);
                case 0x05:  // null
                case 0x06:  // undefined
                    return null;
                case 0x07:  // reference
                    pos[0] += 2;
                    return null;
                case 0x08:  // ECMA array
                    pos[0] += 4;
                    return decodeObject(b, pos, true);
                case 0x0A: {  // strict array
                    int count = ((b[pos[0]++] & 0xFF) << 24) | ((b[pos[0]++] & 0xFF) << 16) | ((b[pos[0]++] & 0xFF) << 8) | (b[pos[0]++] & 0xFF);
                    List<Object> list = new ArrayList<>();
                    for (int i = 0; i < count && pos[0] < b.length; i++) list.add(decode(b, pos));
                    return list;
                }
                case 0x0B:  // date
                    pos[0] += 10;
                    return null;
                case 0x0C: {  // long string
                    int len = ((b[pos[0]++] & 0xFF) << 24) | ((b[pos[0]++] & 0xFF) << 16) | ((b[pos[0]++] & 0xFF) << 8) | (b[pos[0]++] & 0xFF);
                    if (len < 0 || pos[0] + len > b.length) throw new IllegalArgumentException("AMF0 bad long string");
                    String s = new String(b, pos[0], len, StandardCharsets.UTF_8);
                    pos[0] += len;
                    return s;
                }
                case 0x10: {  // typed object
                    int len = ((b[pos[0]++] & 0xFF) << 8) | (b[pos[0]++] & 0xFF);
                    pos[0] += len;
                    return decodeObject(b, pos, true);
                }
                default:
                    throw new IllegalArgumentException("AMF0 type " + type + " not supported");
            }
        }

        private static Map<String, Object> decodeObject(byte[] b, int[] pos, boolean ecma) {
            Map<String, Object> map = new LinkedHashMap<>();
            while (pos[0] + 1 < b.length) {
                int len = ((b[pos[0]++] & 0xFF) << 8) | (b[pos[0]++] & 0xFF);
                if (len == 0) {
                    if (pos[0] >= b.length) break;
                    if ((b[pos[0]] & 0xFF) == 0x09) {
                        pos[0]++;
                        break;
                    }
                }
                if (pos[0] + len > b.length) throw new IllegalArgumentException("AMF0 bad object key");
                String key = new String(b, pos[0], len, StandardCharsets.UTF_8);
                pos[0] += len;
                map.put(key, decode(b, pos));
            }
            return map;
        }
    }
}
