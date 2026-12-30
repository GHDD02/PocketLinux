package com.pocketlinux.app;

import android.content.Context;
import android.content.pm.ApplicationInfo;
import android.net.ConnectivityManager;
import android.net.LinkProperties;
import android.net.Network;
import android.os.SystemClock;
import android.system.Os;
import android.system.OsConstants;
import android.util.Log;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.net.InetAddress;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/** Owns the Android child process serving the Debian desktop over an abstract socket. */
final class Kernel {
    static final String TAG = "PocketLinux";

    private final Context ctx;
    final Rootfs rootfs;
    private boolean installing;
    private Process proc;
    private String socket;
    private volatile boolean phoneStorage;
    private volatile Integer exit;
    private String why = "?";      // the last session's last words
    static final int LOGS = 3;     // of sessions that are kept
    private volatile long began, seen;  // when it was started, and when its desktop was seen

    Kernel(Context ctx) {
        this.ctx = ctx.getApplicationContext();
        ApplicationInfo info = this.ctx.getApplicationInfo();
        rootfs = new Rootfs(this.ctx.getFilesDir(), (info.flags & ApplicationInfo.FLAG_DEBUGGABLE) != 0
                && info.nativeLibraryDir.endsWith("/x86_64"));
    }

    File binary() {
        return new File(ctx.getApplicationInfo().nativeLibraryDir, "libpocketlinux.so");
    }

    File hostBinary() {
        return new File(ctx.getApplicationInfo().nativeLibraryDir, "libpocketlinux_host.so");
    }

    File setupBinary() {
        return new File(ctx.getApplicationInfo().nativeLibraryDir, "libplxsetup.so");
    }

    File soundBinary() {
        return new File(ctx.getApplicationInfo().nativeLibraryDir, "libpntsound.so");
    }

    File virglBinary() {
        return new File(ctx.getApplicationInfo().nativeLibraryDir, "libplxvirgl.so");
    }

    File vulkanBinary() {
        return new File(ctx.getApplicationInfo().nativeLibraryDir, "libpntvk.so");
    }

    File root() {
        return rootfs.live;
    }

    /** A Debian rootfs archive pushed here with adb (.tar.zst / .tar.gz / .tar). */
    File importTar() {
        File dir = ctx.getExternalFilesDir(null);
        for (String name : new String[]{"rootfs.tar.zst", "rootfs.tar.gz", "rootfs.tar"}) {
            File f = new File(dir, name);
            if (f.isFile()) return f;
        }
        return new File(dir, "rootfs.tar.zst");
    }

    // A replacement may outlive its Activity. Keep ownership with the session.
    synchronized boolean beginInstall() {
        if (installing || running()) return false;
        installing = true;
        return true;
    }

    synchronized boolean installing() {
        return installing;
    }

    synchronized void endInstall() {
        installing = false;
    }

    void tidy() {
        new Thread(() -> {
            try {
                rootfs.cleanRetired();
            } catch (IOException e) {
                Log.w(TAG, "Cleanup will be retried", e);
            }
        }, "pocketlinux-tidy").start();
    }

    File log() {
        return log(0);
    }

    /** The log of the session that runs or ran last (0), or of one before it. */
    File log(int ago) {
        return new File(ctx.getFilesDir(), ago == 0 ? "pocketlinux.log" : "pocketlinux." + ago + ".log");
    }

    /** Begins a new log, keeping previous session logs for problem reports. */
    private void nextLog() {
        for (int i = LOGS - 1; i > 0; i--) if (log(i - 1).isFile() && !log(i - 1).renameTo(log(i))) log(i).delete();
        log().delete();
        note("PocketLinux " + Updates.version(ctx) + ", pages " + pageSize() + (Gpu.unfit() ? ", without the GPU" : ""));
    }

    /** A line of the app's own in the log. */
    private void note(String what) {
        try {
            Files.write(log().toPath(), String.format(java.util.Locale.ROOT, "[app] %s, %.3f in this log: %s\n",
                    java.time.Instant.now(), SystemClock.uptimeMillis() % 10_000_000 / 1000.0, what).getBytes(java.nio.charset.StandardCharsets.UTF_8), java.nio.file.StandardOpenOption.CREATE, java.nio.file.StandardOpenOption.APPEND);
        } catch (IOException e) {
            Log.i(TAG, "log: " + e);
        }
    }

    boolean installed() {
        return rootfs.installed();
    }

    synchronized boolean running() {
        return proc != null && proc.isAlive();
    }

    /** The abstract socket the running session is served on. */
    synchronized String socket() {
        return socket;
    }

    static long pageSize() {
        return Os.sysconf(OsConstants._SC_PAGESIZE);
    }

