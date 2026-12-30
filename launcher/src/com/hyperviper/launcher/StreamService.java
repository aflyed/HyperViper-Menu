// SPDX-License-Identifier: GPL-3.0-or-later
package com.hyperviper.launcher;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.graphics.SurfaceTexture;
import android.hardware.display.DisplayManager;
import android.hardware.display.VirtualDisplay;
import android.media.MediaCodec;
import android.media.MediaCodecInfo;
import android.media.MediaFormat;
import android.media.projection.MediaProjection;
import android.media.projection.MediaProjectionManager;
import android.opengl.EGL14;
import android.opengl.EGLConfig;
import android.opengl.EGLContext;
import android.opengl.EGLDisplay;
import android.opengl.EGLExt;
import android.opengl.EGLSurface;
import android.opengl.GLES11Ext;
import android.opengl.GLES20;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.IBinder;
import android.os.SystemClock;
import android.util.DisplayMetrics;
import android.util.Log;
import android.view.Display;
import android.view.Surface;
import android.view.WindowManager;

import java.io.BufferedReader;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.net.InetAddress;
import java.net.InetSocketAddress;
import java.net.ServerSocket;
import java.net.Socket;
import java.net.SocketTimeoutException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.FloatBuffer;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.atomic.AtomicBoolean;

/**
 * Captures the headset screen and publishes it as an RTMP video stream.
 *
 * Streamer Mode masking: the screen is rendered into a SurfaceTexture, copied into a "clean"
 * texture only while the menu is closed, and the encoder always draws from the clean texture.
 * While the native menu reports open=1 on the loopback menu link, the copy is skipped, so the
 * encoder keeps receiving the last clean game frame (at up to 30 fps) instead of the menu.
 *
 * The EGL/SurfaceTexture/MediaCodec path cannot be run on the build machine. It is written
 * against the standard Android APIs; the RTMP client is self-tested separately.
 */
public final class StreamService extends Service {
    private static final String TAG = "HvStream";
    public static final String ACTION_START = "com.hyperviper.launcher.action.START_STREAM";
    public static final String ACTION_STOP = "com.hyperviper.launcher.action.STOP_STREAM";
    public static final String EXTRA_RESULT_CODE = "resultCode";
    public static final String EXTRA_RESULT_DATA = "resultData";
    public static final String EXTRA_URL = "url";
    /** Native menu polls http://127.0.0.1:47803/menu?open=0|1 to report whether the menu is visible. */
    public static final int MENU_PORT = 47803;

    private static final int NOTIF_ID = 4781;
    private static final String CHANNEL = "hyperviper_stream";
    private static final int TARGET_FPS = 30;
    private static final long MIN_FRAME_NS = 1_000_000_000L / TARGET_FPS;

    // Shared with MainActivity (same process).
    private static volatile String sStatus = "Idle";
    private static volatile boolean sRunning = false;
    private static final AtomicBoolean menuOpen = new AtomicBoolean(false);

    // Loopback menu-state server, shared across service instances so a restart does not race bind.
    private static ServerSocket sMenuServer;
    private static Thread sMenuThread;

    public static String status() {
        return sStatus;
    }

    public static boolean isRunning() {
        return sRunning;
    }

    private static void setStatus(String s) {
        sStatus = s;
        Log.i(TAG, s);
    }

    private volatile boolean stopping;
    private volatile boolean stopStarted;
    private volatile boolean tearingDown;
    private volatile String finalStatus = "Idle";
    private volatile String url;
    private volatile int width, height, scaledDpi;

    private Thread setupThread, drainThread;
    private HandlerThread glThread, projectionThread;
    private Handler glHandler, projectionHandler;
    private MediaProjection projection;
    private MediaProjection.Callback projectionCallback;
    private VirtualDisplay virtualDisplay;
    private MediaCodec encoder;
    private Surface encoderSurface;
    private Surface displaySurface;
    private SurfaceTexture surfaceTexture;
    private RtmpClient rtmp;

    // AVC config shared between drain thread (reads) and GL/setup threads (writes).
    private final Object configLock = new Object();
    private byte[] avcConfig;

    // ---- EGL / OpenGL state, only touched on glThread ----
    private EGLDisplay eglDisplay = EGL14.EGL_NO_DISPLAY;
    private EGLContext eglContext = EGL14.EGL_NO_CONTEXT;
    private EGLSurface eglWindowSurface = EGL14.EGL_NO_SURFACE;
    private int extProgram, texProgram;
    private int extTexMatrixLoc, extSamplerLoc, texSamplerLoc;
    private int captureTexId, cleanTexId, fboId;
    private FloatBuffer posBuffer, texBuffer;
    private final float[] texMatrix = new float[16];
    private boolean glReady;
    private volatile boolean cleanReady;
    private long lastDrawNs;
    private int framesDrawn;

