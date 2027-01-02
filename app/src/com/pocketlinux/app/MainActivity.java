package com.pocketlinux.app;

import android.Manifest;
import android.app.AlertDialog;
import android.app.UiModeManager;
import android.content.ActivityNotFoundException;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.content.SharedPreferences;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.provider.Settings;
import android.text.SpannableString;
import android.text.style.RelativeSizeSpan;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowManager;
import android.widget.CheckBox;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.RadioButton;
import android.widget.RadioGroup;
import android.widget.SeekBar;
import android.widget.TextView;
import android.widget.Toast;

import java.io.IOException;
import java.util.ArrayList;
import java.util.List;

/** The Debian desktop, and before there is one, its setup. */
public final class MainActivity extends PanelActivity {
    private Setup setup;
    private Laptop laptop;

    private void showLaptop() {
        if (!seen || link() == null || laptop != null) return;
        new AlertDialog.Builder(this).setTitle(R.string.laptop)
                .setMessage(R.string.laptop_help)
                .setPositiveButton(R.string.laptop_usb, (dialog, which) -> connectLaptop(false))
                .setNeutralButton(R.string.laptop_adb, (dialog, which) -> connectLaptop(true))
                .setNegativeButton(R.string.cancel, null).show();
    }

    private void connectLaptop(boolean adb) {
        if (!seen || link() == null || laptop != null) return;
        laptop = new Laptop(this, link());
        laptop.begin(adb);
    }

    void laptopEnded() {
        laptop = null;
        onSize();
    }