    /** PocketLinux supports both 4 KB and 16 KB host page sizes dynamically via AT_PAGESZ. */
    static String unfit(Context ctx) {
        return null;
    }

    static String dnsServers(LinkProperties properties) {
        if (properties == null) return "";
        StringBuilder servers = new StringBuilder();
        for (InetAddress address : properties.getDnsServers()) {
            String host = address.getHostAddress();
            if (host == null || host.isEmpty()) continue;
            if (servers.length() > 0) servers.append(',');
            servers.append(host);
        }
        return servers.toString();
    }

    private String dnsServers() {
        try {
            ConnectivityManager cm = ctx.getSystemService(ConnectivityManager.class);
            Network net = cm != null ? cm.getActiveNetwork() : null;
            if (net != null) return dnsServers(cm.getLinkProperties(net));
        } catch (RuntimeException ignored) {
        }
        return "";
    }

    /**
     * Starts a session with a display of the given size and DPI, ending one that runs.
     */
    synchronized void start(int width, int height, int dpi, boolean terminal, boolean nativePixels, Runnable ended) throws IOException {
        if (installing || !installed()) throw new IOException("Debian installation incomplete");
        stop();
        Gpu.decide(ctx);
        nextLog();
        socket = "pocketlinux." + android.os.Process.myPid() + "." + System.nanoTime();
        List<String> cmd = new ArrayList<>();
        cmd.add(hostBinary().getAbsolutePath());
        cmd.add("--socket");
        cmd.add(socket);
        cmd.add("--root");
        cmd.add(root().getAbsolutePath());
        cmd.add("--runtime");
        cmd.add(binary().getAbsolutePath());
        cmd.add("--sound");
        cmd.add(soundBinary().getAbsolutePath());
        cmd.add("--vulkan");
        cmd.add(vulkanBinary().getAbsolutePath());
        cmd.add("--gpu");
        // The Plasma archive has no usable Pocket ICD. Do not start a GPU
        // daemon at login or shadow Debian's Vulkan ICD selection globally.
        cmd.add(terminal || Releases.PLASMA_ID.equals(ctx.getPackageName()) || Gpu.unfit() ? "0" : "1");
        if (terminal) {
            cmd.add("--terminal");
        } else {
            try {
                if (Releases.PLASMA_ID.equals(ctx.getPackageName())) {
                    if (virglBinary().canExecute()) {
                        cmd.add("--virgl");
                        cmd.add(virglBinary().getAbsolutePath());
                    }
                    cmd.add("--plasma-scale");
                    cmd.add(String.valueOf(nativePixels ? DesktopGeometry.plasmaScale(width, height, dpi) : 120));
                    DesktopProfile.installPlasma(root().toPath(), ctx.getAssets()::open, virglBinary().canExecute());
                } else if (Releases.XFCE_ID.equals(ctx.getPackageName())) {
                    DesktopProfile.installXfce(root().toPath(), ctx.getAssets()::open);
                } else {
                    long version = new File(ctx.getApplicationInfo().sourceDir).lastModified();
                    DesktopProfile.install(root().toPath(), ctx.getAssets()::open, version);
                }
                cmd.add("--desktop-language");
                cmd.add(ctx.getResources().getConfiguration().getLocales().get(0).getLanguage());
            } catch (IOException e) {
                if (Releases.profile(ctx.getPackageName()) != null) throw e;
                note("desktop profile unavailable, using Debian defaults: " + e);
            }
        }
        phoneStorage = Older.mayUseFiles(ctx);
        if (phoneStorage) {
            cmd.add("--phone");
            cmd.add(LinuxFiles.storage().getAbsolutePath());
        }
        cmd.add("--size");
        cmd.add(width + "x" + height);
        cmd.add("--dpi");
        cmd.add(String.valueOf(dpi));
        cmd.add("--dns");
        cmd.add(dnsServers());
        cmd.add("--log");
        cmd.add(log().getAbsolutePath());
        ProcessBuilder pb = new ProcessBuilder(cmd)
                .directory(ctx.getFilesDir())
                .redirectErrorStream(true)
                .redirectOutput(ProcessBuilder.Redirect.appendTo(log()));
        pb.environment().put("TMPDIR", ctx.getCacheDir().getAbsolutePath());
        pb.environment().put("POCKETLINUX_SCREEN_SIZE", width + "x" + height);
        pb.environment().put("POCKETLINUX_DPI", String.valueOf(dpi));
        pb.environment().put("POCKETLINUX_SOCKET", socket);
        if (Gpu.unfit()) pb.environment().put("POCKETLINUX_GPU", "0");
        if ((ctx.getApplicationInfo().flags & ApplicationInfo.FLAG_DEBUGGABLE) != 0) {
            File more = new File(ctx.getFilesDir(), "environment");
            if (more.exists())
                for (String line : new String(Files.readAllBytes(more.toPath()), StandardCharsets.UTF_8).split("\n"))
                    if (line.indexOf('=') > 0) pb.environment().put(line.substring(0, line.indexOf('=')), line.substring(line.indexOf('=') + 1).trim());
        }
        exit = null;
        seen = 0;
        began = SystemClock.elapsedRealtime();
        Process p = proc = pb.start();
        new Thread(() -> {
            try {
                int code = p.waitFor();
                synchronized (this) {
                    if (proc != p) return;  // we ended it
                    why = lastLine();
                    exit = code;
                    note("ended with " + code);
                    notifyAll();
                }
                Log.i(TAG, "the session ended with " + code);
                ended.run();
            } catch (InterruptedException ignored) {
                Thread.currentThread().interrupt();
            }
        }, "pocketlinux-watch").start();
        Log.i(TAG, "started " + cmd);
    }