    @Override
    public void onCreate() {
        super.onCreate();
        createNotificationChannel();
        startMenuServer();
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        String action = intent == null ? null : intent.getAction();
        if (ACTION_STOP.equals(action)) {
            requestStop("Idle");
            return START_NOT_STICKY;
        }
        if (!ACTION_START.equals(action)) {
            // Restarted by the system without consent data: nothing we can do.
            stopSelf();
            return START_NOT_STICKY;
        }
        // startForegroundService() requires startForeground() even if we reject this start because
        // a stream is already running or the extras turn out to be invalid.
        Notification notification = buildNotification();
        // Android 14 requires the mediaProjection foreground service type before any projection use.
        startForeground(NOTIF_ID, notification, ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PROJECTION);

        int resultCode = intent.getIntExtra(EXTRA_RESULT_CODE, 0);
        Intent resultData = intent.getParcelableExtra(EXTRA_RESULT_DATA);
        String target = intent.getStringExtra(EXTRA_URL);
        synchronized (this) {
            if (sRunning || tearingDown) return START_NOT_STICKY;  // existing stream or stop continues
            if (resultData == null || target == null || target.trim().isEmpty()) {
                setStatus("Error: missing screen capture permission or stream URL.");
                try {
                    stopForeground(STOP_FOREGROUND_REMOVE);
                } catch (Exception ignored) {
                    // not attached
                }
                stopSelf();
                return START_NOT_STICKY;
            }
            url = target.trim();
            stopping = false;
            stopStarted = false;
            tearingDown = false;
            finalStatus = "Idle";
            cleanReady = false;
            glReady = false;
            menuOpen.set(false);
            sRunning = true;
        }
        setStatus("Starting screen capture...");
        startThreads(resultCode, resultData);
        return START_NOT_STICKY;
    }

    @Override
    public void onDestroy() {
        requestStop("Idle");
        stopMenuServer();
        super.onDestroy();
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }

    private void startThreads(int resultCode, Intent resultData) {
        glThread = new HandlerThread("hv-gl");
        glThread.start();
        glHandler = new Handler(glThread.getLooper());
        projectionThread = new HandlerThread("hv-projection");
        projectionThread.start();
        projectionHandler = new Handler(projectionThread.getLooper());

        setupThread = new Thread(() -> setupCapture(resultCode, resultData), "hv-setup");
        setupThread.setDaemon(true);
        setupThread.start();
    }

    // ---- Setup (runs on setupThread) ----

    private void setupCapture(int resultCode, Intent resultData) {
        try {
            if (stopping) return;
            MediaProjectionManager manager = (MediaProjectionManager) getSystemService(MEDIA_PROJECTION_SERVICE);
            if (manager == null) throw new IOException("MediaProjection is not available");
            MediaProjection mp = manager.getMediaProjection(resultCode, resultData);
            if (mp == null) throw new IOException("Screen capture permission was not granted");
            projection = mp;
            projectionCallback = new MediaProjection.Callback() {
                @Override
                public void onStop() {
                    if (!stopping) requestStop("Screen capture stopped");
                }
            };
            // Must be registered before createVirtualDisplay (Android 14 requirement).
            projection.registerCallback(projectionCallback, projectionHandler);
            if (stopping) return;

            int[] size = captureSize();
            int srcW = size[0], srcH = size[1], dpi = size[2];
            int w = size[3], h = size[4];
            width = w;
            height = h;
            scaledDpi = dpi;

            MediaFormat format = MediaFormat.createVideoFormat(MediaFormat.MIMETYPE_VIDEO_AVC, w, h);
            format.setInteger(MediaFormat.KEY_COLOR_FORMAT, MediaCodecInfo.CodecCapabilities.COLOR_FormatSurface);
            int bitrate = Math.max(w, h) >= 1280 ? 4_000_000 : 2_500_000;
            format.setInteger(MediaFormat.KEY_BIT_RATE, bitrate);
            format.setInteger(MediaFormat.KEY_FRAME_RATE, TARGET_FPS);
            format.setInteger(MediaFormat.KEY_I_FRAME_INTERVAL, 2);
            MediaCodec codec = MediaCodec.createEncoderByType(MediaFormat.MIMETYPE_VIDEO_AVC);
            codec.configure(format, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE);
            Surface input = codec.createInputSurface();
            codec.start();
            encoder = codec;
            encoderSurface = input;
            Log.i(TAG, "Encoder ready " + w + "x" + h + " from display " + srcW + "x" + srcH + " @" + dpi + "dpi");

            drainThread = new Thread(this::drainLoop, "hv-drain");
            drainThread.setDaemon(true);
            drainThread.start();

            glHandler.post(() -> {
                if (stopping) return;
                try {
                    initGl();
                    createVirtualDisplay();
                } catch (Throwable t) {
                    Log.e(TAG, "GL setup failed", t);
                    fail("Error: screen capture failed (" + shortMessage(t) + ")");
                }
            });
        } catch (Throwable t) {
            Log.e(TAG, "setup failed", t);
            fail("Error: " + shortMessage(t));
        }
    }

