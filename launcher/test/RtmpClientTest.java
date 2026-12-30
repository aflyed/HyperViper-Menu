package com.hyperviper.launcher;

import java.io.*;
import java.net.*;
import java.util.*;

/** Host-side self-test for RtmpClient against a small fake RTMP server. No Android classes needed. */
public class RtmpClientTest {
    static int fails = 0;
    static void check(boolean ok, String what) {
        if (!ok) { fails++; System.out.println("FAILED: " + what); }
    }

    static void writeU24(OutputStream o, int v) throws IOException { o.write((v >> 16) & 0xFF); o.write((v >> 8) & 0xFF); o.write(v & 0xFF); }

    static synchronized void sendMsg(OutputStream o, int csid, int type, int streamId, int ts, byte[] payload) throws IOException {
        int sent = 0; boolean first = true;
        do {
            if (first) {
                o.write(csid);
                writeU24(o, ts); writeU24(o, payload.length); o.write(type);
                o.write(streamId & 0xFF); o.write((streamId >> 8) & 0xFF); o.write((streamId >> 16) & 0xFF); o.write((streamId >> 24) & 0xFF);
            } else o.write(0xC0 | csid);
            int n = Math.min(128, payload.length - sent);
            o.write(payload, sent, n); sent += n; first = false;
        } while (sent < payload.length);
        o.flush();
    }

    static class Server extends Thread {
        ServerSocket ss; volatile String error; volatile boolean sawPublish, sawMeta, sawConfig, sawKey, sawInter;
        volatile String app, streamName, tcUrl, encoder; volatile int frames;
        Server() throws IOException { ss = new ServerSocket(0, 1, InetAddress.getByName("127.0.0.1")); }
        int port() { return ss.getLocalPort(); }
        public void run() {
            try (Socket s = ss.accept()) {
                s.setSoTimeout(8000);
                InputStream in = new BufferedInputStream(s.getInputStream());
                OutputStream out = new BufferedOutputStream(s.getOutputStream());
                byte[] hs = in.readNBytes(1537);
                check(hs.length == 1537 && hs[0] == 3, "C0/C1");
                out.write(3); byte[] s1 = new byte[1536]; Arrays.fill(s1, (byte) 7); out.write(s1); out.write(s1); out.flush();
                byte[] c2 = in.readNBytes(1536);
                check(c2.length == 1536 && c2[0] == 7, "C2 echoes S1");
                int chunk = 128;
                Map<Integer, ByteArrayOutputStream> bufs = new HashMap<>();
                Map<Integer, Integer> types = new HashMap<>(), lens = new HashMap<>();
                long deadline = System.currentTimeMillis() + 15000;
                while (System.currentTimeMillis() < deadline && frames < 3) {
                    int b = in.read(); if (b < 0) break;
                    int fmt = (b >> 6) & 3, csid = b & 63;
                    if (fmt == 0) {
                        in.readNBytes(3); int len = (in.read() << 16) | (in.read() << 8) | in.read(); int type = in.read(); in.readNBytes(4);
                        lens.put(csid, len); types.put(csid, type); bufs.put(csid, new ByteArrayOutputStream());
                    } else if (fmt != 3) { error = "unexpected fmt " + fmt; break; }
                    int len = lens.get(csid); ByteArrayOutputStream buf = bufs.get(csid);
                    int n = Math.min(chunk, len - buf.size());
                    buf.write(in.readNBytes(n));
                    if (buf.size() < len) continue;
                    byte[] payload = buf.toByteArray(); int type = types.get(csid);
                    if (type == 20) {
                        List<Object> vals = RtmpClient.Amf0.decodeAll(payload);
                        String name = String.valueOf(vals.get(0));
                        if (name.equals("connect")) {
                            Map<?, ?> props = (Map<?, ?>) vals.get(2);
                            app = String.valueOf(props.get("app")); tcUrl = String.valueOf(props.get("tcUrl"));
                            ByteArrayOutputStream r = new ByteArrayOutputStream();
                            RtmpClient.Amf0.writeString(r, "_result"); RtmpClient.Amf0.writeNumber(r, 1.0);
                            RtmpClient.Amf0.writeNull(r);
                            Map<String, Object> p = new LinkedHashMap<>(); p.put("fmsVer", "FMS/3,0,1,123"); p.put("capabilities", 31.0);
                            RtmpClient.Amf0.writeObject(r, p);
                            sendMsg(out, 3, 20, 0, 0, r.toByteArray());
                        } else if (name.equals("createStream")) {
                            ByteArrayOutputStream r = new ByteArrayOutputStream();
                            RtmpClient.Amf0.writeString(r, "_result"); RtmpClient.Amf0.writeNumber(r, 4.0); RtmpClient.Amf0.writeNull(r); RtmpClient.Amf0.writeNumber(r, 1.0);
                            sendMsg(out, 3, 20, 0, 0, r.toByteArray());
                        } else if (name.equals("publish")) {
                            streamName = String.valueOf(vals.get(3));
                            ByteArrayOutputStream r = new ByteArrayOutputStream();
                            RtmpClient.Amf0.writeString(r, "onStatus"); RtmpClient.Amf0.writeNumber(r, 0.0); RtmpClient.Amf0.writeNull(r);
                            Map<String, Object> p = new LinkedHashMap<>(); p.put("level", "status"); p.put("code", "NetStream.Publish.Start"); p.put("description", "Start publishing");
                            RtmpClient.Amf0.writeObject(r, p);
                            sendMsg(out, 3, 20, 1, 0, r.toByteArray());
                            sawPublish = true;
                        }
                    } else if (type == 18) {
                        List<Object> vals = RtmpClient.Amf0.decodeAll(payload);
                        check("@setDataFrame".equals(vals.get(0)) && "onMetaData".equals(vals.get(1)), "metadata names");
                        Map<?, ?> meta = (Map<?, ?>) vals.get(2);
                        encoder = String.valueOf(meta.get("encoder"));
                        check("HyperViper Launcher".equals(encoder) && ((Double) meta.get("width")) == 640.0, "metadata fields " + meta);
                        sawMeta = true;
                    } else if (type == 9) {
                        int h = payload[0] & 0xFF;
                        if (payload[1] == 0) { sawConfig = h == 0x17 && (payload[2] | payload[3] | payload[4]) == 0 && (payload[5] & 0xFF) == 1; }
                        else {
                            if (payload[1] != 1) error = "bad AVC packet type " + payload[1];
                            if ((h & 0xF0) == 0x10) sawKey = true; else if (h == 0x27) sawInter = true; else error = "bad video tag " + h;
                            frames++;
                        }
                    }
                }
            } catch (Exception e) { error = e.toString(); e.printStackTrace(); }
        }
    }