    /** The desktop can be seen. */
    void hasDesktop() {
        if (seen != 0) return;
        seen = SystemClock.elapsedRealtime();
        note("the desktop is seen");
    }

    boolean desktopSeen() {
        return seen != 0;
    }

    /** The session's connection broke: gives its process a moment to end, so that it is known how. */
    synchronized void awaitExit() {
        try {
            if (proc != null && exit == null) wait(1000);
        } catch (InterruptedException ignored) {
            Thread.currentThread().interrupt();
        }
    }

    /** Why the last session ended when nobody wanted it to, in words that help. */
    String why() {
        Integer code = exit;
        if (root().getUsableSpace() < 100_000_000) return ctx.getString(R.string.lost_space);
        if (code == null) return ctx.getString(R.string.lost_about);
        if (code == 128 + OsConstants.SIGKILL) return ctx.getString(R.string.lost_killed);
        if (code == 128 + OsConstants.SIGSYS) return ctx.getString(R.string.lost_forbidden);
        if (code == 127) return ctx.getString(R.string.lost_fatal, why);
        if (code > 128) return ctx.getString(R.string.lost_crashed, code - 128);
        return ctx.getString(R.string.lost_about);
    }

    /** The kernel's last words, when it could not go on. */
    private String lastLine() {
        try {
            String last = Report.plain(LogTail.lastLine(log()));
            return last.substring(0, Math.min(last.length(), 200));
        } catch (IOException e) {
            return "?";
        }
    }

    /** How the last session went, for a report. */
    String story() {
        if (began == 0) return "none yet";
        return (seen == 0 ? "no desktop seen" : "desktop after " + (seen - began) / 100 / 10.0 + " s")
                + (exit != null ? ", ended with " + exit : running() ? ", runs" : ", was ended")
                + (Gpu.unfit() ? ", without the GPU" : "");
    }

    /** Whether the running session has the phone's storage at /mnt/phone. */
    boolean hasPhoneStorage() {
        return phoneStorage;
    }

    /** Waits for a session that is ending by itself, then tidies up. */
    synchronized void finish(SessionRun run) {
        // Check under the process lock, before waiting for or stopping a host.
        if (!run.active()) return;
        try {
            if (proc != null) proc.waitFor(5, java.util.concurrent.TimeUnit.SECONDS);
        } catch (InterruptedException ignored) {
            Thread.currentThread().interrupt();
        }
        stop();
    }

    synchronized void stop() {
        if (proc == null) return;
        proc.destroy();
        try {
            if (!proc.waitFor(2, java.util.concurrent.TimeUnit.SECONDS)) proc.destroyForcibly();
        } catch (InterruptedException ignored) {
            Thread.currentThread().interrupt();
        }
        proc = null;
        killStrays();
    }

    /** Ends kernel processes left behind by an app process that died. */
    synchronized void killStrays() {
        if (installing) return;
        List<String> ours = Arrays.asList(
                hostBinary().getAbsolutePath(),
                binary().getAbsolutePath(),
                setupBinary().getAbsolutePath(),
                soundBinary().getAbsolutePath(),
                virglBinary().getAbsolutePath(),
                vulkanBinary().getAbsolutePath());
        File[] procs = new File("/proc").listFiles();
        if (procs == null) return;
        int self = android.os.Process.myPid();
        for (File p : procs) {
            int pid;
            try {
                pid = Integer.parseInt(p.getName());
            } catch (NumberFormatException e) {
                continue;
            }
            if (pid == self) continue;
            try {
                String exe = new File(p, "exe").getCanonicalPath();
                if (ours.contains(exe)) android.os.Process.killProcess(pid);
            } catch (IOException | SecurityException ignored) {
            }
        }
    }
}