    /** Returns {srcW, srcH, srcDpi, outW, outH}. Output is scaled to at most 1280 on the long side, even. */
    private int[] captureSize() {
        WindowManager wm = (WindowManager) getSystemService(WINDOW_SERVICE);
        Display display = wm == null ? null : wm.getDefaultDisplay();
        DisplayMetrics dm = new DisplayMetrics();
        if (display != null) display.getRealMetrics(dm);
        int srcW = Math.max(16, dm.widthPixels), srcH = Math.max(16, dm.heightPixels), dpi = dm.densityDpi > 0 ? dm.densityDpi : 320;
        int w = srcW, h = srcH;
        int longest = Math.max(w, h);
        if (longest > 1280) {
            double scale = 1280.0 / longest;
            w = (int) Math.round(w * scale);
            h = (int) Math.round(h * scale);
        }
        w = Math.max(16, w & ~1);
        h = Math.max(16, h & ~1);
        int outDpi = Math.max(120, (int) Math.round(dpi * (double) w / srcW));
        return new int[] {srcW, srcH, outDpi, w, h};
    }

    // ---- Encoder drain + RTMP (runs on drainThread) ----

    private void drainLoop() {
        MediaCodec codec = encoder;
        if (codec == null) return;
        MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
        long basePtsUs = -1;
        boolean everConnected = false;
        MediaCodec.BufferInfo drop = new MediaCodec.BufferInfo();
        while (!stopping && codec == encoder) {
            try {
                RtmpClient client = rtmp;
                if (client == null) {
                    try {
                        client = new RtmpClient(url);
                    } catch (IllegalArgumentException e) {
                        fail("Error: " + e.getMessage());
                        return;
                    }
                    rtmp = client;
                }
                setStatus(everConnected ? "Reconnecting..." : "Connecting...");
                client.connect();
                everConnected = true;
                setStatus("Live");
                byte[] sentConfig = null;
                byte[] cfg = configSnapshot();
                if (cfg != null) {
                    client.writeAvcConfig(cfg, width, height, TARGET_FPS);
                    sentConfig = cfg;
                }
                requestKeyFrame();
                while (!stopping && codec == encoder) {
                    int index = codec.dequeueOutputBuffer(info, 8000);
                    if (index == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) {
                        byte[] fromFormat = readFormatConfig(codec.getOutputFormat());
                        if (fromFormat != null) setConfig(fromFormat);
                    } else if (index == MediaCodec.INFO_TRY_AGAIN_LATER) {
                        // keep waiting
                    } else if (index >= 0) {
                        try {
                            ByteBuffer buffer = codec.getOutputBuffer(index);
                            if (buffer != null && info.size > 0) {
                                buffer.position(info.offset);
                                buffer.limit(info.offset + info.size);
                                byte[] data = new byte[info.size];
                                buffer.get(data);
                                boolean codecConfig = (info.flags & MediaCodec.BUFFER_FLAG_CODEC_CONFIG) != 0;
                                if (codecConfig) {
                                    byte[] norm = RtmpClient.normalizeAvcConfig(data, null);
                                    if (norm != null) setConfig(norm);
                                } else {
                                    byte[] current = configSnapshot();
                                    if (current != null && current != sentConfig) {
                                        // New SPS/PPS after encoder reconfiguration: repeat sequence header.
                                        if (sentConfig != null) client.writeAvcConfig(current, width, height, TARGET_FPS);
                                        sentConfig = current;
                                    }
                                    if (sentConfig != null) {
                                        if (basePtsUs < 0) basePtsUs = info.presentationTimeUs;
                                        long tsMs = Math.max(0, (info.presentationTimeUs - basePtsUs) / 1000);
                                        boolean keyframe = (info.flags & MediaCodec.BUFFER_FLAG_KEY_FRAME) != 0 || startsWithIdr(data);
                                        client.writeVideo(data, tsMs, keyframe);
                                    }
                                }
                            }
                        } finally {
                            codec.releaseOutputBuffer(index, false);
                        }
                    }
                }
            } catch (IOException e) {
                if (stopping) break;
                Log.w(TAG, "RTMP lost: " + e.getMessage());
                closeRtmp();
                setStatus(everConnected ? "Reconnecting... (" + shortMessage(e) + ")" : "Connecting failed: " + shortMessage(e));
                // Keep draining the encoder while waiting so it does not stall, then retry.
                long waitUntil = SystemClock.elapsedRealtime() + 1500;
                while (!stopping && SystemClock.elapsedRealtime() < waitUntil) {
                    try {
                        int index = codec.dequeueOutputBuffer(drop, 20);
                        if (index >= 0) codec.releaseOutputBuffer(index, false);
                    } catch (IllegalStateException e2) {
                        return;
                    }
                }
            } catch (IllegalStateException e) {
                if (!stopping) fail("Error: encoder stopped (" + shortMessage(e) + ")");
                break;
            }
        }
    }

    private void closeRtmp() {
        RtmpClient c = rtmp;
        rtmp = null;
        if (c != null) c.close();
    }

    private void requestKeyFrame() {
        MediaCodec codec = encoder;
        if (codec == null) return;
        try {
            Bundle params = new Bundle();
            params.putInt(MediaCodec.PARAMETER_KEY_REQUEST_SYNC_FRAME, 0);
            codec.setParameters(params);
        } catch (Exception ignored) {
            // best effort
        }
    }

    private byte[] configSnapshot() {
        synchronized (configLock) {
            return avcConfig;
        }
    }

    private void setConfig(byte[] config) {
        synchronized (configLock) {
            avcConfig = config;
        }
    }