    public static void main(String[] a) throws Exception {
        String[] p = RtmpClient.splitUrl("rtmp://a.rtmp.youtube.com/live2/KEY123");
        check(p[0].equals("rtmp") && p[1].equals("a.rtmp.youtube.com") && p[2].equals("1935") && p[3].equals("live2") && p[4].equals("KEY123") && p[5].equals("rtmp://a.rtmp.youtube.com/live2"), "split youtube " + Arrays.toString(p));
        p = RtmpClient.splitUrl("rtmps://a.rtmp.youtube.com:443/live2/KEY");
        check(p[0].equals("rtmps") && p[2].equals("443") && p[3].equals("live2") && p[4].equals("KEY") && p[5].equals("rtmps://a.rtmp.youtube.com:443/live2"), "split rtmps " + Arrays.toString(p));
        p = RtmpClient.splitUrl("rtmp://127.0.0.1:1935/live/hyperviper");
        check(p[1].equals("127.0.0.1") && p[2].equals("1935") && p[3].equals("live") && p[4].equals("hyperviper") && p[5].equals("rtmp://127.0.0.1:1935/live"), "split localhost " + Arrays.toString(p));
        p = RtmpClient.splitUrl("rtmp://push.tiktok.com/live/");
        check(p[3].equals("live") && p[4].equals(""), "split tiktok base " + Arrays.toString(p));
        check(RtmpClient.joinUrl("rtmp://push.tiktok.com/live/", "abc").equals("rtmp://push.tiktok.com/live/abc"), "join");
        check(RtmpClient.joinUrl("rtmp://push.tiktok.com/live", "/abc").equals("rtmp://push.tiktok.com/live/abc"), "join slashes");

        byte[] cfg = {1, 0x42, 0, 0x1E, (byte) 0xFF, (byte) 0xE1, 0, 4, 0x67, 0x42, 0, 0x1E, 1, 0, 2, 0x68, (byte) 0xCE};
        check(java.util.Arrays.equals(RtmpClient.normalizeAvcConfig(cfg, null), cfg), "AVCC config passthrough");
        byte[] annexB = {0, 0, 0, 1, 0x67, 0x42, 0, 0x1E, (byte) 0xAA, 0, 0, 1, 0x68, (byte) 0xCE, 0x3C, (byte) 0x80};
        byte[] built = RtmpClient.normalizeAvcConfig(annexB, null);
        check(built != null && built.length == 11 + 5 + 4 && built[0] == 1 && built[1] == 0x42 && built[5] == (byte) 0xE1 && built[6] == 0 && built[7] == 5 && built[8] == 0x67 && built[13] == 1 && built[16] == 0x68, "Annex B -> AVCC config " + (built == null ? "null" : Arrays.toString(built)));
        check(RtmpClient.normalizeAvcConfig(new byte[] {0, 0, 0, 1, 0x67, 1, 2, 3}, null) == null, "Annex B without PPS rejected");
        Server server = new Server(); server.start();
        RtmpClient c = new RtmpClient("rtmp://127.0.0.1:" + server.port() + "/live/testkey");
        c.connect();
        check(c.isConnected(), "client connected");
        c.writeAvcConfig(cfg, 640, 360, 30);
        c.writeVideo(new byte[] {0, 0, 0, 3, 0x65, 1, 2}, 0, true);
        c.writeVideo(new byte[] {0, 0, 0, 2, 0x41, 9}, 33, false);
        c.writeVideo(new byte[] {0, 0, 0, 2, 0x41, 9}, 66, false);
        Thread.sleep(300);
        c.close();
        server.join(3000);
        check(server.error == null, "server error: " + server.error);
        check("live".equals(server.app), "app live got " + server.app);
        check(("rtmp://127.0.0.1:" + server.port() + "/live").equals(server.tcUrl), "tcUrl got " + server.tcUrl);
        check("testkey".equals(server.streamName), "stream name got " + server.streamName);
        check(server.sawPublish && server.sawMeta && server.sawConfig && server.sawKey && server.sawInter && server.frames == 3, "flags pub=" + server.sawPublish + " meta=" + server.sawMeta + " cfg=" + server.sawConfig + " key=" + server.sawKey + " inter=" + server.sawInter + " frames=" + server.frames);
        System.out.println(fails == 0 ? "rtmp self-test passed" : fails + " failures");
        if (fails != 0) System.exit(1);
    }
}
