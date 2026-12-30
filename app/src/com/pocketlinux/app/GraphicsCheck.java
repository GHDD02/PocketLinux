package com.pocketlinux.app;

import android.content.Context;
import java.io.BufferedReader;
import java.io.IOException;
import java.io.InputStreamReader;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;

/** On-demand probe only. No driver setup or media decoding on the UI thread. */
final class GraphicsCheck {
    private static final AtomicBoolean busy = new AtomicBoolean();
    private GraphicsCheck() {}

    static void run(MainActivity activity, Kernel kernel, android.widget.Button button, android.widget.TextView results) {
        if (!busy.compareAndSet(false, true)) return;
        Context ctx = activity.getApplicationContext();
        button.setEnabled(false);
        results.setText(R.string.graphics_working);
        String gpu = Gpu.text();
        new Thread(() -> {
            StringBuilder report = new StringBuilder();
            try {
                for (String line : gpu.split("\n")) {
                    if (line.startsWith("gpu ") || line.startsWith("vulkan "))
                        report.append(line).append('\n');
                }
                report.append("Debian · VirGL · ").append(guest(ctx, kernel)).append("\n\n");
                String[] formats = {"H.264", "HEVC", "VP9", "AV1"};
                String[] files = {"avc.mp4", "hevc.mp4", "vp9.webm", "av1.mp4"};
                for (int i = 0; i < files.length; i++) {
                    report.append(formats[i]).append(" · ");
                    try {
                        String result = VideoProbe.run(ctx, files[i], true);
                        report.append(result.startsWith("HW ") ? ctx.getString(R.string.graphics_hw) + result.substring(2)
                                : result.startsWith("SW ") ? ctx.getString(R.string.graphics_sw) + result.substring(2)
                                : ctx.getString(R.string.graphics_failed));
                    } catch (IOException | RuntimeException e) {
                        report.append(ctx.getString(R.string.graphics_failed));
                    }
                    report.append('\n');
                }
            } finally {
                busy.set(false);
                activity.runOnUiThread(() -> {
                    if (activity.isDestroyed() || activity.isFinishing()) return;
                    button.setEnabled(true);
                    results.setText(report.toString().trim());
                });
            }
        }, "plasma-graphics-check").start();
    }

    private static String guest(Context ctx, Kernel kernel) {
        Process child = null;
        try {
            child = new ProcessBuilder(kernel.binary().getAbsolutePath(), "--root", kernel.root().getAbsolutePath(),
                    "--", "/usr/bin/python3", "-IS", "/usr/local/bin/pocket-gpu", "--check")
                    .redirectErrorStream(true).start();
            if (child.waitFor(19, TimeUnit.SECONDS)) {
                boolean passed = false;
                String renderer = null;
                try (BufferedReader in = new BufferedReader(new InputStreamReader(child.getInputStream()))) {
                    for (String line; (line = in.readLine()) != null;) {
                        if (line.startsWith("DEBIAN_GL ")) renderer = line.substring(10);
                        if (line.startsWith("DEBIAN_DRAW_PASS ")) passed = true;
                    }
                }
                if (passed && renderer != null)
                    return (child.exitValue() == 0 ? ctx.getString(R.string.graphics_ok) :
                            ctx.getString(R.string.graphics_sw)) + "\n" + renderer;
            }
        } catch (IOException | RuntimeException ignored) {
            // Failure only disables this test, never replace the running session.
        } catch (InterruptedException interrupted) {
            Thread.currentThread().interrupt();
        } finally {
            if (child != null && child.isAlive()) child.destroyForcibly();
        }
        return ctx.getString(R.string.graphics_failed);
    }
}
