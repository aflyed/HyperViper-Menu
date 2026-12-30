// SPDX-License-Identifier: GPL-3.0-or-later
package com.hyperviper.launcher;

import android.Manifest;
import android.animation.ObjectAnimator;
import android.animation.ValueAnimator;
import android.app.Activity;
import android.media.projection.MediaProjectionManager;
import android.os.Build;
import android.text.InputType;
import android.text.method.PasswordTransformationMethod;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.res.ColorStateList;
import android.net.Uri;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.text.Editable;
import android.text.TextWatcher;
import android.view.Gravity;
import android.view.View;
import android.view.animation.DecelerateInterpolator;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.Switch;
import android.widget.TextView;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.PrintWriter;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.security.KeyFactory;
import java.security.spec.X509EncodedKeySpec;
import java.text.DateFormat;
import java.util.Date;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

import static com.hyperviper.launcher.Ui.*;

public final class MainActivity extends Activity {
    private static final String UNREACHABLE = "Updates can't be reached right now. You can still launch the build you have.";
    private static final String[] TABS = {"Launch", "Updates", "Console", "Stream", "Sounds", "Settings"};
    private static final String GAME = "com.AnotherAxiom.GorillaTag";
    private static final int PICK_GAME_APK = 4102;
    private static final int REQUEST_STREAM = 4103;
    private static final int REQUEST_NOTIFICATIONS = 4104;
    private static final int REQUEST_SOUND = 4105;
    private static final String[] STREAM_TARGETS = {"TikTok", "YouTube", "PC / Localhost"};
    private static final String[] STREAM_URLS = {"rtmp://push.tiktok.com/live/", "rtmp://a.rtmp.youtube.com/live2/", "rtmp://127.0.0.1:1935/live/"};
    private static final String[] STREAM_KEYS = {"", "", "hyperviper"};

    private final Handler screen = new Handler(Looper.getMainLooper());
    private final ExecutorService work = Executors.newSingleThreadExecutor();  // one job at a time
    private final ExecutorService rootWork = Executors.newSingleThreadExecutor();  // may wait for a popup
    private final Root root = new Root();
    private SharedPreferences settings;
    private File folder, log, crash;
    private Updater updater;
    private String setupError;
    private volatile String onlineUrl = "";  // where published builds are; empty if this launcher was built without one

    private final View[] pages = new View[TABS.length];
    private final TextView[] tabs = new TextView[TABS.length];
    private View marker, helpCard;
    private int tab = -1;

    private Ui.LaunchButton launch;
    private Ui.Light light;
    private TextView rootText, rootHelp, step, build, updateText, installedText, console, gameText, installGame;
    private ProgressBar progress;
    private boolean rooted, busy, watching, installing;
    private long launchedAt;

    // ---- Stream tab ----
    private final Handler streamPoll = new Handler(Looper.getMainLooper());
    private final TextView[] streamTargetButtons = new TextView[STREAM_TARGETS.length];
    private TextView streamStatus, streamInfo, streamStart, streamStop;
    private EditText streamUrl, streamKey;
    private int streamTarget;
    private String streamNote = "Idle";
    private boolean loadingStreamFields;

    // ---- Sounds tab ----
    private LinearLayout soundList;
    private TextView soundStatus;
    private final Runnable streamTick = new Runnable() {
        @Override public void run() {
            refreshStreamStatus();
            streamPoll.postDelayed(this, 500);
        }
    };

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        settings = getSharedPreferences("settings", MODE_PRIVATE);
        folder = new File(getFilesDir(), "menu");
        log = new File(getFilesDir(), "launch.log");
        crash = new File(getFilesDir(), "crash.txt");
        Thread.UncaughtExceptionHandler usual = Thread.getDefaultUncaughtExceptionHandler();
        Thread.setDefaultUncaughtExceptionHandler((t, e) -> {  // shown in the Console tab next time
            try (PrintWriter out = new PrintWriter(crash)) {
                e.printStackTrace(out);
            } catch (IOException ignored) {
                // nothing more can be done
            }
            if (usual != null) usual.uncaughtException(t, e);
        });