    private static boolean startsWithIdr(byte[] data) {
        if (data == null || data.length < 5) return false;
        int len = ((data[0] & 0xFF) << 24) | ((data[1] & 0xFF) << 16) | ((data[2] & 0xFF) << 8) | (data[3] & 0xFF);
        if (len <= 0 || len + 4 > data.length) return false;
        return (data[4] & 0x1F) == 5;
    }

    private static byte[] readFormatConfig(MediaFormat format) {
        if (format == null) return null;
        byte[] csd0 = bufferBytes(format.getByteBuffer("csd-0"));
        byte[] csd1 = bufferBytes(format.getByteBuffer("csd-1"));
        return RtmpClient.normalizeAvcConfig(csd0, csd1);
    }

    private static byte[] bufferBytes(ByteBuffer buffer) {
        if (buffer == null) return null;
        ByteBuffer dup = buffer.duplicate();
        byte[] out = new byte[dup.remaining()];
        dup.get(out);
        return out;
    }

    // ---- GL capture (runs on glThread) ----

    private static final String VS_EXT =
            "uniform mat4 uTexMatrix;\n" +
            "attribute vec4 aPos;\n" +
            "attribute vec2 aTex;\n" +
            "varying vec2 vTex;\n" +
            "void main() {\n" +
            "  gl_Position = aPos;\n" +
            "  vTex = (uTexMatrix * vec4(aTex, 0.0, 1.0)).xy;\n" +
            "}\n";
    private static final String FS_EXT =
            "#extension GL_OES_EGL_image_external : require\n" +
            "precision mediump float;\n" +
            "varying vec2 vTex;\n" +
            "uniform samplerExternalOES sTex;\n" +
            "void main() { gl_FragColor = texture2D(sTex, vTex); }\n";
    private static final String VS_TEX =
            "attribute vec4 aPos;\n" +
            "attribute vec2 aTex;\n" +
            "varying vec2 vTex;\n" +
            "void main() {\n" +
            "  gl_Position = aPos;\n" +
            "  vTex = aTex;\n" +
            "}\n";
    private static final String FS_TEX =
            "precision mediump float;\n" +
            "varying vec2 vTex;\n" +
            "uniform sampler2D sTex;\n" +
            "void main() { gl_FragColor = texture2D(sTex, vTex); }\n";

