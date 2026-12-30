// SPDX-License-Identifier: GPL-3.0-or-later
package com.hyperviper.launcher;

import android.content.Context;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.InetAddress;
import java.net.ServerSocket;
import java.net.Socket;
import java.nio.charset.StandardCharsets;
import java.util.List;

/** Tiny loopback HTTP server on 127.0.0.1:47805 for the in-game Soundboard mod. */
final class SoundServer {
    static final int PORT = 47805;
    private static volatile boolean running = false;
    private static ServerSocket server;
    private static Context app;

    private SoundServer() {}

    static synchronized void start(Context context) {
        if (running) return;
        app = context.getApplicationContext();
        running = true;
        Thread t = new Thread(() -> loop(), "hv-sounds");
        t.setDaemon(true);
        t.start();
    }

    static synchronized void stop() {
        running = false;
        try { if (server != null) server.close(); } catch (IOException ignored) {}
        server = null;
    }

    private static void loop() {
        try {
            ServerSocket s = new ServerSocket(PORT, 4, InetAddress.getByName("127.0.0.1"));
            s.setReuseAddress(true);
            server = s;
            while (running) {
                try (Socket c = s.accept()) {
                    c.setSoTimeout(1500);
                    handle(c);
                } catch (IOException ignored) {
                    // client vanished or server was stopped; keep listening
                }
            }
        } catch (IOException e) {
            runLog("Sound server failed: " + e.getMessage());
            running = false;
        }
    }

    private static void runLog(String s) {
        android.util.Log.i("HyperViper", s);
    }

    private static void handle(Socket c) throws IOException {
        InputStream in = c.getInputStream();
        StringBuilder line = new StringBuilder();
        int ch, guard = 0;
        while ((ch = in.read()) >= 0 && ch != '\n' && guard++ < 2048) if (ch != '\r') line.append((char) ch);
        String request = line.toString();
        String[] parts = request.split(" ");
        String path = parts.length >= 2 ? parts[1] : "/";
        OutputStream out = c.getOutputStream();
        if (path.equals("/list")) {
            List<SoundLibrary.Entry> list = SoundLibrary.list(app);
            StringBuilder body = new StringBuilder();
            for (SoundLibrary.Entry e : list) {
                body.append(e.id).append('\t').append(e.name.replace('\t', ' ').replace('\n', ' ')).append('\t')
                        .append(e.rate).append('\t').append(e.bytes).append('\n');
            }
            byte[] bytes = body.toString().getBytes(StandardCharsets.UTF_8);
            send(out, "text/plain; charset=utf-8", bytes);
        } else if (path.startsWith("/sound/")) {
            String id = path.substring("/sound/".length());
            int q = id.indexOf('?');
            if (q >= 0) id = id.substring(0, q);
            File file = SoundLibrary.pcmFile(app, id);
            if (file == null) {
                send(out, "text/plain", "not found".getBytes(StandardCharsets.UTF_8), "404 Not Found");
                return;
            }
            byte[] bytes = new byte[(int) file.length()];
            try (FileInputStream fis = new FileInputStream(file)) {
                int at = 0;
                while (at < bytes.length) {
                    int n = fis.read(bytes, at, bytes.length - at);
                    if (n <= 0) break;
                    at += n;
                }
            }
            send(out, "application/octet-stream", bytes);
        } else {
            send(out, "text/plain", "HyperViper sound server".getBytes(StandardCharsets.UTF_8));
        }
    }

    private static void send(OutputStream out, String type, byte[] body) throws IOException {
        send(out, type, body, "200 OK");
    }

    private static void send(OutputStream out, String type, byte[] body, String status) throws IOException {
        String head = "HTTP/1.0 " + status + "\r\nContent-Type: " + type + "\r\nContent-Length: " + body.length
                + "\r\nConnection: close\r\n\r\n";
        out.write(head.getBytes(StandardCharsets.UTF_8));
        out.write(body);
        out.flush();
    }
}
