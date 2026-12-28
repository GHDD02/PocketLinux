package com.pocketlinux.app;

import android.app.Activity;
import android.content.Intent;
import android.graphics.Typeface;
import android.net.Uri;
import android.os.Build;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;

/**
 * Stage 0/1 setup screen for PocketLinux: shows runtime status (architecture, page size,
 * Debian 13 ARM64 rootfs state, and adb push path for rootfs.tar.zst).
 */
final class Setup {
    static final int PICK = 1001;

    private final Activity activity;
    private final Kernel kernel;
    private final Runnable done;
    private final Runnable cancel;
    private final ScrollView root;
    private final TextView status;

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
        sub.setText("Debian 13 (Trixie) ARM64 · Labwc (Wayland) + Xwayland");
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
        refresh();

        LinearLayout buttons = new LinearLayout(activity);
        buttons.setOrientation(LinearLayout.HORIZONTAL);
        buttons.setGravity(Gravity.START);
        buttons.setPadding(0, dp(20), 0, 0);

        Button check = new Button(activity);
        check.setText("Проверить rootfs");
        check.setOnClickListener(v -> {
            refresh();
            if (kernel.installed()) {
                done.run();
            } else {
                Toast.makeText(activity, "rootfs ещё не установлен", Toast.LENGTH_SHORT).show();
            }
        });
        buttons.addView(check);

        Button pick = new Button(activity);
        pick.setText("Выбрать архив");
        pick.setOnClickListener(v -> {
            Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*");
            activity.startActivityForResult(i, PICK);
        });
        buttons.addView(pick);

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

        root = new ScrollView(activity);
        root.setBackgroundColor(activity.getColor(R.color.back));
        root.addView(box, new ViewGroup.LayoutParams(-1, -2));
    }

    private void refresh() {
        long pageKb = Kernel.pageSize() / 1024;
        File bin = kernel.binary();
        File tar = kernel.importTar();
        String abi = Build.SUPPORTED_ABIS.length > 0 ? Build.SUPPORTED_ABIS[0] : "?";
        StringBuilder sb = new StringBuilder();
        sb.append("Stage:   0/1 (runtime scaffold)\n");
        sb.append("Android: ").append(Build.VERSION.RELEASE).append(" (API ").append(Build.VERSION.SDK_INT).append(")\n");
        sb.append("ABI:     ").append(abi).append(", page size: ").append(pageKb).append(" KB\n");
        sb.append("Runtime: ").append(bin.getAbsolutePath()).append(bin.exists() ? " [OK]" : " [MISSING]").append('\n');
        sb.append("Rootfs:  ").append(kernel.root().getAbsolutePath()).append(kernel.installed() ? " [INSTALLED]" : " [EMPTY]").append('\n');
        sb.append("Import:  ").append(tar.getAbsolutePath()).append(tar.isFile() ? " [FOUND]" : " [none]").append('\n');
        sb.append("\nADB probe:\n");
        sb.append("adb shell run-as com.pocketlinux.app ").append(bin.getAbsolutePath()).append(" --probe");
        status.setText(sb.toString());
    }

    View view() {
        return root;
    }

    void importTar() {
        refresh();
        Toast.makeText(activity, "Потоковый распаковщик .tar.zst (plxsetup) будет добавлен на Этапе 2", Toast.LENGTH_LONG).show();
    }

    void picked(Uri uri) {
        Toast.makeText(activity, "Выбран файл: " + uri.getLastPathSegment() + " (Этап 2: plxsetup)", Toast.LENGTH_LONG).show();
    }

    void onLook() {
        root.setBackgroundColor(activity.getColor(R.color.back));
    }

    boolean goBack() {
        if (cancel != null) {
            cancel.run();
            return true;
        }
        return false;
    }

    boolean working() {
        return false;
    }

    void cancel() {
    }

    static void abandon() {
    }

    private int dp(int v) {
        return Math.round(v * activity.getResources().getDisplayMetrics().density);
    }
}
