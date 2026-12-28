package com.pocketlinux.app;

import android.app.Activity;
import android.content.Intent;
import android.graphics.Typeface;
import android.net.Uri;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.io.BufferedReader;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/**
 * Setup screen for PocketLinux: shows runtime status and runs streaming extraction of
 * Debian 13 ARM64 rootfs archives (.tar.zst / .tar.gz / .tar) via libplxsetup.so.
 */
final class Setup {
    static final int PICK = 1001;

    private final Activity activity;
    private final Kernel kernel;
    private final Runnable done;
    private final Runnable cancel;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final ScrollView root;
    private final TextView status;
    private final ProgressBar progress;
    private final TextView progressText;
    private final Button installBtn;
    private final Button pickBtn;
    private final Button checkBtn;
    private final Button cancelExtractBtn;

    private volatile boolean busy;
    private volatile boolean aborted;
    private volatile Process extractProc;

    Setup(Activity activity, Kernel kernel, Runnable done, Runnable cancel) {
        this.activity = activity;
        this.kernel = kernel;
        this.done = done;
        this.cancel = cancel;

        LinearLayout box = new LinearLayout(activity);
        box.setOrientation(LinearLayout.VERTICAL);
        int pad = dp(24);
        box.setPadding(pad, pad * 2, pad, pad);
        box.setBackgroundColor(activity.getColor(R.color.back));

        TextView title = new TextView(activity);
        title.setText("PocketLinux");
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 28);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(activity.getColor(R.color.ink));
        box.addView(title);