    private void initGl() {
        eglDisplay = EGL14.eglGetDisplay(EGL14.EGL_DEFAULT_DISPLAY);
        if (eglDisplay == EGL14.EGL_NO_DISPLAY) throw new RuntimeException("no EGL display");
        int[] version = new int[2];
        if (!EGL14.eglInitialize(eglDisplay, version, 0, version, 1)) throw new RuntimeException("eglInitialize failed");

        EGLConfig config = chooseEglConfig(true);
        if (config == null) config = chooseEglConfig(false);
        if (config == null) throw new RuntimeException("no EGL config");
        int[] contextAttribs = {EGL14.EGL_CONTEXT_CLIENT_VERSION, 2, EGL14.EGL_NONE};
        eglContext = EGL14.eglCreateContext(eglDisplay, config, EGL14.EGL_NO_CONTEXT, contextAttribs, 0);
        if (eglContext == null || eglContext == EGL14.EGL_NO_CONTEXT) throw new RuntimeException("eglCreateContext failed");
        if (encoderSurface == null || !encoderSurface.isValid()) throw new RuntimeException("encoder surface is not valid");
        int[] surfaceAttribs = {EGL14.EGL_NONE};
        eglWindowSurface = EGL14.eglCreateWindowSurface(eglDisplay, config, encoderSurface, surfaceAttribs, 0);
        if (eglWindowSurface == null || eglWindowSurface == EGL14.EGL_NO_SURFACE)
            throw new RuntimeException("eglCreateWindowSurface failed");
        if (!EGL14.eglMakeCurrent(eglDisplay, eglWindowSurface, eglWindowSurface, eglContext))
            throw new RuntimeException("eglMakeCurrent failed");

        extProgram = makeProgram(VS_EXT, FS_EXT);
        texProgram = makeProgram(VS_TEX, FS_TEX);
        extTexMatrixLoc = GLES20.glGetUniformLocation(extProgram, "uTexMatrix");
        extSamplerLoc = GLES20.glGetUniformLocation(extProgram, "sTex");
        texSamplerLoc = GLES20.glGetUniformLocation(texProgram, "sTex");

        int[] tex = new int[1];
        GLES20.glGenTextures(1, tex, 0);
        captureTexId = tex[0];
        GLES20.glBindTexture(GLES11Ext.GL_TEXTURE_EXTERNAL_OES, captureTexId);
        GLES20.glTexParameteri(GLES11Ext.GL_TEXTURE_EXTERNAL_OES, GLES20.GL_TEXTURE_MIN_FILTER, GLES20.GL_LINEAR);
        GLES20.glTexParameteri(GLES11Ext.GL_TEXTURE_EXTERNAL_OES, GLES20.GL_TEXTURE_MAG_FILTER, GLES20.GL_LINEAR);
        GLES20.glTexParameteri(GLES11Ext.GL_TEXTURE_EXTERNAL_OES, GLES20.GL_TEXTURE_WRAP_S, GLES20.GL_CLAMP_TO_EDGE);
        GLES20.glTexParameteri(GLES11Ext.GL_TEXTURE_EXTERNAL_OES, GLES20.GL_TEXTURE_WRAP_T, GLES20.GL_CLAMP_TO_EDGE);

        GLES20.glGenTextures(1, tex, 0);
        cleanTexId = tex[0];
        GLES20.glBindTexture(GLES20.GL_TEXTURE_2D, cleanTexId);
        GLES20.glTexParameteri(GLES20.GL_TEXTURE_2D, GLES20.GL_TEXTURE_MIN_FILTER, GLES20.GL_LINEAR);
        GLES20.glTexParameteri(GLES20.GL_TEXTURE_2D, GLES20.GL_TEXTURE_MAG_FILTER, GLES20.GL_LINEAR);
        GLES20.glTexParameteri(GLES20.GL_TEXTURE_2D, GLES20.GL_TEXTURE_WRAP_S, GLES20.GL_CLAMP_TO_EDGE);
        GLES20.glTexParameteri(GLES20.GL_TEXTURE_2D, GLES20.GL_TEXTURE_WRAP_T, GLES20.GL_CLAMP_TO_EDGE);
        GLES20.glTexImage2D(GLES20.GL_TEXTURE_2D, 0, GLES20.GL_RGBA, width, height, 0, GLES20.GL_RGBA, GLES20.GL_UNSIGNED_BYTE, null);

        int[] fbo = new int[1];
        GLES20.glGenFramebuffers(1, fbo, 0);
        fboId = fbo[0];
        GLES20.glBindFramebuffer(GLES20.GL_FRAMEBUFFER, fboId);
        GLES20.glFramebufferTexture2D(GLES20.GL_FRAMEBUFFER, GLES20.GL_COLOR_ATTACHMENT0, GLES20.GL_TEXTURE_2D, cleanTexId, 0);
        int status = GLES20.glCheckFramebufferStatus(GLES20.GL_FRAMEBUFFER);
        GLES20.glBindFramebuffer(GLES20.GL_FRAMEBUFFER, 0);
        if (status != GLES20.GL_FRAMEBUFFER_COMPLETE) {
            Log.w(TAG, "clean-frame FBO incomplete (0x" + Integer.toHexString(status) + "); menu masking falls back to black frames");
            fboId = 0;
        }

        float[] quad = {-1f, -1f, 1f, -1f, -1f, 1f, 1f, 1f};
        float[] uvs = {0f, 0f, 1f, 0f, 0f, 1f, 1f, 1f};
        posBuffer = ByteBuffer.allocateDirect(quad.length * 4).order(ByteOrder.nativeOrder()).asFloatBuffer();
        posBuffer.put(quad).position(0);
        texBuffer = ByteBuffer.allocateDirect(uvs.length * 4).order(ByteOrder.nativeOrder()).asFloatBuffer();
        texBuffer.put(uvs).position(0);

        surfaceTexture = new SurfaceTexture(captureTexId);
        surfaceTexture.setDefaultBufferSize(width, height);
        surfaceTexture.setOnFrameAvailableListener(st -> onFrameAvailable(), glHandler);
        displaySurface = new Surface(surfaceTexture);
        glReady = true;
        Log.i(TAG, "GL capture ready " + width + "x" + height);
    }

    private EGLConfig chooseEglConfig(boolean recordable) {
        int[] attribs;
        if (recordable) {
            attribs = new int[] {
                    EGL14.EGL_RED_SIZE, 8, EGL14.EGL_GREEN_SIZE, 8, EGL14.EGL_BLUE_SIZE, 8, EGL14.EGL_ALPHA_SIZE, 8,
                    EGL14.EGL_RENDERABLE_TYPE, EGL14.EGL_OPENGL_ES2_BIT, 0x3142, 1, EGL14.EGL_NONE};
        } else {
            attribs = new int[] {
                    EGL14.EGL_RED_SIZE, 8, EGL14.EGL_GREEN_SIZE, 8, EGL14.EGL_BLUE_SIZE, 8, EGL14.EGL_ALPHA_SIZE, 8,
                    EGL14.EGL_RENDERABLE_TYPE, EGL14.EGL_OPENGL_ES2_BIT, EGL14.EGL_NONE};
        }
        EGLConfig[] configs = new EGLConfig[1];
        int[] count = new int[1];
        if (!EGL14.eglChooseConfig(eglDisplay, attribs, 0, configs, 0, 1, count, 0) || count[0] <= 0) return null;
        return configs[0];
    }

    private static int compileShader(int type, String source) {
        int shader = GLES20.glCreateShader(type);
        GLES20.glShaderSource(shader, source);
        GLES20.glCompileShader(shader);
        int[] ok = new int[1];
        GLES20.glGetShaderiv(shader, GLES20.GL_COMPILE_STATUS, ok, 0);
        if (ok[0] == 0) {
            String log = GLES20.glGetShaderInfoLog(shader);
            GLES20.glDeleteShader(shader);
            throw new RuntimeException("shader compile failed: " + log);
        }
        return shader;
    }