    @Override protected void onStop() {
        if (laptop != null) laptop.stop();
        super.onStop();
    }
    private volatile StartView start;  // over everything while the app starts
    private volatile boolean seen;       // the desktop, since the session was started

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        turn();
        boolean fresh = state == null && !session.running();
        session.attach(this);
        pretend(getIntent());
        openRoot(fresh);
    }

    private void openRoot(boolean fresh) {
        if (isDestroyed() || isFinishing()) return;
        Kernel kernel = session.kernel;
        if (kernel.installing()) {
            main.postDelayed(() -> openRoot(fresh), 200);
            return;
        }
        if (kernel.rootfs.pending()) {
            new Thread(() -> {
                try {
                    kernel.rootfs.recover();
                    main.post(() -> openRoot(fresh));
                } catch (IOException e) {
                    main.post(() -> {
                        if (isDestroyed() || isFinishing()) return;
                        new AlertDialog.Builder(this).setTitle(R.string.recovery_failed)
                                .setMessage(getString(R.string.recovery_detail, e.getMessage()))
                                .setPositiveButton(R.string.recovery_retry, (d, w) -> openRoot(fresh))
                                .setNegativeButton(R.string.close, (d, w) -> finish())
                                .setCancelable(false).show();
                    });
                }
            }, "pocketlinux-recover").start();
            return;
        }
        kernel.tidy();
        // Only a fresh debug install can auto-import. Reinstalls always require the in-app confirmation.
        boolean reimport = !kernel.installed() && (getApplicationInfo().flags & ApplicationInfo.FLAG_DEBUGGABLE) != 0
                && getIntent().getBooleanExtra("import", false) && kernel.importTar().isFile();
        getIntent().removeExtra("import");
        if (session.kernel.installed() && !reimport) {
            showDesktop();
        } else {
            if (session.running()) session.stop();
            kernel.killStrays();
            showSetup(reimport, false);
        }
        if (fresh && (setup == null || !hasDesktopProfile())) {
            StartView v = new StartView(this);
            addContentView(v, new ViewGroup.LayoutParams(-1, -1));
            if (setup != null) v.ready();
            else start = v;
        }
        if (setup != null) main.postDelayed(() -> {
            if (!isDestroyed()) Updates.look(this);
        }, 5000);
    }

    /** Link received both host readiness and actual desktop content. */
    @Override
    public void onShell() {
        if (!seen) seen();
    }

    private void seen() {
        seen = true;
        session.kernel.hasDesktop();
        main.postDelayed(this::onSeen, 200);  // it draws itself first
    }

    @Override
    protected int taskbarButton() {
        return session == null ? 0 : session.menuButton();
    }

    /** The desktop is there: time for what the user should know. */
    private void onSeen() {
        cancelWait();
        StartView v = start;
        if (v != null) v.ready();
        start = null;
        main.postDelayed(() -> {
            if (isDestroyed() || panel == null) return;
            showHint();
            SharedPreferences prefs = getSharedPreferences("app", MODE_PRIVATE);
            String told = Gpu.name();
            if (hasDesktopProfile() || Gpu.fits() || told.equals(prefs.getString("told of gpu", null))) {
                Updates.look(this);
                return;
            }
            prefs.edit().putString("told of gpu", told).apply();
            new AlertDialog.Builder(this).setTitle(R.string.gpu_title).setMessage(R.string.gpu_about)
                    .setPositiveButton(R.string.next, null)
                    .setNeutralButton(R.string.help_report, (d, w) -> Report.show(this)).show();
        }, 2000);
    }

    /** No desktop yet. On a slow phone the first start takes its time, so this only asks. */
    private final Runnable tooLong = this::askToWait;
    private AlertDialog waiting;

    private void cancelWait() {
        main.removeCallbacks(tooLong);
        if (waiting != null) {
            waiting.dismiss();
            waiting = null;
        }
    }

    private void offerTerminal() {
        waiting = new AlertDialog.Builder(this).setTitle(R.string.terminal_mode)
                .setMessage(R.string.terminal_restart)
                .setPositiveButton(R.string.terminal_start, (d, w) -> {
                    if (seen || isDestroyed() || panel == null) return;
                    session.stop();
                    start(null, true);
                })
                .setNegativeButton(R.string.cancel, (d, w) -> askToWait())
                .setOnCancelListener(d -> askToWait()).show();
    }

    private void askToWait() {
        if (isDestroyed() || seen || !session.running()) return;
        if (!isShown()) {  // nothing is drawn while nobody looks
            main.postDelayed(tooLong, PATIENCE);
            return;
        }
        waiting = new AlertDialog.Builder(this).setTitle(R.string.slow_title).setMessage(R.string.slow_about)
                .setCancelable(false)
                .setNegativeButton(R.string.terminal_mode, (x, w) -> offerTerminal())
                .setPositiveButton(R.string.slow_wait, (x, w) -> main.postDelayed(tooLong, PATIENCE))
                .setNeutralButton(R.string.help_report, null).show();
        waiting.getButton(AlertDialog.BUTTON_NEUTRAL).setOnClickListener(v -> Report.show(this));
    }

    private static final int PATIENCE = 25000;

    @Override
    protected void onResume() {
        super.onResume();
        if (seen) Updates.look(this);
        if (!askedForStorage) return;
        askedForStorage = false;
        if (Older.mayUseFiles(this) && panel != null && session.running() && !session.kernel.hasPhoneStorage())
            new AlertDialog.Builder(this).setMessage(R.string.drive_about)
                    .setPositiveButton(R.string.drive_restart, (d, w) -> restart())
                    .setNegativeButton(R.string.later, null).show();
    }

    @Override
    protected void onDestroy() {
        super.onDestroy();
        cancelWait();
        if (setup != null) setup.cancel();
        session.detach(this);
    }

    // ---- Setup ----

    private void reinstall() {
        new AlertDialog.Builder(this).setTitle(R.string.bar_again).setMessage(R.string.reinstall_warning)
                .setPositiveButton(R.string.reinstall_continue, (d, w) -> {
                    session.stop();
                    showSetup(false, true);
                })
                .setNegativeButton(R.string.cancel, null).show();
    }

    private boolean hasDesktopProfile() {
        return Releases.profile(getPackageName()) != null;
    }

    private void showSetup(boolean reimport, boolean again) {
        setup = new Setup(this, session.kernel, () -> {
            setup = null;
            showDesktop();
            if (hasDesktopProfile()) {
                start = new StartView(this);
                addContentView(start, new ViewGroup.LayoutParams(-1, -1));
            } else if (!Older.mayUseFiles(this)) askForStorage();
        }, !again ? null : () -> {
            setup = null;
            showDesktop();
        });
        panel = null;
        bar = null;
        getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        setContentView(setup.view());
        if (reimport) setup.importTar();
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request == Setup.PICK && result == RESULT_OK && data != null && data.getData() != null && setup != null)
            setup.picked(data.getData());
    }

    // ---- The desktop ----

    private void showDesktop() {
        showPanel();
        fillBar();
        // Once the view has its size, so the display can match it.
        String first = program(getIntent());
        panel.post(() -> launch(first, () -> receive(getIntent())));
    }

    @Override
    protected void fillBar() {
        barButton(R.string.bar_keyboard, () -> panel.toggleKeyboard());
        addAwakeButton();
        barButton(R.string.bar_display, this::showDisplaySettings);
        if (Releases.PLASMA_ID.equals(getPackageName()) && session.kernel.virglBinary().canExecute())
            barButton(R.string.laptop, this::showLaptop);
        barButton(R.string.bar_mouse, this::toggleMouseMode);
        addDockButton();
        addCaptureButton();
        View storage = barButton(R.string.bar_storage, this::askForStorage);
        storage.setVisibility(Older.mayUseFiles(this) ? View.GONE : View.VISIBLE);
        barButton(R.string.bar_again, this::reinstall);
        barButton(R.string.bar_log, this::showLog);
        if (Language.canChoose()) {
            TextView t = (TextView) barButton(R.string.language_app, () -> Language.choose(this));
            t.setText(getString(R.string.language_sign, t.getText()));
        }
        barButton(R.string.help, () -> Help.show(this));
    }

    @Override
    protected void onLook() {
        super.onLook();
        if (setup != null) setup.onLook();
    }

    /** The window in front becomes an Android window. */
    private void popOut() {
        Session.Window w = session.frontWindow();
        if (w == null) Toast.makeText(this, R.string.no_window, Toast.LENGTH_SHORT).show();
        else session.bringUp(this, w.hwnd);
    }

    @Override
    protected Link link() {
        return session.link();
    }

    @Override
    protected void onSize() {
        if (panel == null) return;
        if (laptop != null && laptop.overrideSize()) return;
        int[] size = isShown() ? desktopSize() : new int[] {0, 0};
        session.showDesktop(size[0], size[1], edge());
    }

    /** Ends Debian and starts it again. */
    void restart() {
        session.stop();
        launch(null);
    }

    /** An entry of a list: what it is, and below in small letters more about it. */
    static CharSequence twoLines(String first, String second) {
        SpannableString s = new SpannableString(first + "\n" + second);
        s.setSpan(new RelativeSizeSpan(0.75f), first.length() + 1, s.length(), 0);
        return s;
    }

    /** Has Debian run, and starts a program if there is one to start. */
    @Override
    void launch(String program) {
        launch(program, null);
    }

    private void launch(String program, Runnable then) {
        Gpu.ask(this, () -> {
            if (isDestroyed() || panel == null || !start(program, false)) return;
            if (then != null) then.run();
        });
    }

    private boolean start(String program, boolean terminal) {
        int[] size = desktopSize();
        try {
            onSize();
            if (!session.running()) {
                seen = false;
                cancelWait();
                main.postDelayed(tooLong, PATIENCE);
            } else if (!seen && session.kernel.desktopSeen()) {
                seen();  // by another one of us
            } else if (!seen && waiting == null && !main.hasCallbacks(tooLong)) {
                main.postDelayed(tooLong, PATIENCE);
            }
            session.start(Math.max(size[0], 640), Math.max(size[1], 400), desktopDpi(), terminal);
        } catch (IOException e) {
            leaveStart();
            showLost(R.string.not_started, e.getMessage(), Kernel.unfit(this) == null ? () -> launch(null) : null);
            return false;
        }
        panel.attach(session.link());
        // What is on the display already does not come again by itself.
        if (session.link().frame() != null) panel.show(session.link().frame());
        if (hasWindowFocus()) session.link().focus();
        if (program != null) session.link().start(program);
        if (!hasDesktopProfile()) askForNotifications();
        return true;
    }

    private void leaveStart() {
        cancelWait();
        StartView v = start;
        if (v != null) v.ready();
        start = null;
    }

    /** Once: the notification that leads back to Debian, and turns it off. */
    void askForNotifications() {
        SharedPreferences prefs = getSharedPreferences("app", MODE_PRIVATE);
        if (Build.VERSION.SDK_INT < 33 || prefs.getBoolean("asked for notifications", false)
                || checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) == PackageManager.PERMISSION_GRANTED) return;
        prefs.edit().putBoolean("asked for notifications", true).apply();
        requestPermissions(new String[] {Manifest.permission.POST_NOTIFICATIONS}, 2);
    }

    void onLost(String why) {
        leaveStart();
        showLost(R.string.lost_title, why, () -> launch(null));
    }

    /** Back hides the bar; without it, it leaves the app with Debian still running. */
    @Override
    public void onBackPressed() {
        if (bar != null && bar.getVisibility() == View.VISIBLE) bar.setVisibility(View.GONE);
        else if (setup != null && setup.goBack()) return;
        else if (setup != null && setup.working() || session.running()) moveTaskToBack(true);
        else finish();
    }

    // ---- Files from and to other apps ----

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        if (panel == null) return;  // still setting up
        String program = program(intent);
        launch(program, () -> receive(intent));
    }

    /** A program to start: for development only, as any app could ask for it. */
    private String program(Intent intent) {
        boolean debug = (getApplicationInfo().flags & ApplicationInfo.FLAG_DEBUGGABLE) != 0;
        return debug ? intent.getStringExtra("run") : null;
    }

    /** For development only: how it is on another phone, or with another version. */
    private void pretend(Intent intent) {
        if ((getApplicationInfo().flags & ApplicationInfo.FLAG_DEBUGGABLE) == 0) return;
        Gpu.pretend = intent.getStringExtra("gpu");
        Updates.pretendCurrent = intent.getStringExtra("version");
        Updates.pretendLatest = intent.getStringExtra("latest");
        Updates.pretendApk = intent.getStringExtra("apk");
    }

    private void receive(Intent intent) {
        if ((intent.getFlags() & Intent.FLAG_ACTIVITY_LAUNCHED_FROM_HISTORY) != 0) return;  // done before
        String action = String.valueOf(intent.getAction());
        List<Uri> files = new ArrayList<>();
        switch (action) {
            case Intent.ACTION_VIEW:
                if (intent.getData() != null) files.add(intent.getData());
                break;
            case Intent.ACTION_SEND: {
                Uri one = intent.getParcelableExtra(Intent.EXTRA_STREAM);
                CharSequence text = intent.getCharSequenceExtra(Intent.EXTRA_TEXT);
                if (one != null) files.add(one);
                else if (text != null) {
                    session.link().clipboard(text.toString());
                    Toast.makeText(this, R.string.text_brought, Toast.LENGTH_LONG).show();
                }
                break;
            }
            case Intent.ACTION_SEND_MULTIPLE: {
                List<Uri> some = intent.getParcelableArrayListExtra(Intent.EXTRA_STREAM);
                if (some != null) files.addAll(some);
                break;
            }
            default:
        }
        files.removeIf(java.util.Objects::isNull);
        setIntent(new Intent());
        if (files.isEmpty()) return;
        boolean open = action.equals(Intent.ACTION_VIEW);
        String name = LinuxFiles.nameOf(this, files.get(0));
        if (!open || LinuxFiles.harmless(name)) {
            bring(files, open);
            return;
        }
        new AlertDialog.Builder(this).setTitle(getString(R.string.open_title, name))
                .setMessage(R.string.open_about)
                .setPositiveButton(R.string.open_button, (d, w) -> bring(files, true)).setNegativeButton(R.string.cancel, null).show();
    }

    private void bring(List<Uri> files, boolean open) {
        Link to = session.link();
        boolean hasPhone = session.kernel.hasPhoneStorage();
        new Thread(() -> {
            try {
                String last = null;
                for (Uri f : files) last = LinuxFiles.bring(this, f, hasPhone);
                if (open && last != null) to.start("xdg-open\t" + last);
            } catch (IOException e) {
                main.post(() -> Toast.makeText(this, e.getMessage(), Toast.LENGTH_LONG).show());
            }
        }, "pocketlinux-files").start();
    }

    private boolean askedForStorage;

    private void askForStorage() {
        new AlertDialog.Builder(this).setTitle(R.string.bar_storage)
                .setMessage(R.string.storage_about)
                .setPositiveButton(R.string.storage_allow, (d, w) -> {
                    askedForStorage = true;
                    if (Older.askForFiles(this)) return;
                    try {
                        startActivity(new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                                Uri.parse("package:" + getPackageName())));
                    } catch (ActivityNotFoundException e) {
                        startActivity(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION));
                    }
                })
                .setNegativeButton(R.string.storage_not_now, null).show();
    }

    private static final int[] SCALE_PRESETS = {0, 100, 125, 150, 175, 200, 225, 250, 300};
    private static final int SCALE_STEP = 5;
    private static final String PREF_THEME = "theme";
    private static final String PREF_SHAPE = "display_shape";
    private static final int[][] SHAPES = {{0, 0}, {16, 9}, {16, 10}, {4, 3}};

    /** The shape of the desktop: an index into SHAPES, of which the first is the screen's own. */
    private int shape() {
        int i = getSharedPreferences("app", MODE_PRIVATE).getInt(PREF_SHAPE, 0);
        return i > 0 && i < SHAPES.length ? i : 0;
    }

    /** Only here: a program in a window of Android's own fills that. */
    @Override
    protected int[] desktopSize() {
        int[] all = super.desktopSize(), shape = SHAPES[shape()];
        return shaped(all[0], all[1], shape[0], shape[1]);
    }

    /** Whether the desktop turns with the phone. Otherwise it lies on its side, as wide as a PC's. */
    private boolean turns() {
        return getSharedPreferences("app", MODE_PRIVATE).getBoolean("turns", false);
    }

    private void turn() {
        setRequestedOrientation(turns() ? ActivityInfo.SCREEN_ORIENTATION_FULL_SENSOR : ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE);
    }

    private TextView caption(Context ctx, int label) {
        TextView t = new TextView(ctx);
        t.setText(label);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        t.setAlpha(0.75f);
        return t;
    }

    private void showDisplaySettings() {
        final int[] chosen = {savedDisplayScale()};
        final int autoDpi = autoDpi();
        final int autoPct = Math.round(autoDpi * 100f / 96f);

        AlertDialog.Builder builder = new AlertDialog.Builder(this);
        Context dlgCtx = builder.getContext();

        ScrollView scroll = new ScrollView(dlgCtx);
        LinearLayout root = new LinearLayout(dlgCtx);
        root.setOrientation(LinearLayout.VERTICAL);
        int pad = dp(20);
        root.setPadding(pad, dp(12), pad, dp(8));
        scroll.addView(root);

        TextView valueLabel = new TextView(dlgCtx);
        valueLabel.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15);
        root.addView(valueLabel);

        SeekBar slider = new SeekBar(dlgCtx);
        slider.setMax((MAX_SCALE_PERCENT - MIN_SCALE_PERCENT) / SCALE_STEP);
        LinearLayout.LayoutParams slp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        slp.topMargin = dp(8);
        slp.bottomMargin = dp(12);
        root.addView(slider, slp);

        root.addView(caption(dlgCtx, R.string.display_presets));

        List<TextView> chips = new ArrayList<>();
        int perRow = 3;
        LinearLayout row = null;
        for (int i = 0; i < SCALE_PRESETS.length; i++) {
            if (i % perRow == 0) {
                row = new LinearLayout(dlgCtx);
                row.setOrientation(LinearLayout.HORIZONTAL);
                LinearLayout.LayoutParams rlp = new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                rlp.topMargin = dp(6);
                root.addView(row, rlp);
            }
            int preset = SCALE_PRESETS[i];
            TextView chip = new TextView(dlgCtx);
            chip.setText(preset == 0 ? getString(R.string.display_auto) : preset + "%");
            chip.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
            chip.setGravity(Gravity.CENTER);
            chip.setPadding(dp(8), dp(8), dp(8), dp(8));
            chip.setTag(preset);
            LinearLayout.LayoutParams clp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
            if (i % perRow != 0) clp.leftMargin = dp(6);
            row.addView(chip, clp);
            chips.add(chip);
        }

        final int defaultChipColor = valueLabel.getCurrentTextColor();
        final boolean[] updatingSlider = {false};
        Runnable refresh = () -> {
            int pct = chosen[0];
            if (pct == 0) {
                valueLabel.setText(getString(R.string.display_scale_auto_value, autoPct, autoDpi));
            } else {
                int dpi = Math.max(96, Math.min(480, Math.round(96f * pct / 100f)));
                valueLabel.setText(getString(R.string.display_scale_custom_value, pct, dpi));
            }
            updatingSlider[0] = true;
            int sliderPct = pct == 0 ? Math.max(MIN_SCALE_PERCENT, Math.min(MAX_SCALE_PERCENT, autoPct)) : pct;
            slider.setProgress(Math.round((sliderPct - MIN_SCALE_PERCENT) / (float) SCALE_STEP));
            updatingSlider[0] = false;

            for (TextView chip : chips) {
                boolean active = ((Integer) chip.getTag()) == pct;
                GradientDrawable bg = new GradientDrawable();
                bg.setCornerRadius(dp(8));
                bg.setColor(active ? 0xFF1A73E8 : 0x26808080);
                chip.setBackground(bg);
                chip.setTextColor(active ? Color.WHITE : defaultChipColor);
            }
        };

        for (TextView chip : chips) {
            chip.setOnClickListener(v -> {
                chosen[0] = (Integer) v.getTag();
                refresh.run();
            });
        }

        slider.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override
            public void onProgressChanged(SeekBar bar, int progress, boolean fromUser) {
                if (updatingSlider[0] || !fromUser) return;
                chosen[0] = MIN_SCALE_PERCENT + progress * SCALE_STEP;
                refresh.run();
            }

            @Override
            public void onStartTrackingTouch(SeekBar bar) { }

            @Override
            public void onStopTrackingTouch(SeekBar bar) { }
        });

        LinearLayout.LayoutParams blp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        blp.topMargin = dp(16);
        root.addView(caption(dlgCtx, R.string.display_shape), blp);
        RadioGroup shapes = new RadioGroup(dlgCtx);
        for (int i = 0; i < SHAPES.length; i++) {
            RadioButton b = new RadioButton(dlgCtx);
            b.setId(i + 1);
            b.setText(i == 0 ? getString(R.string.shape_screen) : SHAPES[i][0] + ":" + SHAPES[i][1]);
            shapes.addView(b);
        }
        shapes.check(shape() + 1);
        root.addView(shapes);

        root.addView(caption(dlgCtx, R.string.display_theme), blp);
        // Android keeps the choice, but does not tell it: so it is kept here too.
        int theme = getSharedPreferences("app", MODE_PRIVATE).getInt(PREF_THEME, UiModeManager.MODE_NIGHT_AUTO);
        RadioGroup themes = new RadioGroup(dlgCtx);
        int[] modes = {UiModeManager.MODE_NIGHT_AUTO, UiModeManager.MODE_NIGHT_NO, UiModeManager.MODE_NIGHT_YES};
        int[] modeNames = {R.string.theme_android, R.string.theme_light, R.string.theme_dark};
        for (int i = 0; i < modes.length; i++) {
            RadioButton b = new RadioButton(dlgCtx);
            b.setId(i + 1);
            b.setText(modeNames[i]);
            themes.addView(b);
            if (modes[i] == theme) themes.check(i + 1);
        }
        root.addView(themes);

        boolean plasma = Releases.PLASMA_ID.equals(getPackageName());
        CheckBox nativeBox = new CheckBox(dlgCtx);
        CheckBox keyboardBox = new CheckBox(dlgCtx);
        if (plasma) {
            nativeBox.setText(R.string.display_native);
            nativeBox.setChecked(session.preferNativePixels());
            root.addView(nativeBox, blp);
            TextView detail = new TextView(dlgCtx);
            detail.setText(R.string.display_native_about);
            detail.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
            detail.setAlpha(0.75f);
            root.addView(detail);
            keyboardBox.setText(R.string.auto_keyboard);
            keyboardBox.setChecked(getSharedPreferences("app", MODE_PRIVATE).getBoolean("auto_keyboard", true));
            root.addView(keyboardBox, blp);
        }

        CheckBox smoothBox = new CheckBox(dlgCtx);
        smoothBox.setText(R.string.display_smooth_zoom);
        smoothBox.setChecked(savedSmoothZoom());
        root.addView(smoothBox, blp);

        TextView smoothNote = new TextView(dlgCtx);
        smoothNote.setText(R.string.display_smooth_zoom_about);
        smoothNote.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        smoothNote.setAlpha(0.75f);
        LinearLayout.LayoutParams nlp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        nlp.topMargin = dp(4);
        root.addView(smoothNote, nlp);

        CheckBox turnBox = new CheckBox(dlgCtx);
        turnBox.setText(R.string.display_turn);
        turnBox.setChecked(turns());
        LinearLayout.LayoutParams tlp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        tlp.topMargin = dp(12);
        root.addView(turnBox, tlp);

        CheckBox clearBox = new CheckBox(dlgCtx);
        clearBox.setText(R.string.display_clear);
        clearBox.setChecked(staysClear());
        root.addView(clearBox, tlp);

        TextView gpu = new TextView(dlgCtx);
        CheckBox displayGpu = new CheckBox(dlgCtx);
        boolean initialGpu = plasma && panel.output.requested();
        if (plasma) {
            displayGpu.setText(R.string.display_gles);
            displayGpu.setChecked(initialGpu);
            root.addView(displayGpu, blp);
            DesktopSurface output = panel.output;
            String name = output.renderer();
            String mode = name != null ? name : getString(output.failed() ? R.string.display_gles_failed : R.string.display_bitmap);
            if (output.software() != null) mode = getString(R.string.display_gles_software, output.software());
            android.graphics.Bitmap image = session.link() == null ? null : session.link().frame();
            String geometry = image == null ? "" : "\n" + image.getWidth() + "×" + image.getHeight()
                    + " → " + panel.getWidth() + "×" + panel.getHeight();
            gpu.setText(mode + geometry + "\n" + getString(R.string.display_plasma_cpu));
        } else gpu.setText(Gpu.unfit() ? getString(R.string.display_no_gpu) : getString(R.string.display_gpu, Gpu.name()));
        gpu.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        root.addView(gpu, blp);
        if (plasma && session.kernel.virglBinary().canExecute()) {
            android.widget.Button check = new android.widget.Button(dlgCtx);
            check.setText(R.string.graphics_check);
            TextView results = new TextView(dlgCtx);
            results.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
            results.setTextIsSelectable(true);
            check.setOnClickListener(v -> GraphicsCheck.run(this, session.kernel, check, results));
            root.addView(check, blp);
            root.addView(results, blp);
        }

        refresh.run();

        builder
                .setTitle(R.string.bar_display)
                .setView(scroll)
                .setPositiveButton(R.string.display_apply, (d, w) -> {
                    boolean smooth = smoothBox.isChecked();
                    if (plasma) {
                        getSharedPreferences("app", MODE_PRIVATE).edit()
                                .putBoolean("plasma_native_pixels", nativeBox.isChecked())
                                .putBoolean("auto_keyboard", keyboardBox.isChecked()).apply();
                    }
                    int mode = modes[themes.getCheckedRadioButtonId() - 1];
                    getSharedPreferences("app", MODE_PRIVATE).edit()
                            .putInt(PREF_DISPLAY_SCALE, chosen[0])
                            .putBoolean(PREF_SMOOTH_ZOOM, smooth)
                            .putInt(PREF_THEME, mode)
                            .putInt(PREF_SHAPE, shapes.getCheckedRadioButtonId() - 1)
                            .putBoolean("turns", turnBox.isChecked())
                            .putBoolean("stay clear", clearBox.isChecked())
                            .apply();
                    Older.theme(MainActivity.this, mode);
                    if (panel != null) {
                        panel.setSmoothWhenZoomed(smooth);
                        if (plasma && displayGpu.isChecked() != initialGpu) {
                            getSharedPreferences("app", MODE_PRIVATE).edit()
                                    .putBoolean(DesktopSurface.KEY, displayGpu.isChecked()).apply();
                            panel.output.enable(displayGpu.isChecked(), true);
                        }
                    }
                    turn();
                    if (panel != null) keepClear(panel.getRootWindowInsets());
                    onSize();  // the shape
                    boolean scaleChanged = configuredDpi() != session.dpi() || (chosen[0] > 0) != sessionUsedCustomScale();
                    if (session.running() && (scaleChanged || session.useNativePixels() != session.preferNativePixels())) {
                        new AlertDialog.Builder(this)
                                .setMessage(R.string.display_restart_about)
                                .setPositiveButton(R.string.drive_restart, (d2, w2) -> {
                                    session.stop();
                                    launch(null);
                                })
                                .setNegativeButton(R.string.later, null)
                                .show();
                    }
                })
                .setNegativeButton(R.string.cancel, null)
                .show();
    }
}