        if (Build.VERSION.SDK_INT >= 33 && checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED)
            requestPermissions(new String[] {Manifest.permission.POST_NOTIFICATIONS}, REQUEST_NOTIFICATIONS);
        SoundServer.start(this);  // 127.0.0.1:47805 for the in-game Soundboard mod
        setContentView(buildScreen());
        show(0);
        showInstalled();
        readConsole();
        showGameStatus();
        // The app was closed while a launch was still going
        String earlier = output();
        if (!earlier.isEmpty() && !earlier.contains("\nEXIT ") && System.currentTimeMillis() - log.lastModified() < 120_000) {
            launchedAt = log.lastModified();
            watching = true;
            setBusy(true);
            screen.post(this::watchLaunch);
        }
        work.execute(() -> {
            setUp();
            screen.post(() -> {
                showInstalled();
                showGameStatus();
                if (setupError == null && settings.getBoolean("checkOnOpen", false)) checkForUpdates();
            });
        });
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (!rooted) checkRoot();  // coming back from the root app, for example
        showGameStatus();
        streamPoll.removeCallbacks(streamTick);
        streamPoll.post(streamTick);
    }

    @Override
    protected void onPause() {
        streamPoll.removeCallbacks(streamTick);
        super.onPause();
    }

    @Override
    protected void onDestroy() {
        SoundServer.stop();
        screen.removeCallbacksAndMessages(null);
        streamPoll.removeCallbacks(streamTick);
        work.shutdown();
        rootWork.shutdown();
        super.onDestroy();
    }

    // ---- Work, always off the main thread ----

    /** Unpacks the menu that comes inside this app, unless a newer one is already installed. */
    private void setUp() {
        // Left over from the version that had a second game
        File old = new File(getFilesDir(), "menu-ac");
        File[] left = old.listFiles();
        if (left != null) for (File f : left) f.delete();
        old.delete();
        try {
            onlineUrl = new String(asset("online.txt"), StandardCharsets.UTF_8).trim();
            byte[] key = asset("update-key.der");
            updater = new Updater(KeyFactory.getInstance("EC").generatePublic(new X509EncodedKeySpec(key)), folder);
            Updater.Build own = new Updater.Build(new String(asset("menu.txt"), StandardCharsets.UTF_8).trim());
            if (updater.isNew(own)) updater.install(own, asset("menu.zip"));
            File injector = new File(folder, "frida-inject");
            long size = Long.parseLong(new String(asset("frida-size.txt"), StandardCharsets.UTF_8).trim());
            if (injector.length() != size) {
                say("Unpacking (first start only)...");
                File temp = new File(folder, "frida-inject.new");
                try (InputStream in = getAssets().open("frida-inject"); FileOutputStream out = new FileOutputStream(temp)) {
                    byte[] buffer = new byte[1 << 18];
                    for (int n; (n = in.read(buffer)) > 0; ) out.write(buffer, 0, n);
                }
                if (temp.length() != size || !temp.renameTo(injector)) throw new IOException("not enough space on the headset?");
                say("");
            }
            setupError = null;
        } catch (Exception e) {
            setupError = "Couldn't unpack the menu: " + e.getMessage();
            say(setupError);
        }
    }

    /** Installs the newest build, published or on the home network. Returns what happened, in words. Throws if it couldn't. */
    private String update() throws Exception {
        if (updater == null) throw new IOException(setupError);
        Updater.Answer near = null, online = null;
        Exception why = null;
        String address = settings.getString("pc", "").trim();
        try {
            if (address.isEmpty()) address = Updater.find(Updater.FIND_PORT, 1000);
            else if (!address.contains(":")) address += ":" + Updater.HTTP_PORT;
            if (address != null) near = updater.ask(address, () -> say("Preparing the newest build..."));
        } catch (Exception e) {
            why = e;
        }
        if (!onlineUrl.isEmpty()) {
            try {
                online = updater.online(onlineUrl);
            } catch (Exception e) {
                why = e;
            }
        }
        if (near == null && online == null) {
            if (why != null) throw why;
            return UNREACHABLE;
        }
        Updater.Answer best = near == null || near.build == null || (online != null && online.build.built > near.build.built) ? online : near;
        String result = "You have the newest build.";
        if (best != null && best.build != null && updater.isNew(best.build)) {
            say("Downloading build " + best.build.version + "...");
            updater.install(best.build, best.zip != null ? best.zip : updater.download(address, best.build));
            result = "Installed build " + best.build.version + ".";
        }
        if (near != null && !near.error.isEmpty()) result = "The newest build has an error, so the last working one is kept:\n" + near.error;
        return result;
    }

    private static String updateError(Exception e) {
        if (e instanceof java.net.SocketException || e instanceof java.net.SocketTimeoutException || e instanceof java.net.UnknownHostException
                || e instanceof javax.net.ssl.SSLException)
            return UNREACHABLE;
        return "Update failed: " + e.getMessage();
    }

    private void checkForUpdates() {
        if (busy) return;
        setBusy(true);
        say("Checking for updates...");
        work.execute(() -> {
            String result;
            try {
                result = update();
            } catch (Exception e) {
                result = updateError(e);
            }
            String shown = result;
            screen.post(() -> {
                updateText.setText(shown);
                step.setText(shown.split("\n")[0]);
                showInstalled();
                setBusy(false);
            });
        });
    }

    private void checkRoot() {
        light.show(AMBER);
        rootText.setText("Checking for root...");
        String custom = settings.getString("su", "").trim();
        rootWork.execute(() -> {
            boolean yes = root.check(custom);
            screen.post(() -> showRoot(yes));
        });
    }

    private void launch() {
        if (busy || !rooted) return;
        if (!isGameInstalled()) {
            showGameStatus();
            step.setText("Gorilla Tag is not installed. Tap Install Gorilla Tag APK first.");
            return;
        }
        setBusy(true);
        boolean restart = settings.getBoolean("restart", false), updateFirst = settings.getBoolean("updateFirst", false);
        work.execute(() -> {
            String note = "";
            if (setupError != null) setUp();
            if (setupError != null) {
                screen.post(() -> setBusy(false));
                return;
            }
            if (updateFirst) {
                say("Checking for a new build...");
                try {
                    note = update();
                } catch (Exception e) {
                    note = updateError(e);
                }
            }
            boolean started = false;
            try (FileOutputStream out = new FileOutputStream(log)) {
                out.write(("Build " + updater.installed().version + "\n" + (note.isEmpty() ? "" : note + "\n")).getBytes(StandardCharsets.UTF_8));
            } catch (IOException e) {
                say("Couldn't write the log: " + e.getMessage());
            }
            // The script writes to its own file, so the note above stays readable
            File output = new File(getFilesDir(), "script.log");
            try {
                new FileOutputStream(output).close();  // empties it
                started = root.start(new File(folder, "run.sh"), output, restart);
            } catch (IOException e) {
                say("Couldn't write the log: " + e.getMessage());
            }
            boolean ok = started;
            String updated = note;
            screen.post(() -> {
                showInstalled();
                if (!updated.isEmpty()) updateText.setText(updated);
                if (!ok) {
                    step.setText("Root stopped working. Turn it on again, then press Check Again.");
                    showRoot(false);
                    setBusy(false);
                    return;
                }
                launchedAt = System.currentTimeMillis();
                watching = true;
                watchLaunch();
            });
        });
    }

    // ---- Showing what's going on ----

    private void say(String s) {
        screen.post(() -> {
            step.setText(s);
            if (!s.isEmpty()) updateText.setText(s);
        });
    }

    private String output() {
        return read(new File(getFilesDir(), "script.log"));
    }

    /** Follows the script's output until it says EXIT. */
    private void watchLaunch() {
        if (!watching) return;
        progress.setIndeterminate(false);
        String out = output();
        readConsole();
        float seconds = (System.currentTimeMillis() - launchedAt) / 1000f;
        String[] lines = out.trim().split("\n");
        String last = lines[lines.length - 1];
        boolean done = last.startsWith("EXIT ");
        if (done || seconds > 240) {
            watching = false;
            setBusy(false);
            progress.setProgress(done && last.equals("EXIT 0") ? 1000 : 0, true);
            String stop = "It stopped without saying why. See the Console tab.";
            for (String l : lines) if (l.startsWith("STOP: ")) stop = l.substring(6);
            step.setText(done && last.equals("EXIT 0") ? "HyperViper is loaded! Hold Y in the game to open it."
                    : done ? stop : "This is taking too long. See the Console tab.");
            return;
        }
        // Roughly how far along each message is
        String[] marks = {"Stopping", "Opening", "Waiting 30", "Loading into", "Loaded. Waiting"};
        int[] from = {60, 120, 180, 640, 740}, to = {110, 170, 620, 720, 980};
        for (int i = marks.length - 1; i >= 0; i--) {
            if (!out.contains(marks[i])) continue;
            int now = Math.max(from[i], progress.getProgress());
            progress.setProgress(Math.min(to[i], now + 5), true);
            break;
        }
        if (!last.isEmpty()) step.setText(last);
        screen.postDelayed(this::watchLaunch, 400);
    }

    private void readConsole() {
        String text = read(crash);
        if (!text.isEmpty()) text = "The launcher crashed last time:\n" + text + "\n";
        text += read(log) + output();
        String shown = text.isEmpty() ? "Nothing here yet. Press Launch and the commands' output shows up here." : text;
        if (!shown.contentEquals(console.getText())) console.setText(shown);
    }

    private void setBusy(boolean on) {
        busy = on;
        progress.animate().alpha(on ? 1 : 0).setDuration(250);
        if (on) progress.setProgress(0);
        progress.setIndeterminate(on && !watching);
        launch.setReady(rooted && !on);
        showGameStatus();
    }

    private void showRoot(boolean yes) {
        rooted = yes;
        light.show(yes ? GREEN : RED);
        rootText.setText(yes ? "Rooted! Ready To Launch" : "Not Rooted");
        helpCard.setVisibility(yes ? View.GONE : View.VISIBLE);
        launch.setReady(yes && !busy);
        showGameStatus();
    }

    // ---- Gorilla Tag install ----

    private boolean isGameInstalled() {
        try {
            getPackageManager().getPackageInfo(GAME, 0);
            return true;
        } catch (PackageManager.NameNotFoundException e) {
            return false;
        }
    }

    private void showGameStatus() {
        if (gameText == null || installGame == null) return;
        boolean installed = isGameInstalled(), canInstall = rooted && !busy && !installing;
        if (installed) gameText.setText("Installed. Launch loads the menu into Gorilla Tag and opens it.");
        else if (!rooted) gameText.setText("Not installed. Root is needed to install it. Pick a Gorilla Tag APK you own.");
        else gameText.setText("Not installed. Pick a Gorilla Tag APK on this headset to install it.");
        installGame.setVisibility(installed ? View.GONE : View.VISIBLE);
        installGame.setEnabled(canInstall);
        installGame.setAlpha(canInstall ? 1f : 0.45f);
    }

    private void pickGameApk() {
        if (busy || installing) return;
        if (!rooted) {
            step.setText("Root is needed to install Gorilla Tag. Turn root on first.");
            return;
        }
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("*/*");
        intent.putExtra(Intent.EXTRA_MIME_TYPES, new String[] {
                "application/vnd.android.package-archive", "application/zip", "application/octet-stream"});
        try {
            startActivityForResult(intent, PICK_GAME_APK);
        } catch (Exception e) {
            step.setText("No file picker is available on this headset.");
        }
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode == REQUEST_STREAM) {
            onStreamConsent(resultCode, data);
            return;
        }
        if (requestCode == REQUEST_SOUND) {
            if (resultCode == RESULT_OK && data != null && data.getData() != null) importSound(data.getData());
            return;
        }
        if (requestCode != PICK_GAME_APK || resultCode != RESULT_OK || data == null || data.getData() == null) return;
        installGameApk(data.getData());
    }

    private void installGameApk(Uri uri) {
        setBusy(true);
        installing = true;
        showGameStatus();
        step.setText("Copying the Gorilla Tag APK...");
        File apk = new File(getFilesDir(), "gorilla-tag-install.apk");
        work.execute(() -> {
            String problem = null;
            try (InputStream in = getContentResolver().openInputStream(uri); FileOutputStream out = new FileOutputStream(apk)) {
                if (in == null) throw new IOException("The file could not be opened.");
                byte[] buffer = new byte[1 << 18];
                for (int n; (n = in.read(buffer)) > 0; ) out.write(buffer, 0, n);
            } catch (Exception e) {
                problem = "Couldn't copy the APK: " + e.getMessage();
            }
            if (problem == null) {
                PackageInfo info = getPackageManager().getPackageArchiveInfo(apk.getPath(), 0);
                if (info == null) problem = "That file is not a valid APK.";
                else if (!GAME.equals(info.packageName)) problem = "That APK is not Gorilla Tag (found " + info.packageName + ").";
            }
            if (problem != null) {
                String why = problem;
                screen.post(() -> finishGameInstall(why, false));
                return;
            }
            screen.post(() -> step.setText("Installing Gorilla Tag... This can take a minute."));
            rootWork.execute(() -> {
                String result = root.install(apk);
                boolean ok = result != null && result.contains("Success") && isGameInstalled();
                String detail = result == null ? "root command timed out" : result.trim();
                if (detail.isEmpty()) detail = "unknown error";
                String message = ok ? "Gorilla Tag installed. Press Launch." : "Couldn't install Gorilla Tag: " + detail;
                screen.post(() -> finishGameInstall(message, ok));
            });
        });
    }

    private void finishGameInstall(String message, boolean ok) {
        installing = false;
        setBusy(false);
        step.setText(message);
        if (!ok) updateText.setText(message);
        appendLog("\n--- Gorilla Tag install ---\n" + message + "\n");
        showGameStatus();
        readConsole();
    }

    private void appendLog(String text) {
        try (FileOutputStream out = new FileOutputStream(log, true)) {
            out.write(text.getBytes(StandardCharsets.UTF_8));
        } catch (IOException ignored) {
            // the Console tab just misses this note
        }
    }

    private void showInstalled() {
        Updater.Build b = updater == null ? null : updater.installed();
        String when = b == null ? "" : DateFormat.getDateTimeInstance(DateFormat.MEDIUM, DateFormat.SHORT).format(new Date(b.built * 1000));
        build.setText(b == null ? "" : "Build " + b.version);
        installedText.setText(b == null ? "Unpacking..." : "Build " + b.version + "\nMade " + when);
    }

    private void show(int to) {
        if (to == tab) return;
        int from = tab;
        tab = to;
        for (int i = 0; i < TABS.length; i++) {
            tabs[i].setTextColor(i == to ? TEXT : DIM);
            View page = pages[i];
            page.animate().cancel();
            if (i == to) {
                page.setVisibility(View.VISIBLE);
                page.setAlpha(0);
                page.setTranslationY(dp(this, from < 0 ? 0 : to > from ? 36 : -36));
                page.animate().alpha(1).translationY(0).setDuration(240).setInterpolator(new DecelerateInterpolator()).withEndAction(null);
            } else if (i == from) {
                page.animate().alpha(0).setDuration(120).withEndAction(() -> page.setVisibility(View.INVISIBLE));
            } else {
                page.setVisibility(View.INVISIBLE);
            }
        }
        marker.animate().translationY(to * dp(this, 56)).setDuration(240).setInterpolator(new DecelerateInterpolator());
        if (to == 2) readConsole();
        if (to == 3) refreshStreamStatus();
        if (to == 4) refreshSounds();
    }

    // ---- The screen ----

    private View buildScreen() {
        FrameLayout all = new FrameLayout(this);
        // Purple glow over black that fades in and out, like the menu in the game
        View glow = new View(this);
        GradientDrawable g = new GradientDrawable(GradientDrawable.Orientation.TL_BR, new int[] {0xFF6A1BB8, 0xFF220A3D, 0xFF000000});
        glow.setBackground(g);
        all.addView(glow, new FrameLayout.LayoutParams(FILL, FILL));
        ObjectAnimator fade = ObjectAnimator.ofFloat(glow, "alpha", 0.75f, 0.2f).setDuration(3200);
        fade.setRepeatCount(ValueAnimator.INFINITE);
        fade.setRepeatMode(ValueAnimator.REVERSE);
        fade.start();

        LinearLayout split = new LinearLayout(this);
        all.addView(split, new FrameLayout.LayoutParams(FILL, FILL));
        split.addView(buildTabs(), new LinearLayout.LayoutParams(dp(this, 212), FILL));
        FrameLayout content = new FrameLayout(this);
        split.addView(content, new LinearLayout.LayoutParams(0, FILL, 1));
        LinearLayout[] bodies = {launchPage(), updatesPage(), consolePage(), streamPage(), soundsPage(), settingsPage()};
        for (int i = 0; i < bodies.length; i++) {
            bodies[i].setPadding(dp(this, 28), dp(this, 28), dp(this, 28), dp(this, 28));
            ScrollView scroll = new ScrollView(this);
            scroll.setFillViewport(true);
            scroll.setVerticalScrollBarEnabled(false);
            scroll.addView(bodies[i]);
            pages[i] = scroll;
            content.addView(scroll, new FrameLayout.LayoutParams(FILL, FILL));
        }
        return all;
    }

    private View buildTabs() {
        LinearLayout side = column(this);
        side.setBackgroundColor(0x66000000);
        side.setPadding(dp(this, 14), dp(this, 28), dp(this, 14), dp(this, 20));
        TextView name = text(this, "HyperViper", 24, TEXT, true);
        name.setPadding(dp(this, 12), 0, 0, 0);
        side.addView(name);
        TextView sub = text(this, "Launcher", 14, DIM, false);
        sub.setPadding(dp(this, 12), 0, 0, 0);
        side.addView(sub);

        FrameLayout stack = new FrameLayout(this);
        marker = new View(this);
        marker.setBackground(box(this, 14, PURPLE, DEEP));
        stack.addView(marker, new FrameLayout.LayoutParams(FILL, dp(this, 48)));
        for (int i = 0; i < TABS.length; i++) {
            int index = i;
            TextView t = text(this, TABS[i], 17, DIM, true);
            t.setGravity(Gravity.CENTER_VERTICAL);
            t.setPadding(dp(this, 18), 0, 0, 0);
            t.setOnClickListener(v -> show(index));
            springy(t);
            FrameLayout.LayoutParams p = new FrameLayout.LayoutParams(FILL, dp(this, 48));
            p.topMargin = i * dp(this, 56);
            stack.addView(t, p);
            tabs[i] = t;
        }
        side.addView(stack, size(this, FILL, WRAP, 26));
        return side;
    }

    private LinearLayout launchPage() {
        LinearLayout page = column(this);
        page.setGravity(Gravity.CENTER_VERTICAL);
        page.addView(text(this, "HyperViper Root Menu", 34, TEXT, true));
        build = text(this, "", 15, DIM, false);
        page.addView(build);

        LinearLayout row = row(this);
        launch = new Ui.LaunchButton(this);
        launch.setOnClickListener(v -> launch());
        row.addView(launch, new LinearLayout.LayoutParams(dp(this, 270), dp(this, 96)));
        light = new Ui.Light(this);
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(dp(this, 34), dp(this, 34));
        p.leftMargin = dp(this, 20);
        row.addView(light, p);
        rootText = text(this, "", 19, TEXT, true);
        rootText.setPadding(dp(this, 8), 0, 0, 0);
        row.addView(rootText, new LinearLayout.LayoutParams(0, WRAP, 1));
        row.setClipToPadding(false);
        row.setClipChildren(false);
        page.setClipChildren(false);
        page.addView(row, size(this, FILL, WRAP, 28));

        progress = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        progress.setMax(1000);
        progress.setAlpha(0);
        progress.setProgressTintList(ColorStateList.valueOf(0xFFB046FF));
        progress.setIndeterminateTintList(ColorStateList.valueOf(0xFFB046FF));
        page.addView(progress, size(this, FILL, dp(this, 14), 22));
        step = text(this, "", 16, DIM, false);
        page.addView(step, size(this, FILL, WRAP, 6));

        LinearLayout game = card(this);
        game.addView(text(this, "Gorilla Tag", 15, TEXT, true));
        gameText = text(this, "", 14, DIM, false);
        game.addView(gameText, size(this, FILL, WRAP, 4));
        installGame = button(this, "Install Gorilla Tag APK", this::pickGameApk);
        game.addView(installGame, size(this, WRAP, WRAP, 10));
        page.addView(game, size(this, FILL, WRAP, 16));

        LinearLayout help = card(this);
        rootHelp = text(this, "The menu needs root to get into the game. Turn root on, allow HyperViper Launcher if a popup asks, then check again.", 15, DIM, false);
        helpCard = help;
        help.addView(rootHelp);
        help.addView(button(this, "Check Again", () -> {
            if (!busy) checkRoot();
        }), size(this, WRAP, WRAP, 12));
        page.addView(help, size(this, FILL, WRAP, 22));
        return page;
    }

    private LinearLayout updatesPage() {
        LinearLayout page = column(this);
        page.addView(text(this, "Updates", 28, TEXT, true));
        LinearLayout have = card(this);
        have.addView(text(this, "Installed", 14, DIM, true));
        installedText = text(this, "", 18, TEXT, false);
        have.addView(installedText, size(this, FILL, WRAP, 4));
        page.addView(have, size(this, FILL, WRAP, 18));
        LinearLayout get = card(this);
        get.addView(text(this, "Newest", 14, DIM, true));
        updateText = text(this, "Check to see if there's a newer build.", 16, TEXT, false);
        get.addView(updateText, size(this, FILL, WRAP, 4));
        get.addView(button(this, "Check For Updates", this::checkForUpdates), size(this, WRAP, WRAP, 14));
        page.addView(get, size(this, FILL, WRAP, 14));
        TextView how = text(this, "Every update is checked before it's installed, and anything that isn't a real HyperViper build is blocked.", 14, DIM, false);
        page.addView(how, size(this, FILL, WRAP, 16));
        return page;
    }

    private LinearLayout consolePage() {
        LinearLayout page = column(this);
        LinearLayout top = row(this);
        top.addView(text(this, "Console", 28, TEXT, true), new LinearLayout.LayoutParams(0, WRAP, 1));
        top.addView(button(this, "Copy", () -> ((ClipboardManager) getSystemService(CLIPBOARD_SERVICE))
                .setPrimaryClip(ClipData.newPlainText("HyperViper", console.getText()))));
        page.addView(top);
        LinearLayout box = card(this);
        console = text(this, "", 13, TEXT, false);
        console.setTypeface(Typeface.MONOSPACE);
        console.setTextIsSelectable(true);
        box.addView(console);
        page.addView(box, size(this, FILL, WRAP, 18));
        return page;
    }

    private LinearLayout streamPage() {
        LinearLayout page = column(this);
        page.addView(text(this, "Streamer Mode", 28, TEXT, true));
        page.addView(text(this, "Send the headset screen straight to a live stream. Turn on Streamer Mode in the menu so the menu never shows up in the stream.", 14, DIM, false), size(this, FILL, WRAP, 6));

        LinearLayout target = card(this);
        target.addView(text(this, "Stream target", 14, DIM, true));
        LinearLayout choices = row(this);
        for (int i = 0; i < STREAM_TARGETS.length; i++) {
            final int pick = i;
            TextView pill = text(this, STREAM_TARGETS[i], 15, TEXT, true);
            pill.setGravity(Gravity.CENTER);
            pill.setPadding(dp(this, 10), dp(this, 12), dp(this, 10), dp(this, 12));
            pill.setOnClickListener(v -> pickStreamTarget(pick));
            springy(pill);
            LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(0, WRAP, 1);
            if (i > 0) p.leftMargin = dp(this, 8);
            choices.addView(pill, p);
            streamTargetButtons[i] = pill;
        }
        target.addView(choices, size(this, FILL, WRAP, 10));
        page.addView(target, size(this, FILL, WRAP, 16));

        LinearLayout config = card(this);
        config.addView(text(this, "RTMP URL", 15, TEXT, true));
        streamUrl = input(this, "rtmp://...", "");
        streamUrl.addTextChangedListener(streamWatcher(true));
        config.addView(streamUrl, size(this, FILL, WRAP, 6));
        config.addView(text(this, "Stream key", 15, TEXT, true), size(this, FILL, WRAP, 14));
        streamKey = input(this, "Stream key", "");
        streamKey.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        streamKey.setTransformationMethod(PasswordTransformationMethod.getInstance());
        streamKey.addTextChangedListener(streamWatcher(false));
        config.addView(streamKey, size(this, FILL, WRAP, 6));
        streamInfo = text(this, "", 13, DIM, false);
        config.addView(streamInfo, size(this, FILL, WRAP, 12));
        page.addView(config, size(this, FILL, WRAP, 12));

        LinearLayout control = card(this);
        streamStatus = text(this, "Idle", 17, TEXT, true);
        control.addView(streamStatus);
        LinearLayout buttons = row(this);
        streamStart = button(this, "Start Stream", this::startStreamFlow);
        streamStop = button(this, "Stop Stream", this::stopStream);
        buttons.addView(streamStart, new LinearLayout.LayoutParams(0, WRAP, 1));
        LinearLayout.LayoutParams stopParams = new LinearLayout.LayoutParams(0, WRAP, 1);
        stopParams.leftMargin = dp(this, 10);
        buttons.addView(streamStop, stopParams);
        control.addView(buttons, size(this, FILL, WRAP, 12));
        page.addView(control, size(this, FILL, WRAP, 12));

        LinearLayout help = card(this);
        help.addView(text(this, "How it works", 14, DIM, true));
        help.addView(text(this, "1. Start the stream here. Allow screen capture when the headset asks.\n"
                + "2. In Gorilla Tag open Menu Settings and turn on Streamer Mode. While the menu is open, the launcher keeps showing the last clean game frame in the stream.\n"
                + "3. For chat, turn on Stream Chat (R3) in Menu Settings and run streamer/hypervipers_stream_chat.py on a PC. Connect the PC with \"adb reverse tcp:47802 tcp:47802\".\n"
                + "PC / Localhost target: run the helper's relay on the PC, use \"adb reverse tcp:1935 tcp:1935\", and the PC forwards the stream to YouTube.\n"
                + "Video only: no game sound or microphone is sent.", 13, DIM, false), size(this, FILL, WRAP, 6));
        page.addView(help, size(this, FILL, WRAP, 12));

        refreshStreamTargets();
        loadStreamFields();
        refreshStreamStatus();
        return page;
    }

    private TextWatcher streamWatcher(boolean isUrl) {
        return new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int a, int b, int c) {}
            @Override public void onTextChanged(CharSequence s, int a, int b, int c) {}
            @Override public void afterTextChanged(Editable s) {
                if (loadingStreamFields) return;
                settings.edit().putString((isUrl ? "streamUrl" : "streamKey") + streamTarget, s.toString()).apply();
            }
        };
    }

    private void loadStreamFields() {
        streamTarget = settings.getInt("streamTarget", 0);
        if (streamTarget < 0 || streamTarget >= STREAM_TARGETS.length) streamTarget = 0;
        loadingStreamFields = true;
        streamUrl.setText(settings.getString("streamUrl" + streamTarget, STREAM_URLS[streamTarget]));
        streamKey.setText(settings.getString("streamKey" + streamTarget, STREAM_KEYS[streamTarget]));
        loadingStreamFields = false;
        streamInfo.setText(streamInfoFor(streamTarget));
        refreshStreamTargets();
    }

    private void pickStreamTarget(int pick) {
        if (pick == streamTarget) return;
        streamTarget = pick;
        settings.edit().putInt("streamTarget", streamTarget).apply();
        loadStreamFields();
    }

    private void refreshStreamTargets() {
        for (int i = 0; i < streamTargetButtons.length; i++) {
            TextView b = streamTargetButtons[i];
            if (b == null) continue;
            boolean on = i == streamTarget;
            b.setBackground(box(this, 14, on ? PURPLE : 0xFF2A1847));
            b.setTextColor(on ? TEXT : DIM);
        }
    }

    private String streamInfoFor(int target) {
        if (target == 0)
            return "TikTok Live: paste the RTMP URL and stream key from TikTok LIVE Studio or your TikTok streaming settings. "
                    + "TikTok uses different ingest URLs in some regions; if the default does not connect, paste the URL TikTok gives you.";
        if (target == 1)
            return "YouTube Live: paste the stream URL and stream key from YouTube Studio > Go Live > Stream. "
                    + "Plain rtmp:// uses port 1935; rtmps:// on port 443 is supported too.";
        return "PC / Localhost: streams to rtmp://127.0.0.1:1935/live/ + the stream key (default 'hyperviper'). "
                + "Run the PC helper relay to forward it to YouTube, and connect the PC with \"adb reverse tcp:1935 tcp:1935\".";
    }

    private void startStreamFlow() {
        if (StreamService.isRunning()) return;
        String full = RtmpClient.joinUrl(streamUrl.getText().toString(), streamKey.getText().toString());
        if (!(full.startsWith("rtmp://") || full.startsWith("rtmps://"))) {
            streamNote = "Error: enter an RTMP URL (rtmp:// or rtmps://) and a stream key.";
            refreshStreamStatus();
            return;
        }
        try {
            RtmpClient.splitUrl(full);
        } catch (IllegalArgumentException e) {
            streamNote = "Error: " + e.getMessage();
            refreshStreamStatus();
            return;
        }
        MediaProjectionManager manager = (MediaProjectionManager) getSystemService(MEDIA_PROJECTION_SERVICE);
        if (manager == null) {
            streamNote = "Error: screen capture is not available on this device.";
            refreshStreamStatus();
            return;
        }
        try {
            streamNote = "Waiting for screen capture permission...";
            refreshStreamStatus();
            startActivityForResult(manager.createScreenCaptureIntent(), REQUEST_STREAM);
        } catch (Exception e) {
            streamNote = "Error: " + e.getMessage();
            refreshStreamStatus();
        }
    }

    private void onStreamConsent(int resultCode, Intent data) {
        if (resultCode != RESULT_OK || data == null) {
            streamNote = "Error: screen capture permission denied.";
            refreshStreamStatus();
            return;
        }
        String full = RtmpClient.joinUrl(streamUrl.getText().toString(), streamKey.getText().toString());
        try {
            Intent svc = new Intent(this, StreamService.class).setAction(StreamService.ACTION_START)
                    .putExtra(StreamService.EXTRA_RESULT_CODE, resultCode)
                    .putExtra(StreamService.EXTRA_RESULT_DATA, data)
                    .putExtra(StreamService.EXTRA_URL, full);
            streamNote = "Starting...";
            startForegroundService(svc);
        } catch (Exception e) {
            streamNote = "Error: " + e.getMessage();
        }
        refreshStreamStatus();
    }

    private void stopStream() {
        if (!StreamService.isRunning()) return;
        try {
            streamNote = "Stopping...";
            startService(new Intent(this, StreamService.class).setAction(StreamService.ACTION_STOP));
        } catch (Exception e) {
            streamNote = "Error: " + e.getMessage();
        }
        refreshStreamStatus();
    }

    private void refreshStreamStatus() {
        if (streamStatus == null) return;
        boolean running = StreamService.isRunning();
        String s = running ? StreamService.status() : streamNote;
        if (!running && ("Stopping...".equals(streamNote) || "Starting...".equals(streamNote))) {
            String svc = StreamService.status();
            s = svc == null || svc.isEmpty() ? "Idle" : svc;
        }
        if (s == null || s.isEmpty()) s = "Idle";
        streamStatus.setText(s);
        String low = s.toLowerCase();
        int color = AMBER;
        if (low.equals("idle")) color = DIM;
        else if (low.startsWith("live")) color = GREEN;
        else if (low.contains("error") || low.contains("failed") || low.contains("denied") || low.contains("refused")) color = RED;
        streamStatus.setTextColor(color);
        if (streamStart != null) {
            streamStart.setEnabled(!running);
            streamStart.setAlpha(running ? 0.4f : 1f);
        }
        if (streamStop != null) {
            boolean canStop = running || "Stopping...".equals(streamNote);
            streamStop.setEnabled(canStop);
            streamStop.setAlpha(canStop ? 1f : 0.4f);
        }
    }

    // ---- Sounds tab: MP3 import for the in-game Soundboard ----
    private LinearLayout soundsPage() {
        LinearLayout page = column(this);
        page.addView(text(this, "Sounds", 28, TEXT, true));
        page.addView(text(this, "Import MP3 files here. In Gorilla Tag open the Sound tab, press Soundboard Sound to pick one, then Play Selected Sound. Only you hear it. Keep the launcher open while you play.", 14, DIM, false), size(this, FILL, WRAP, 6));
        LinearLayout importCard = card(this);
        importCard.addView(text(this, "Import", 14, DIM, true));
        importCard.addView(button(this, "Import MP3", this::pickSound), size(this, WRAP, WRAP, 10));
        soundStatus = text(this, "No sounds imported yet.", 14, DIM, false);
        importCard.addView(soundStatus, size(this, FILL, WRAP, 10));
        page.addView(importCard, size(this, FILL, WRAP, 16));
        LinearLayout have = card(this);
        have.addView(text(this, "Imported sounds", 14, DIM, true));
        soundList = column(this);
        have.addView(soundList, size(this, FILL, WRAP, 6));
        page.addView(have, size(this, FILL, WRAP, 14));
        refreshSounds();
        return page;
    }

    private void pickSound() {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("audio/*");
        intent.putExtra(Intent.EXTRA_MIME_TYPES, new String[] {"audio/mpeg", "audio/mp3", "audio/*"});
        try {
            startActivityForResult(intent, REQUEST_SOUND);
        } catch (Exception e) {
            if (soundStatus != null) soundStatus.setText("No file picker is available on this headset.");
        }
    }

    private void importSound(Uri uri) {
        if (soundStatus != null) soundStatus.setText("Importing MP3...");
        work.execute(() -> {
            String error = null;
            SoundLibrary.Entry made = null;
            try {
                made = SoundLibrary.importUri(this, uri);
            } catch (Exception e) {
                error = e.getMessage() == null ? e.toString() : e.getMessage();
            }
            String message = error != null ? "Import failed: " + error
                    : "Imported " + made.name + " (" + (made.bytes / (2L * made.rate)) + " s)";
            screen.post(() -> {
                if (soundStatus != null) soundStatus.setText(message);
                refreshSounds();
            });
        });
    }

    private void refreshSounds() {
        if (soundList == null || soundStatus == null) return;
        work.execute(() -> {
            java.util.List<SoundLibrary.Entry> items = SoundLibrary.list(this);
            screen.post(() -> {
                if (soundList == null || soundStatus == null) return;
                soundList.removeAllViews();
                if (items.isEmpty()) {
                    soundStatus.setText("No sounds imported yet.");
                    return;
                }
                soundStatus.setText(items.size() + " sound" + (items.size() == 1 ? "" : "s")
                        + " ready. In the game: Sound tab > Soundboard Sound > Play Selected Sound.");
                for (SoundLibrary.Entry e : items) {
                    LinearLayout line = row(this);
                    TextView label = text(this, e.name + "\n" + e.rate + " Hz  -  " + (e.bytes / (2L * e.rate)) + " s", 14, TEXT, false);
                    line.addView(label, new LinearLayout.LayoutParams(0, WRAP, 1));
                    TextView delete = button(this, "Delete", () -> work.execute(() -> {
                        SoundLibrary.delete(this, e.id);
                        screen.post(this::refreshSounds);
                    }));
                    line.addView(delete);
                    soundList.addView(line, size(this, FILL, WRAP, 6));
                }
            });
        });
    }

    private LinearLayout settingsPage() {
        LinearLayout page = column(this);
        page.addView(text(this, "Settings", 28, TEXT, true));
        LinearLayout card = card(this);
        toggle(card, "checkOnOpen", false, "Check for updates when opened", "Gets the newest build as soon as the launcher starts.");
        toggle(card, "updateFirst", false, "Update before every launch", "Makes sure you always play with the newest build.");
        toggle(card, "restart", false, "Always restart the game", "Also stops any other menu that's loaded. Otherwise it only restarts when it has to.");
        page.addView(card, size(this, FILL, WRAP, 18));

        LinearLayout more = card(this);
        field(more, "pc", "Update address", "Found automatically");
        field(more, "su", "Root command", "Found automatically");
        page.addView(more, size(this, FILL, WRAP, 14));

        LinearLayout about = card(this);
        about.addView(text(this, "About", 17, TEXT, true));
        about.addView(text(this, "HyperViper Root Menu is based on ii's Stupid Menu by Goldentrophy Software and on HyperViper Menu by Amogususer227; this version is published by aflyed at github.com/aflyed/HyperViper-Menu. Free software under the GPL-3.0 license; "
                + "every update includes its source code. Uses Frida and root to load the menu. Includes Tag Gun, Tag Blast, Auto Tag, Tag Self, Info ESP and speed boosts, plus an optional installer "
                + "for a Gorilla Tag APK you provide; no game files are bundled.\n\nWorks in private and modded lobbies, and when you're not in a lobby. "
                + "Illegal Mode, above Disconnect, lets mods run in public lobbies after a ban warning: that is cheating and Gorilla Tag can ban your account. "
                + "Menu Settings > Language switches the menu between English, Deutsch and Espa\u00f1ol. "
                + "The Stream tab sends the headset screen directly to TikTok/YouTube RTMP streams or to a PC relay on localhost. "
                + "Menu Settings > Streamer Mode tells the launcher when the menu is open, so the stream keeps showing the last clean game frame instead of the menu. "
                + "Menu Settings > Stream Chat shows YouTube/TikTok chat from the PC chat helper in front of you while you hold R3; pull the box open with your hand. "
                + "Streaming is video only (no game sound or microphone). "
                + "Modding can get your account banned.", 14, DIM, false), size(this, FILL, WRAP, 4));
        page.addView(about, size(this, FILL, WRAP, 14));
        return page;
    }

    private void toggle(LinearLayout into, String id, boolean usual, String title, String info) {
        LinearLayout row = row(this);
        LinearLayout words = column(this);
        words.addView(text(this, title, 17, TEXT, true));
        words.addView(text(this, info, 14, DIM, false));
        row.addView(words, new LinearLayout.LayoutParams(0, WRAP, 1));
        Switch s = new Switch(this);
        int[][] states = {{android.R.attr.state_checked}, {}};
        s.setThumbTintList(new ColorStateList(states, new int[] {0xFFC27BFF, 0xFF8E7BA8}));
        s.setTrackTintList(new ColorStateList(states, new int[] {PURPLE, 0xFF4A3766}));
        s.setChecked(settings.getBoolean(id, usual));
        s.setContentDescription(title);
        s.setOnCheckedChangeListener((v, on) -> settings.edit().putBoolean(id, on).apply());
        row.addView(s);
        row.setOnClickListener(v -> s.toggle());
        into.addView(row, size(this, FILL, WRAP, into.getChildCount() == 0 ? 0 : 16));
    }

    private void field(LinearLayout into, String id, String title, String hint) {
        into.addView(text(this, title, 15, TEXT, true), size(this, FILL, WRAP, into.getChildCount() == 0 ? 0 : 16));
        EditText e = input(this, hint, settings.getString(id, ""));
        e.addTextChangedListener(new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int a, int b, int c) {}
            @Override public void onTextChanged(CharSequence s, int a, int b, int c) {}
            @Override public void afterTextChanged(Editable s) {
                settings.edit().putString(id, s.toString()).apply();
            }
        });
        into.addView(e, size(this, FILL, WRAP, 6));
    }

    // ---- Files ----

    private byte[] asset(String name) throws IOException {
        try (InputStream in = getAssets().open(name)) {
            return Updater.readAll(in, 64 << 20);
        }
    }

    private static String read(File f) {
        try {
            byte[] all = Files.readAllBytes(f.toPath());
            int from = Math.max(0, all.length - 60_000);
            return new String(all, from, all.length - from, StandardCharsets.UTF_8);
        } catch (IOException e) {
            return "";
        }
    }
}