        TextView sub = new TextView(activity);
        sub.setText("Debian 13 (Trixie) ARM64 · Labwc (Wayland) + Waybar + Xwayland");
        sub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14);
        sub.setTextColor(activity.getColor(R.color.faint));
        sub.setPadding(0, dp(4), 0, dp(20));
        box.addView(sub);

        status = new TextView(activity);
        status.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        status.setTypeface(Typeface.MONOSPACE);
        status.setTextColor(activity.getColor(R.color.log_ink));
        status.setPadding(dp(12), dp(12), dp(12), dp(12));
        status.setBackgroundColor(activity.getColor(R.color.card));
        box.addView(status);

        progress = new ProgressBar(activity, null, android.R.attr.progressBarStyleHorizontal);
        progress.setIndeterminate(true);
        progress.setVisibility(View.GONE);
        LinearLayout.LayoutParams pp = new LinearLayout.LayoutParams(-1, -2);
        pp.topMargin = dp(16);
        box.addView(progress, pp);

        progressText = new TextView(activity);
        progressText.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        progressText.setTextColor(activity.getColor(R.color.ink));
        progressText.setVisibility(View.GONE);
        progressText.setPadding(0, dp(6), 0, 0);
        box.addView(progressText);

        LinearLayout buttons = new LinearLayout(activity);
        buttons.setOrientation(LinearLayout.HORIZONTAL);
        buttons.setGravity(Gravity.START);
        buttons.setPadding(0, dp(20), 0, 0);

        installBtn = new Button(activity);
        installBtn.setText("Установить rootfs");
        installBtn.setOnClickListener(v -> importTar());
        buttons.addView(installBtn);

        pickBtn = new Button(activity);
        pickBtn.setText("Выбрать архив");
        pickBtn.setOnClickListener(v -> {
            Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*");
            activity.startActivityForResult(i, PICK);
        });
        buttons.addView(pickBtn);

        checkBtn = new Button(activity);
        checkBtn.setText("Запустить");
        checkBtn.setOnClickListener(v -> {
            refresh();
            if (kernel.installed()) {
                done.run();
            } else {
                Toast.makeText(activity, "rootfs ещё не установлен", Toast.LENGTH_SHORT).show();
            }
        });
        buttons.addView(checkBtn);

        cancelExtractBtn = new Button(activity);
        cancelExtractBtn.setText("Отмена");
        cancelExtractBtn.setVisibility(View.GONE);
        cancelExtractBtn.setOnClickListener(v -> cancel());
        buttons.addView(cancelExtractBtn);

        Button report = new Button(activity);
        report.setText("Отчёт");
        report.setOnClickListener(v -> Report.show(activity));
        buttons.addView(report);

        if (cancel != null) {
            Button back = new Button(activity);
            back.setText(R.string.cancel);
            back.setOnClickListener(v -> cancel.run());
            buttons.addView(back);
        }
        box.addView(buttons);

        refresh();

        root = new ScrollView(activity);
        root.setBackgroundColor(activity.getColor(R.color.back));
        root.addView(box, new ViewGroup.LayoutParams(-1, -2));
    }

    private void refresh() {
        long pageKb = Kernel.pageSize() / 1024;
        File bin = kernel.binary();
        File host = kernel.hostBinary();
        File setupBin = kernel.setupBinary();
        File tar = kernel.importTar();
        String abi = Build.SUPPORTED_ABIS.length > 0 ? Build.SUPPORTED_ABIS[0] : "?";
        StringBuilder sb = new StringBuilder();
        sb.append("Stage:   2 (Wayland/Labwc MVP + plxsetup)\n");
        sb.append("Android: ").append(Build.VERSION.RELEASE).append(" (API ").append(Build.VERSION.SDK_INT).append(")\n");
        sb.append("ABI:     ").append(abi).append(", page size: ").append(pageKb).append(" KB\n");
        sb.append("Runtime: ").append(bin.exists() ? "[OK] " : "[MISSING] ").append(bin.getName()).append('\n');
        sb.append("Host:    ").append(host.exists() ? "[OK] " : "[MISSING] ").append(host.getName()).append('\n');
        sb.append("Setup:   ").append(setupBin.exists() ? "[OK] " : "[MISSING] ").append(setupBin.getName()).append('\n');
        sb.append("Rootfs:  ").append(kernel.installed() ? "[INSTALLED] " : "[EMPTY] ").append(kernel.root().getAbsolutePath()).append('\n');
        sb.append("Import:  ").append(tar.isFile() ? "[FOUND] " : "[none] ").append(tar.getAbsolutePath()).append('\n');
        sb.append("\nPush rootfs archive via ADB:\n");
        sb.append("adb push debian13-arm64-labwc.tar.zst ").append(tar.getParent()).append("/rootfs.tar.zst");
        status.setText(sb.toString());

        installBtn.setVisibility(tar.isFile() ? View.VISIBLE : View.GONE);
        checkBtn.setVisibility(kernel.installed() ? View.VISIBLE : View.GONE);
    }

    private void setBusy(boolean on, String msg) {
        busy = on;
        progress.setVisibility(on ? View.VISIBLE : View.GONE);
        progressText.setVisibility(on ? View.VISIBLE : View.GONE);
        if (msg != null) progressText.setText(msg);
        installBtn.setEnabled(!on);
        pickBtn.setEnabled(!on);
        checkBtn.setEnabled(!on);
        cancelExtractBtn.setVisibility(on ? View.VISIBLE : View.GONE);
    }

    View view() {
        return root;
    }

    void importTar() {
        if (busy) return;
        File tar = kernel.importTar();
        if (!tar.isFile()) {
            refresh();
            Toast.makeText(activity, "Файл архива не найден: " + tar.getName(), Toast.LENGTH_LONG).show();
            return;
        }
        startExtract(tar.getAbsolutePath(), null, "Распаковка " + tar.getName() + "...");
    }

    void picked(Uri uri) {
        if (busy || uri == null) return;
        startExtract("-", uri, "Распаковка выбранного архива...");
    }

    private void startExtract(String archiveArg, Uri streamUri, String initialMsg) {
        aborted = false;
        setBusy(true, initialMsg);
        new Thread(() -> {
            File dest = kernel.newRoot();
            Kernel.deleteTree(dest);
            dest.mkdirs();

            List<String> cmd = new ArrayList<>();
            cmd.add(kernel.setupBinary().getAbsolutePath());
            cmd.add("--extract");
            cmd.add(archiveArg);
            cmd.add("--dest");
            cmd.add(dest.getAbsolutePath());

            String lastErr = null;
            int code = -1;
            try {
                ProcessBuilder pb = new ProcessBuilder(cmd).directory(activity.getFilesDir());
                Process p = extractProc = pb.start();

                Thread feeder = null;
                if (streamUri != null) {
                    feeder = new Thread(() -> {
                        try (InputStream in = activity.getContentResolver().openInputStream(streamUri);
                             OutputStream out = p.getOutputStream()) {
                            if (in == null) return;
                            byte[] buf = new byte[65536];
                            int n;
                            while (!aborted && (n = in.read(buf)) > 0) {
                                out.write(buf, 0, n);
                            }
                            out.flush();
                        } catch (IOException ignored) {
                        }
                    }, "plxsetup-feed");
                    feeder.start();
                } else {
                    p.getOutputStream().close();
                }

                StringBuilder errBuf = new StringBuilder();
                Thread errReader = new Thread(() -> {
                    try (BufferedReader br = new BufferedReader(new InputStreamReader(p.getErrorStream(), StandardCharsets.UTF_8))) {
                        String line;
                        while ((line = br.readLine()) != null) {
                            errBuf.append(line).append('\n');
                        }
                    } catch (IOException ignored) {
                    }
                }, "plxsetup-err");
                errReader.start();

                try (BufferedReader br = new BufferedReader(new InputStreamReader(p.getInputStream(), StandardCharsets.UTF_8))) {
                    String line;
                    while ((line = br.readLine()) != null) {
                        if (line.startsWith("PROGRESS ")) {
                            String[] parts = line.split(" ");
                            if (parts.length >= 3) {
                                long mb = Long.parseLong(parts[1]) / (1024L * 1024L);
                                String entries = parts[2];
                                String msg = String.format(Locale.ROOT, "Распаковано %s объектов (%d МБ)...", entries, mb);
                                main.post(() -> {
                                    if (busy) progressText.setText(msg);
                                });
                            }
                        }
                    }
                }

                code = p.waitFor();
                errReader.join(1000);
                if (feeder != null) feeder.join(1000);
                if (errBuf.length() > 0) lastErr = errBuf.toString().trim();
            } catch (IOException | InterruptedException | RuntimeException e) {
                lastErr = e.getMessage();
                if (e instanceof InterruptedException) Thread.currentThread().interrupt();
            } finally {
                extractProc = null;
            }

            if (aborted) {
                Kernel.deleteTree(dest);
                main.post(() -> {
                    setBusy(false, null);
                    refresh();
                });
                return;
            }

            if (code == 0) {
                try {
                    kernel.replaceRoot(dest);
                    main.post(() -> {
                        setBusy(false, null);
                        refresh();
                        Toast.makeText(activity, "Debian 13 rootfs установлен!", Toast.LENGTH_SHORT).show();
                        done.run();
                    });
                    return;
                } catch (IOException e) {
                    lastErr = e.getMessage();
                }
            }

            Kernel.deleteTree(dest);
            final String errText = lastErr != null && !lastErr.isEmpty() ? lastErr : ("exit code " + code);
            main.post(() -> {
                setBusy(false, null);
                refresh();
                Toast.makeText(activity, "Ошибка установки: " + errText, Toast.LENGTH_LONG).show();
            });
        }, "plxsetup-run").start();
    }

    void onLook() {
        root.setBackgroundColor(activity.getColor(R.color.back));
    }

    boolean goBack() {
        if (busy) {
            cancel();
            return true;
        }
        if (cancel != null) {
            cancel.run();
            return true;
        }
        return false;
    }

    boolean working() {
        return busy;
    }

    void cancel() {
        aborted = true;
        Process p = extractProc;
        if (p != null) {
            p.destroy();
        }
    }

    static void abandon() {
    }

    private int dp(int v) {
        return Math.round(v * activity.getResources().getDisplayMetrics().density);
    }
}