    private static int makeProgram(String vs, String fs) {
        int v = compileShader(GLES20.GL_VERTEX_SHADER, vs);
        int f = compileShader(GLES20.GL_FRAGMENT_SHADER, fs);
        int program = GLES20.glCreateProgram();
        GLES20.glAttachShader(program, v);
        GLES20.glAttachShader(program, f);
        GLES20.glBindAttribLocation(program, 0, "aPos");
        GLES20.glBindAttribLocation(program, 1, "aTex");
        GLES20.glLinkProgram(program);
        int[] ok = new int[1];
        GLES20.glGetProgramiv(program, GLES20.GL_LINK_STATUS, ok, 0);
        GLES20.glDeleteShader(v);
        GLES20.glDeleteShader(f);
        if (ok[0] == 0) {
            String log = GLES20.glGetProgramInfoLog(program);
            GLES20.glDeleteProgram(program);
            throw new RuntimeException("program link failed: " + log);
        }
        return program;
    }

    private void createVirtualDisplay() {
        if (stopping || projection == null || displaySurface == null) return;
        virtualDisplay = projection.createVirtualDisplay("HyperViperStream", width, height, scaledDpi,
                DisplayManager.VIRTUAL_DISPLAY_FLAG_AUTO_MIRROR, displaySurface, null, glHandler);
        if (virtualDisplay == null) throw new RuntimeException("createVirtualDisplay failed");
    }

    private void drawQuad() {
        GLES20.glEnableVertexAttribArray(0);
        GLES20.glEnableVertexAttribArray(1);
        posBuffer.position(0);
        texBuffer.position(0);
        GLES20.glVertexAttribPointer(0, 2, GLES20.GL_FLOAT, false, 8, posBuffer);
        GLES20.glVertexAttribPointer(1, 2, GLES20.GL_FLOAT, false, 8, texBuffer);
        GLES20.glDrawArrays(GLES20.GL_TRIANGLE_STRIP, 0, 4);
        GLES20.glDisableVertexAttribArray(0);
        GLES20.glDisableVertexAttribArray(1);
    }

    /** Draws the SurfaceTexture (external OES texture) into the currently bound framebuffer. */
    private void drawCapture() {
        GLES20.glUseProgram(extProgram);
        GLES20.glActiveTexture(GLES20.GL_TEXTURE0);
        GLES20.glBindTexture(GLES11Ext.GL_TEXTURE_EXTERNAL_OES, captureTexId);
        GLES20.glUniform1i(extSamplerLoc, 0);
        GLES20.glUniformMatrix4fv(extTexMatrixLoc, 1, false, texMatrix, 0);
        drawQuad();
    }

    private void drawClean() {
        GLES20.glUseProgram(texProgram);
        GLES20.glActiveTexture(GLES20.GL_TEXTURE0);
        GLES20.glBindTexture(GLES20.GL_TEXTURE_2D, cleanTexId);
        GLES20.glUniform1i(texSamplerLoc, 0);
        drawQuad();
    }

    private void drawBlack() {
        GLES20.glBindFramebuffer(GLES20.GL_FRAMEBUFFER, 0);
        GLES20.glViewport(0, 0, width, height);
        GLES20.glClearColor(0f, 0f, 0f, 1f);
        GLES20.glClear(GLES20.GL_COLOR_BUFFER_BIT);
    }

    /** Called on glThread when the VirtualDisplay has produced a frame. */
    private void onFrameAvailable() {
        SurfaceTexture st = surfaceTexture;
        if (stopping || !glReady || st == null) return;
        try {
            st.updateTexImage();  // always consume, so the producer never stalls
            st.getTransformMatrix(texMatrix);
            long now = System.nanoTime();
            if (lastDrawNs != 0 && now - lastDrawNs < MIN_FRAME_NS) return;  // cap at ~30 fps
            lastDrawNs = now;
            boolean open = menuOpen.get();
            if (fboId != 0) {
                if (!open) {
                    // Copy the new frame into the "clean" texture. While the menu is open this is
                    // skipped, so the clean texture keeps holding the last game frame.
                    GLES20.glBindFramebuffer(GLES20.GL_FRAMEBUFFER, fboId);
                    GLES20.glViewport(0, 0, width, height);
                    drawCapture();
                    GLES20.glBindFramebuffer(GLES20.GL_FRAMEBUFFER, 0);
                    cleanReady = true;
                }
                GLES20.glBindFramebuffer(GLES20.GL_FRAMEBUFFER, 0);
                GLES20.glViewport(0, 0, width, height);
                if (cleanReady) drawClean();
                else {
                    GLES20.glClearColor(0f, 0f, 0f, 1f);
                    GLES20.glClear(GLES20.GL_COLOR_BUFFER_BIT);
                }
            } else {
                GLES20.glBindFramebuffer(GLES20.GL_FRAMEBUFFER, 0);
                GLES20.glViewport(0, 0, width, height);
                if (open) {
                    GLES20.glClearColor(0f, 0f, 0f, 1f);
                    GLES20.glClear(GLES20.GL_COLOR_BUFFER_BIT);
                } else {
                    drawCapture();
                }
            }
            EGLExt.eglPresentationTimeANDROID(eglDisplay, eglWindowSurface, now);
            if (!EGL14.eglSwapBuffers(eglDisplay, eglWindowSurface)) {
                Log.w(TAG, "eglSwapBuffers failed: 0x" + Integer.toHexString(EGL14.eglGetError()));
            }
            framesDrawn++;
        } catch (Throwable t) {
            Log.e(TAG, "draw failed", t);
            fail("Error: drawing the screen failed (" + shortMessage(t) + ")");
        }
    }

