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

import org.json.JSONException;
import org.json.JSONObject;

import java.io.BufferedReader;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/**
 * Setup screen for PocketLinux: shows runtime status, downloads Debian 13 ARM64 rootfs from
 * GitHub Releases with SHA-256 verification, and runs streaming extraction via libplxsetup.so.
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
    private final Button downloadBtn;
    private final Button installBtn;
    private final Button pickBtn;
    private final Button checkBtn;
    private final Button cancelExtractBtn;
    private Button back;

    private final String profile;
    private final int requiredGB;
    private final boolean automatic;
    private volatile boolean busy;
    private volatile boolean aborted;
    private volatile Process extractProc;
    private volatile ImageDownload image;

    Setup(Activity activity, Kernel kernel, Runnable done, Runnable cancel) {
        this.activity = activity;
        profile = Releases.profile(activity.getPackageName());
        automatic = profile != null;
        boolean plasma = "plasma".equals(profile);
        requiredGB = plasma ? 6 : 5;
        this.kernel = kernel;
        this.done = done;
        this.cancel = cancel;

        LinearLayout box = new LinearLayout(activity);
        box.setOrientation(LinearLayout.VERTICAL);
        int pad = dp(24);
        box.setPadding(pad, automatic ? dp(16) : pad * 2, pad, pad);
        box.setBackgroundColor(activity.getColor(R.color.back));

        TextView title = new TextView(activity);
        title.setText(plasma ? "PocketLinux Plasma" : automatic ? "PocketLinux Xfce" : "PocketLinux");
        if (automatic) {
            android.graphics.drawable.Drawable icon = activity.getDrawable(plasma ? R.drawable.ic_plasma : R.drawable.ic_xfce);
            icon.setBounds(0, 0, dp(40), dp(40));
            title.setCompoundDrawablesRelative(icon, null, null, null);
            title.setCompoundDrawablePadding(dp(12));
            title.setGravity(Gravity.CENTER_VERTICAL);
        }
        title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 28);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(activity.getColor(R.color.ink));
        box.addView(title);

        TextView sub = new TextView(activity);
        String arch = activity.getApplicationInfo().nativeLibraryDir.endsWith("/x86_64") ? "x86_64" : "ARM64";
        sub.setText(automatic ? "Debian 13 (Trixie) " + arch
                + (plasma ? " · KDE Plasma 6.3 · Wayland" : " · Xfce 4.20 · Wayland")
                : "Debian 13 (Trixie) ARM64 · Labwc · Wayland · ALSA");
        sub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14);
        sub.setTextColor(activity.getColor(R.color.faint));
        sub.setPadding(0, dp(4), 0, dp(20));
        box.addView(sub);

        status = new TextView(activity);
        status.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        if (!automatic) status.setTypeface(Typeface.MONOSPACE);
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

        downloadBtn = new Button(activity);
        downloadBtn.setText(automatic ? "Установить Debian 13" : "Скачать Debian 13");
        if (automatic) {
            downloadBtn.setAllCaps(false);
            downloadBtn.setTextColor(activity.getColor(R.color.on_accent));
            downloadBtn.setBackgroundTintList(android.content.res.ColorStateList.valueOf(activity.getColor(R.color.accent)));
        }
        downloadBtn.setOnClickListener(v -> downloadAndInstall());
        buttons.addView(downloadBtn);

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
        if (automatic) {
            pickBtn.setText("Из файла");
            pickBtn.setAllCaps(false);
            pickBtn.setBackgroundColor(android.graphics.Color.TRANSPARENT);
            pickBtn.setTextColor(activity.getColor(R.color.accent));
        }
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
        if (automatic) {
            report.setAllCaps(false);
            report.setBackgroundColor(android.graphics.Color.TRANSPARENT);
            report.setTextColor(activity.getColor(R.color.faint));
        }
        report.setOnClickListener(v -> Report.show(activity));
        buttons.addView(report);

        if (cancel != null) {
            back = new Button(activity);
            back.setText(R.string.cancel);
            back.setOnClickListener(v -> cancel.run());
            buttons.addView(back);
        }
        box.addView(buttons);

        refresh();
        if (!automatic) Gpu.ask(activity, this::refresh);

        root = new ScrollView(activity);
        root.setBackgroundColor(activity.getColor(R.color.back));
        root.addView(box, new ViewGroup.LayoutParams(-1, -2));
    }

    private void refresh() {
        if (automatic) {
            double free = activity.getFilesDir().getUsableSpace() / 1e9;
            try {
                ImageDownload source = descriptor();
                long saved = partial().length();
                if (saved > source.size) saved = 0;
                String size = saved == 0 ? "Загрузка — " + source.size / 1_000_000 + " МБ."
                        : "Скачано " + saved / 1_000_000 + " из " + source.size / 1_000_000 + " МБ.";
                status.setText("Приложение скачает Debian 13, проверит образ, распакует его и откроет рабочий стол.\n"
                        + size + " Для установки нужно " + requiredGB + " ГБ. Свободно "
                        + String.format(Locale.ROOT, "%.1f ГБ.", free));
                downloadBtn.setText(saved > 0 ? "Продолжить установку" : "Установить Debian 13");
            } catch (IOException | RuntimeException e) {
                status.setText("Не удалось прочитать данные образа Debian. Проверьте APK.");
                downloadBtn.setEnabled(false);
            }
            installBtn.setVisibility(kernel.importTar().isFile() ? View.VISIBLE : View.GONE);
            checkBtn.setVisibility(kernel.installed() ? View.VISIBLE : View.GONE);
            return;
        }
        long pageKb = Kernel.pageSize() / 1024;
        File bin = kernel.binary();
        File host = kernel.hostBinary();
        File setupBin = kernel.setupBinary();
        File soundBin = kernel.soundBinary();
        File vulkanBin = kernel.vulkanBinary();
        File tar = kernel.importTar();
        String abi = Build.SUPPORTED_ABIS.length > 0 ? Build.SUPPORTED_ABIS[0] : "?";
        String gpuInfo = Gpu.fits() ? Gpu.name() + " (Vulkan probe)"
                : (Gpu.unfit() ? "CPU fallback (pixman/llvmpipe)" : "probing...");
        StringBuilder sb = new StringBuilder();
        sb.append("Stage:   4 (Wayland/Labwc · Wayland · ALSA)\n");
        sb.append("Android: ").append(Build.VERSION.RELEASE).append(" (API ").append(Build.VERSION.SDK_INT).append(")\n");
        sb.append("ABI:     ").append(abi).append(", page size: ").append(pageKb).append(" KB\n");
        sb.append("Runtime: ").append(bin.exists() ? "[OK] " : "[MISSING] ").append(bin.getName()).append('\n');
        sb.append("Host:    ").append(host.exists() ? "[OK] " : "[MISSING] ").append(host.getName()).append('\n');
        sb.append("Setup:   ").append(setupBin.exists() ? "[OK] " : "[MISSING] ").append(setupBin.getName()).append('\n');
        sb.append("Audio:   ").append(soundBin.exists() ? "[OK] " : "[MISSING] ").append(soundBin.getName()).append('\n');
        sb.append("Vulkan:  ").append(vulkanBin.exists() ? "[OK] " : "[MISSING] ").append(vulkanBin.getName()).append('\n');
        sb.append("GPU:     ").append(gpuInfo).append('\n');
        sb.append("Rootfs:  ").append(kernel.installed() ? "[INSTALLED] " : "[EMPTY] ").append(kernel.root().getAbsolutePath()).append('\n');
        sb.append("Import:  ").append(tar.isFile() ? "[FOUND] " : "[none] ").append(tar.getAbsolutePath()).append('\n');
        sb.append("\nOr push rootfs archive via ADB:\n");
        sb.append("adb push debian13-arm64-labwc.tar.zst ").append(tar.getParent()).append("/rootfs.tar.zst");
        status.setText(sb.toString());

        installBtn.setVisibility(tar.isFile() ? View.VISIBLE : View.GONE);
        checkBtn.setVisibility(kernel.installed() ? View.VISIBLE : View.GONE);
    }

    private void setBusy(boolean on, boolean indeterminate, String msg) {
        if (busy && !on) {
            kernel.endInstall();
            if (automatic) SessionService.stop(activity);
        }
        if (automatic && on && !busy) SessionService.startSetup(activity);
        if (automatic) {
            root.setKeepScreenOn(on);
            downloadBtn.setVisibility(on ? View.GONE : View.VISIBLE);
            pickBtn.setVisibility(on ? View.GONE : View.VISIBLE);
            if (on) progress.setProgress(0);
        }
        busy = on;
        if (back != null) back.setEnabled(!on);
        progress.setVisibility(on ? View.VISIBLE : View.GONE);
        progress.setIndeterminate(indeterminate);
        progressText.setVisibility(on ? View.VISIBLE : View.GONE);
        if (msg != null) progressText.setText(msg);
        downloadBtn.setEnabled(!on);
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
        startExtract(tar.getAbsolutePath(), null, null, "Распаковка " + tar.getName() + "...");
    }

    void picked(Uri uri) {
        if (busy || uri == null) return;
        startExtract("-", uri, null, "Распаковка выбранного архива...");
    }

    private boolean beginInstall() {
        if (busy) return false;
        if (kernel.beginInstall()) return true;
        Toast.makeText(activity, R.string.install_busy, Toast.LENGTH_LONG).show();
        return false;
    }

    private File partial() {
        return new File(activity.getFilesDir(), profile + ".tar.zst.part");
    }

    private ImageDownload descriptor() throws IOException {
        try (BufferedReader r = new BufferedReader(new InputStreamReader(
                activity.getAssets().open(profile + ".sha256"), StandardCharsets.US_ASCII))) {
            String digest = r.readLine();
            long size = Long.parseLong(r.readLine());
            return new ImageDownload(r.readLine(), size, digest);
        }
    }

    private void installDesktop() {
        aborted = false;
        setBusy(true, false, "Подготовка установки…");
        new Thread(() -> {
            File archive = partial();
            try {
                ImageDownload source = descriptor();
                image = source;
                kernel.rootfs.recover();
                kernel.rootfs.clearStaging();
                if (activity.getFilesDir().getUsableSpace() + Math.min(source.size, archive.length()) < requiredGB * 1_000_000_000L)
                    throw new IOException("Недостаточно места. Для установки нужно " + requiredGB + " ГБ.");
                if (aborted) throw new IOException("cancelled");
                source.fetch(archive, (got, total, stage) -> {
                    int percent = (int) (got * 100 / total);
                    main.post(() -> {
                        if (!busy || aborted) return;
                        progress.setProgress(percent);
                        progressText.setText(stage + " · " + (got / 1000000) + " / " + (total / 1000000) + " МБ · " + percent + "%");
                        SessionService.progress(activity, percent, R.string.xfce_download);
                    });
                });
                if (aborted) throw new IOException("cancelled");
                main.post(() -> {
                    progress.setIndeterminate(true);
                    progressText.setText("Образ проверен. Распаковка Debian 13…");
                    SessionService.progress(activity, -1, R.string.xfce_unpack);
                });
                runExtractSync(archive.getAbsolutePath(), null, source.sha);
            } catch (IOException | RuntimeException e) {
                fail(e.getMessage());
            } finally {
                image = null;
            }
        }, profile + "-install").start();
    }

    private void downloadAndInstall() {
        if (!beginInstall()) return;
        aborted = false;
        if (automatic) {
            installDesktop();
            return;
        }
        setBusy(true, true, "Загрузка manifest.json...");
        new Thread(() -> {
            File extDir = activity.getExternalFilesDir(null);
            if (extDir == null) {
                fail("Внешнее хранилище приложения недоступно");
                return;
            }
            extDir.mkdirs();
            File manifestFile = new File(activity.getCacheDir(), "manifest.json");
            File targetTar = new File(extDir, "rootfs.tar.zst");
            try {
                Download.get(activity, Releases.DOWNLOAD + "manifest.json", null, manifestFile, (d, a) -> !aborted);
                String json = new String(Files.readAllBytes(manifestFile.toPath()), StandardCharsets.UTF_8);
                JSONObject obj = new JSONObject(json);
                String fileName = obj.getString("file");
                String sha256 = obj.getString("sha256");
                long bytes = obj.getLong("size");
                Releases.validateImage(obj.getString("suite"), obj.getString("arch"), fileName, bytes, sha256);

                main.post(() -> {
                    if (busy) {
                        progress.setIndeterminate(false);
                        progress.setMax(100);
                        progress.setProgress(0);
                        progressText.setText("Скачивание Debian 13...");
                    }
                });

                Download.get(activity, Releases.DOWNLOAD + fileName, sha256, bytes, targetTar, (got, all) -> {
                    long mbGot = got / (1024L * 1024L);
                    long mbAll = all / (1024L * 1024L);
                    int pct = all > 0 ? (int) Math.min(100L, got * 100L / all) : 0;
                    String msg = all > 0
                            ? String.format(Locale.ROOT, "Скачивание Debian 13: %d / %d МБ (%d%%)", mbGot, mbAll, pct)
                            : String.format(Locale.ROOT, "Скачивание Debian 13: %d МБ", mbGot);
                    main.post(() -> {
                        if (busy) {
                            if (all > 0) progress.setProgress(pct);
                            progressText.setText(msg);
                        }
                    });
                    return !aborted;
                });

                if (aborted) {
                    main.post(() -> {
                        setBusy(false, true, null);
                        refresh();
                    });
                    return;
                }
                main.post(() -> {
                    progress.setIndeterminate(true);
                    progressText.setText("Распаковка Debian 13 (SHA-256 проверен)...");
                });
                runExtractSync(targetTar.getAbsolutePath(), null, sha256);
            } catch (IOException | JSONException | RuntimeException e) {
                if (aborted) {
                    main.post(() -> {
                        setBusy(false, true, null);
                        refresh();
                    });
                } else {
                    fail(e.getMessage());
                }
            } finally {
                manifestFile.delete();
            }
        }, "plx-download").start();
    }

    private void fail(String err) {
        final String text = err != null && !err.isEmpty() ? err : "ошибка";
        main.post(() -> {
            setBusy(false, true, null);
            refresh();
            if (aborted) return;
            if (automatic) status.setText("Установка остановлена. " + text);
            else Toast.makeText(activity, "Ошибка: " + text, Toast.LENGTH_LONG).show();
        });
    }

    private void startExtract(String archiveArg, Uri streamUri, String sha256, String initialMsg) {
        if (!beginInstall()) return;
        aborted = false;
        setBusy(true, true, initialMsg);
        new Thread(() -> runExtractSync(archiveArg, streamUri, sha256), "plxsetup-run").start();
    }

    private void runExtractSync(String archiveArg, Uri streamUri, String sha256) {
        if (automatic) {
            // Verify the same digest during extraction for downloads and offline imports.
            try {
                sha256 = descriptor().sha;
            } catch (IOException | RuntimeException e) {
                fail(e.getMessage());
                return;
            }
        }
        File dest = kernel.rootfs.staging;
        try {
            kernel.rootfs.recover();
            kernel.rootfs.clearStaging();
            Files.createDirectory(dest.toPath());
        } catch (IOException e) {
            fail(e.getMessage());
            return;
        }

        List<String> cmd = new ArrayList<>();
        cmd.add(kernel.setupBinary().getAbsolutePath());
        cmd.add("--extract");
        cmd.add(archiveArg);
        cmd.add("--dest");
        cmd.add(dest.getAbsolutePath());
        if (sha256 != null && !sha256.isEmpty()) {
            cmd.add("--sha256");
            cmd.add(sha256);
        }

        String lastErr = null;
        int code = -1;
        try {
            ProcessBuilder pb = new ProcessBuilder(cmd).directory(activity.getFilesDir());
            Process p = extractProc = pb.start();
            if (aborted) p.destroy();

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
            code = -1;
            lastErr = e.getMessage();
            if (e instanceof InterruptedException) Thread.currentThread().interrupt();
        } finally {
            Process p = extractProc;
            extractProc = null;
            if (p != null && p.isAlive()) {
                p.destroyForcibly();
                boolean interrupted = false;
                while (p.isAlive()) {
                    try {
                        p.waitFor();
                    } catch (InterruptedException e) {
                        interrupted = true;
                    }
                }
                if (interrupted) Thread.currentThread().interrupt();
            }
        }

        if (aborted) {
            clearStaging();
            main.post(() -> {
                setBusy(false, true, null);
                refresh();
            });
            return;
        }

        if (code == 0) {
            try {
                kernel.rootfs.replace();
                if (automatic && !partial().delete() && partial().exists())
                    android.util.Log.w(Kernel.TAG, "Image cleanup deferred");
                kernel.tidy();
                main.post(() -> {
                    setBusy(false, true, null);
                    refresh();
                    if (activity.isDestroyed() || activity.isFinishing()) return;
                    if (!automatic) Toast.makeText(activity, "Debian 13 rootfs установлен!", Toast.LENGTH_SHORT).show();
                    done.run();
                });
                return;
            } catch (IOException e) {
                lastErr = e.getMessage();
            }
        }

        clearStaging();
        final String errText = lastErr != null && !lastErr.isEmpty() ? lastErr : ("exit code " + code);
        main.post(() -> {
            setBusy(false, true, null);
            refresh();
            if (activity.isDestroyed() || activity.isFinishing()) return;
            if (kernel.rootfs.pending()) {
                activity.recreate(); // Resume recovery before allowing another install or desktop launch.
            } else {
                if (automatic) status.setText("Ошибка распаковки. " + errText);
                else Toast.makeText(activity, "Ошибка установки: " + errText, Toast.LENGTH_LONG).show();
            }
        });
    }

    private void clearStaging() {
        try {
            kernel.rootfs.clearStaging();
        } catch (IOException e) {
            android.util.Log.w(Kernel.TAG, "Staging cleanup will be retried", e);
        }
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
        ImageDownload source = image;
        if (source != null) new Thread(source::cancel, "automatic-cancel").start();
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