    private void releaseGl() {
        glReady = false;
        try {
            if (virtualDisplay != null) {
                virtualDisplay.release();
                virtualDisplay = null;
            }
        } catch (Exception ignored) {
            // already gone
        }
        try {
            if (displaySurface != null) {
                displaySurface.release();
                displaySurface = null;
            }
        } catch (Exception ignored) {
            // already gone
        }
        try {
            if (surfaceTexture != null) {
                surfaceTexture.setOnFrameAvailableListener(null);
                surfaceTexture.release();
                surfaceTexture = null;
            }
        } catch (Exception ignored) {
            // already gone
        }
        try {
            if (fboId != 0) GLES20.glDeleteFramebuffers(1, new int[] {fboId}, 0);
            int[] tex = new int[] {captureTexId, cleanTexId};
            if (tex[0] != 0 || tex[1] != 0) GLES20.glDeleteTextures(2, tex, 0);
            if (extProgram != 0) GLES20.glDeleteProgram(extProgram);
            if (texProgram != 0) GLES20.glDeleteProgram(texProgram);
        } catch (Exception ignored) {
            // context may already be gone
        }
        fboId = 0;
        captureTexId = cleanTexId = 0;
        extProgram = texProgram = 0;
        try {
            if (eglDisplay != EGL14.EGL_NO_DISPLAY) {
                EGL14.eglMakeCurrent(eglDisplay, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_CONTEXT);
                if (eglWindowSurface != EGL14.EGL_NO_SURFACE) EGL14.eglDestroySurface(eglDisplay, eglWindowSurface);
                if (eglContext != EGL14.EGL_NO_CONTEXT) EGL14.eglDestroyContext(eglDisplay, eglContext);
                EGL14.eglTerminate(eglDisplay);
            }
        } catch (Exception ignored) {
            // best effort
        }
        eglDisplay = EGL14.EGL_NO_DISPLAY;
        eglContext = EGL14.EGL_NO_CONTEXT;
        eglWindowSurface = EGL14.EGL_NO_SURFACE;
    }

    // ---- Stop / cleanup ----

    private void fail(String message) {
        requestStop(message);
    }

    /** Asks all threads to stop, then tears down and stops the service on a helper thread. */
    private synchronized void requestStop(String finalMessage) {
        if (stopStarted) return;
        finalStatus = finalMessage == null ? "Idle" : finalMessage;
        if (finalMessage != null && finalMessage.startsWith("Error")) setStatus(finalMessage);
        stopStarted = true;
        stopping = true;
        RtmpClient c = rtmp;
        if (c != null) c.close();  // unblocks a reconnect attempt or a blocked write
        if (!sRunning) {
            // Service was started only to stop; nothing to tear down.
            try {
                stopForeground(STOP_FOREGROUND_REMOVE);
            } catch (Exception ignored) {
                // not attached
            }
            stopSelf();
            return;
        }
        tearingDown = true;
        Thread teardown = new Thread(this::teardown, "hv-teardown");
        teardown.setDaemon(true);
        teardown.start();
    }

    private void teardown() {
        stopping = true;
        closeRtmp();
        if (glHandler != null) glHandler.post(this::releaseGl);
        if (setupThread != null) join(setupThread, 3000);
        if (drainThread != null) join(drainThread, 3000);
        if (glThread != null) {
            glThread.quitSafely();
            join(glThread, 3000);
        }
        // Make sure GL resources are gone even if the GL thread never ran them.
        if (virtualDisplay != null || surfaceTexture != null || eglDisplay != EGL14.EGL_NO_DISPLAY) {
            try {
                glHandler.post(this::releaseGl);
            } catch (Exception ignored) {
                // looper already quit; fall through to best-effort cleanup below
            }
            releaseGlFallback();
        }
        MediaCodec codec = encoder;
        encoder = null;
        if (codec != null) {
            try {
                codec.stop();
            } catch (Exception ignored) {
                // not started or already stopped
            }
            try {
                codec.release();
            } catch (Exception ignored) {
                // already released
            }
        }
        Surface input = encoderSurface;
        encoderSurface = null;
        if (input != null) {
            try {
                input.release();
            } catch (Exception ignored) {
                // already released
            }
        }
        MediaProjection mp = projection;
        projection = null;
        if (mp != null) {
            try {
                if (projectionCallback != null) mp.unregisterCallback(projectionCallback);
            } catch (Exception ignored) {
                // already stopped
            }
            try {
                mp.stop();
            } catch (Exception ignored) {
                // already stopped
            }
        }
        projectionCallback = null;
        if (projectionThread != null) {
            projectionThread.quitSafely();
            join(projectionThread, 1500);
        }
        synchronized (this) {
            tearingDown = false;
            try {
                stopForeground(STOP_FOREGROUND_REMOVE);
            } catch (Exception ignored) {
                // already detached
            }
            stopSelf();  // before sRunning = false, so a new Start never races this stopSelf
            sRunning = false;
            setStatus(finalStatus == null ? "Idle" : finalStatus);
        }
    }

    /** Fallback cleanup when the GL thread is gone. Only releases native Android objects. */
    private void releaseGlFallback() {
        try {
            if (virtualDisplay != null) {
                virtualDisplay.release();
                virtualDisplay = null;
            }
        } catch (Exception ignored) {
            // already gone
        }
        try {
            if (displaySurface != null) {
                displaySurface.release();
                displaySurface = null;
            }
        } catch (Exception ignored) {
            // already gone
        }
        try {
            if (surfaceTexture != null) {
                surfaceTexture.release();
                surfaceTexture = null;
            }
        } catch (Exception ignored) {
            // already gone
        }
        glReady = false;
    }

    private static void join(Thread t, long ms) {
        try {
            t.join(ms);
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
        }
    }

    private static String shortMessage(Throwable t) {
        String m = t.getMessage();
        if (m == null || m.trim().isEmpty()) m = t.getClass().getSimpleName();
        m = m.replace('\n', ' ').trim();
        return m.length() > 80 ? m.substring(0, 80) + "..." : m;
    }

    // ---- Notification ----

    private void createNotificationChannel() {
        NotificationManager nm = (NotificationManager) getSystemService(NOTIFICATION_SERVICE);
        if (nm == null) return;
        NotificationChannel channel = new NotificationChannel(CHANNEL, "HyperViper Streamer", NotificationManager.IMPORTANCE_LOW);
        channel.setDescription("Shown while the headset screen is streaming");
        nm.createNotificationChannel(channel);
    }

    private Notification buildNotification() {
        Intent stop = new Intent(this, StreamService.class).setAction(ACTION_STOP);
        PendingIntent stopPi = PendingIntent.getService(this, 1, stop, PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE);
        Intent open = new Intent(this, MainActivity.class);
        PendingIntent openPi = PendingIntent.getActivity(this, 2, open, PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE);
        Notification.Builder b = new Notification.Builder(this, CHANNEL)
                .setSmallIcon(getApplicationInfo().icon)
                .setContentTitle("HyperViper Streamer")
                .setContentText("Streamer Mode is active - the menu stays out of the stream")
                .setContentIntent(openPi)
                .setOngoing(true)
                .setOnlyAlertOnce(true)
                .addAction(new Notification.Action.Builder(android.R.drawable.ic_media_pause, "Stop Stream", stopPi).build());
        return b.build();
    }

    // ---- Loopback menu-state link (native menu -> launcher) ----

    private static synchronized void startMenuServer() {
        if (sMenuThread != null && sMenuThread.isAlive() && sMenuServer != null && !sMenuServer.isClosed()) return;
        try {
            ServerSocket server = new ServerSocket();
            server.setReuseAddress(true);
            server.bind(new InetSocketAddress(InetAddress.getByName("127.0.0.1"), MENU_PORT));
            sMenuServer = server;
        } catch (IOException e) {
            Log.w(TAG, "Menu link port " + MENU_PORT + " is not available: " + e.getMessage());
            return;
        }
        Thread t = new Thread(() -> {
            ServerSocket server = sMenuServer;
            while (server != null && !server.isClosed()) {
                try (Socket client = server.accept()) {
                    client.setSoTimeout(1500);
                    BufferedReader reader = new BufferedReader(new InputStreamReader(client.getInputStream(), StandardCharsets.US_ASCII));
                    String line = reader.readLine();
                    boolean ok = false;
                    if (line != null && line.startsWith("GET ")) {
                        String target = line.substring(4).trim();
                        int sp = target.indexOf(' ');
                        if (sp >= 0) target = target.substring(0, sp);
                        if (target.startsWith("/menu")) {
                            int q = target.indexOf("open=");
                            if (q >= 0 && q + 5 < target.length()) {
                                char v = target.charAt(q + 5);
                                if (v == '0' || v == '1') {
                                    menuOpen.set(v == '1');
                                    ok = true;
                                }
                            }
                        }
                    }
                    String body = ok ? "ok" : "bad request";
                    String response = "HTTP/1.1 " + (ok ? "200 OK" : "400 Bad Request") + "\r\n"
                            + "Content-Type: text/plain\r\nContent-Length: " + body.length() + "\r\nConnection: close\r\n\r\n" + body;
                    OutputStream out = client.getOutputStream();
                    out.write(response.getBytes(StandardCharsets.US_ASCII));
                    out.flush();
                } catch (SocketTimeoutException ignored) {
                    // client connected but sent nothing; keep serving
                } catch (IOException e) {
                    if (server != null && !server.isClosed()) Log.w(TAG, "Menu link read failed: " + e.getMessage());
                }
            }
        }, "hv-menu-link");
        t.setDaemon(true);
        sMenuThread = t;
        t.start();
    }

    private static synchronized void stopMenuServer() {
        ServerSocket server = sMenuServer;
        sMenuServer = null;
        if (server != null) {
            try {
                server.close();
            } catch (IOException ignored) {
                // already closed
            }
        }
        sMenuThread = null;
        menuOpen.set(false);
    }
}
