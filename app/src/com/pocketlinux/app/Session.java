package com.pocketlinux.app;

import android.app.ActivityManager;
import android.content.ActivityNotFoundException;
import android.content.BroadcastReceiver;
import android.content.IntentFilter;
import android.os.BatteryManager;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.ComponentName;
import android.content.Context;
import android.content.pm.ApplicationInfo;
import android.content.Intent;
import android.graphics.Bitmap;
import android.graphics.Rect;
import android.net.ConnectivityManager;
import android.net.LinkProperties;
import android.net.Network;
import android.net.Uri;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.widget.Toast;

import java.io.IOException;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

/**
 * The Debian that runs, and what the app knows of it. There is one for the whole app: the desktop
 * ({@link MainActivity}) comes and goes while {@link SessionService} keeps it running.
 * while {@link SessionService} keeps it running. Everything here is on the main thread, but for what
 * the link calls.
 */
final class Session implements Link.Listener {
    static final class Window {
        final long hwnd;
        String program = "", title = "";
        boolean minimized;
        Bitmap icon;

        Window(long hwnd) {
            this.hwnd = hwnd;
        }

        /** Without its path. */
        String file() {
            return program.substring(program.lastIndexOf('\\') + 1);
        }
    }

    private static Session one;

    static Session get(Context ctx) {
        if (one == null) one = new Session(ctx.getApplicationContext());
        return one;
    }

    final Kernel kernel;
    private final Context app;
    private final Handler main = new Handler(Looper.getMainLooper());
    private volatile Link link;
    private int shownWidth, shownHeight;  // of the desktop, 0 while nobody sees it
    private MainActivity desktop;
    private volatile Rect cursorClip;     // what the desktop was last told of it
    private final List<PanelActivity> programs = new ArrayList<>();
    private PanelActivity front;          // where the user is, or was last
    private final Map<Long, Window> windows = new LinkedHashMap<>();
    private final Map<Long, Bitmap> icons = new HashMap<>();
    private long frontWindow;
    private boolean shellThere;
    private int dpi = 96;
    private boolean nativePixels;

    boolean preferNativePixels() {
        return Releases.PLASMA_ID.equals(app.getPackageName()) &&
                app.getSharedPreferences("app", Context.MODE_PRIVATE).getBoolean("plasma_native_pixels", true);
    }

    boolean useNativePixels() {
        return running() ? nativePixels : preferNativePixels();
    }
    private String theme;                 // "dark" or "light"
    private String told;                  // what the shell knows of the edge and the theme
    private int edge;                     // see PanelActivity.edge()

    private Session(Context app) {
        this.app = app;
        kernel = new Kernel(app);
        clipboard = app.getSystemService(ClipboardManager.class);
        clipboard.addPrimaryClipChangedListener(this::sendClipboard);
    }

    boolean running() {
        return link != null && kernel.running();
    }

    /** The DPI of Debian, which stays the same while it runs. */
    int dpi() {
        return running() ? dpi : 0;
    }

    /** Starts Debian if it does not run, with a display of this size and DPI, and its shell. */
    void start(int width, int height, int dpi, boolean terminal) throws IOException {
        if (running()) return;
        if (link != null) link.close();
        link = null;
        kernel.killStrays();
        windows.clear();
        icons.clear();
        frontWindow = 0;
        shellThere = false;
        this.dpi = dpi;
        nativePixels = preferNativePixels();
        SessionRun run = new SessionRun();
        kernel.start(width, height, dpi, terminal, nativePixels, () -> main.postDelayed(run.guard(() -> {
            // The process may exit before Link connects. Never apply this to its replacement.
            if (link != null && !link.ended()) onLost(run);
        }), 500));
        menuButton = 0;
        link = new Link(kernel.socket(), 0, shownWidth, shownHeight, this, run);
        if (!terminal && Releases.profile(app.getPackageName()) != null) {
            link.requireSession();
            waitForDesktop(link, run, 0);
        }
        link.connect();
        ++clipVersion;
        picture = null;
        shared = null;
        sendClipboard();
        if (!watchingBattery) {
            app.registerReceiver(battery, new IntentFilter(Intent.ACTION_BATTERY_CHANGED));
            watchingBattery = true;
        } else {
            Intent state = app.registerReceiver(null, new IntentFilter(Intent.ACTION_BATTERY_CHANGED));
            if (state != null) battery.onReceive(app, state);
        }
        if (!watchingNetwork) {
            try {
                ConnectivityManager cm = app.getSystemService(ConnectivityManager.class);
                if (cm != null) {
                    cm.registerDefaultNetworkCallback(netCallback);
                    watchingNetwork = true;
                }
            } catch (RuntimeException ignored) {
            }
        }
        SessionService.start(app);
        told = look();
    }

    private void waitForDesktop(Link source, SessionRun run, int attempts) {
        if (link != source || !run.active()) return;
        if (new java.io.File(kernel.root(), "run/pocket/" + Releases.profile(app.getPackageName()) + "/session-ready").isFile()) {
            Log.i(Kernel.TAG, "Desktop session responded");
            source.confirmSession();
        } else if (attempts < 600) {
            main.postDelayed(() -> waitForDesktop(source, run, attempts + 1), 250);
        }
    }

    /** What the shell is told, to start or later. */
    private String look() {
        return "\tedge\t" + edge + "\t" + theme;
    }

    /** The shell has the same as the app. */
    void setTheme(String theme) {
        this.theme = theme;
        tellLook();
    }

    boolean hasShell() {
        return false;
    }

    String shell() {
        return "pocketlinux-session";
    }

    void stop() {
        if (link != null) link.close();
        link = null;
        kernel.stop();
        ended();
    }

    private boolean watchingBattery;
    private boolean watchingNetwork;
    private final ConnectivityManager.NetworkCallback netCallback = new ConnectivityManager.NetworkCallback() {
        // The default-network callback supplies a consistent snapshot. A
        // synchronous lookup here can already refer to a different network.
        @Override
        public void onLinkPropertiesChanged(Network network, LinkProperties properties) {
            Link l = link;
            if (l != null) l.dns(Kernel.dnsServers(properties));
        }

        @Override
        public void onLost(Network network) {
            Link l = link;
            if (l != null) l.dns("");
        }
    };
    private final BroadcastReceiver battery = new BroadcastReceiver() {
        @Override
        public void onReceive(Context context, Intent intent) {
            if (link == null) return;
            int scale = intent.getIntExtra(BatteryManager.EXTRA_SCALE, 0);
            int level = intent.getIntExtra(BatteryManager.EXTRA_LEVEL, -1);
            int status = intent.getIntExtra(BatteryManager.EXTRA_STATUS, BatteryManager.BATTERY_STATUS_UNKNOWN);
            int state = 0;
            if (intent.getBooleanExtra(BatteryManager.EXTRA_PRESENT, false) && scale > 0 && level >= 0 && level <= scale) {
                state = 0x100 | (int) (100L * level / scale);
                if (intent.getIntExtra(BatteryManager.EXTRA_PLUGGED, 0) != 0) state |= 0x200;
                if (status == BatteryManager.BATTERY_STATUS_CHARGING) state |= 0x400;
                if (status == BatteryManager.BATTERY_STATUS_DISCHARGING) state |= 0x800;
            }
            link.battery(state);
        }
    };

    private void ended() {
        if (watchingBattery) {
            app.unregisterReceiver(battery);
            watchingBattery = false;
        }
        if (watchingNetwork) {
            try {
                ConnectivityManager cm = app.getSystemService(ConnectivityManager.class);
                if (cm != null) cm.unregisterNetworkCallback(netCallback);
            } catch (RuntimeException ignored) {
            }
            watchingNetwork = false;
        }
        SessionService.stop(app);
        needed = false;
        tellAwake();
        windows.clear();
        for (PanelActivity p : new ArrayList<>(programs)) p.finishAndRemoveTask();
    }

    Link link() {
        return link;
    }

    // ---- Who shows it ----

    void attach(MainActivity a) {
        desktop = a;
        if (cursorClip != null) a.onCursorClip(cursorClip);
    }

    void detach(MainActivity a) {
        if (desktop != a) return;
        desktop = null;
        showDesktop(0, 0, 0);
        if (front == a) front = null;
        if (programs.isEmpty()) stop();
    }

    void nowAt(PanelActivity a) {
        front = a;
    }

    /** The desktop has this size on the display, 0 while it is not on it. */
    void showDesktop(int width, int height, int edge) {
        shownWidth = width;
        shownHeight = height;
        if (width > 0) this.edge = edge;
        if (link == null) return;
        link.size(width, height);
        tellLook();
    }

    private void tellLook() {
        if (link == null || !shellThere || !hasShell() || look().equals(told)) return;
        told = look();
    }

    // ---- Programs and their windows ----

    Window window(long hwnd) {
        return windows.get(hwnd);
    }

    Window windowOf(String program) {
        if (running()) for (Window w : windows.values()) if (w.program.equalsIgnoreCase(program)) return w;
        return null;
    }

    void listPrograms() {
    }

    Window frontWindow() {
        return windows.get(frontWindow);
    }

    private void tell(String what) {
        if ((app.getApplicationInfo().flags & ApplicationInfo.FLAG_DEBUGGABLE) != 0) Log.i(Kernel.TAG, "[test] " + what);
    }

    @Override
    public void onWindow(long hwnd, boolean minimized, String program, String title) {
        main.post(() -> {
            Window w = windows.get(hwnd);
            boolean known = w != null;
            if (!known) windows.put(hwnd, w = new Window(hwnd));
            w.program = program;
            w.title = title;
            w.minimized = minimized;
            w.icon = icons.get(hwnd);
            if (!known && link != null) link.askForIcon(hwnd);
            if (!known) tell("window " + hwnd + " " + w.file() + " " + title);
        });
    }

    @Override
    public void onWindowEnded(long hwnd) {
        main.post(() -> {
            tell("gone " + hwnd);
            windows.remove(hwnd);
            icons.remove(hwnd);
        });
    }

    @Override
    public void onIcon(long hwnd, Bitmap icon) {
        main.post(() -> {
            icons.put(hwnd, icon);
            Window w = windows.get(hwnd);
            if (w != null) w.icon = icon;
        });
    }

    @Override
    public void onFront(long hwnd, boolean hasView) {
        main.post(() -> frontWindow = hwnd);
    }

    void bringUp(PanelActivity from, long hwnd) {
        // Standalone window activities are deferred to Stage 2+.
    }

    // ---- What the session tells us (on the link's thread) ----

    @Override
    public void onFrame(Bitmap frame) {
        MainActivity d = desktop;
        if (d != null) d.onFrame(frame);
    }

    @Override
    public void onEditor(boolean enabled) {
        MainActivity d = desktop;
        if (d != null) d.onEditor(enabled);
    }

    @Override
    public void onCaret(Rect caret, Rect window) {
        MainActivity d = desktop;
        if (d != null) d.onCaret(caret, window);
    }

    @Override
    public void onTouchKind(boolean drags, int x, int y) {
        MainActivity d = desktop;
        if (d != null) d.onTouchKind(drags, x, y);
    }

    @Override
    public void onPointerShape(int shape) {
        MainActivity d = desktop;
        if (d != null) d.onPointerShape(shape);
    }

    @Override
    public void onCursor(int x, int y, int buttons) {
        MainActivity d = desktop;
        if (d != null) d.onCursor(x, y, buttons);
    }

    @Override
    public void onCursorClip(Rect clip) {
        cursorClip = clip;
        MainActivity d = desktop;
        if (d != null) d.onCursorClip(clip);
    }

    @Override
    public void onShell() {
        tell("shell");
        Link source = link;
        main.post(() -> {
            if (source == null || source != link) return;
            shellThere = true;
            kernel.hasDesktop();
            tellLook();
            if (desktop != null) desktop.onShell();
        });
    }

    // ---- The screen ----

    private boolean needed;  // by a program

    @Override
    public void onStayAwake(boolean on) {
        tell("awake " + on);
        main.post(() -> {
            needed = on && link != null;
            tellAwake();
        });
    }

    private int menuButton;

    int menuButton() {
        return link != null ? menuButton : 0;
    }

    boolean awake() {
        return needed || wantsAwake();
    }

    boolean wantsAwake() {
        return app.getSharedPreferences("app", Context.MODE_PRIVATE).getBoolean("keep the screen on", false);
    }

    void wantAwake(boolean on) {
        app.getSharedPreferences("app", Context.MODE_PRIVATE).edit().putBoolean("keep the screen on", on).apply();
        tellAwake();
    }

    private void tellAwake() {
        if (desktop != null) desktop.matchAwake();
        for (PanelActivity p : programs) p.matchAwake();
    }

    @Override
    public void onRecording() {
        main.post(() -> {
            if (front != null) front.askForMicrophone();
        });
    }

    @Override
    public void onHandOver(String verb, String what) {
        Log.i(Kernel.TAG, "to Android: " + verb);
        main.post(() -> {
            if (verb.equals("menu")) {
                if (front != null) front.menuAsked();
                return;
            }
            if (verb.equals("taskbar")) {
                try {
                    menuButton = Integer.parseInt(what.trim());
                } catch (NumberFormatException e) {
                    menuButton = 0;
                }
                if (desktop != null) desktop.matchHandle();
                return;
            }
            if (verb.equals("x86")) {
                if (front != null) front.wrongProcessor(what);
                return;
            }
            if (verb.equals("missing")) {
                int tab = what.indexOf('\t');
                if (front != null && tab > 0) front.missingFile(what.substring(tab + 1), what.substring(0, tab));
                return;
            }
            Context from = front != null ? front : app;
            try {
                if (verb.equals("video")) {
                    // On first install Android may focus the setup screen before
                    // the desktop panel exists. The activity keeps that focus
                    // when setup replaces its content, without another callback.
                    if (desktop == null || !desktop.hasWindowFocus() || !Releases.PLASMA_ID.equals(app.getPackageName())) {
                        Log.i(Kernel.TAG, "Video request ignored outside the focused Plasma desktop");
                        return;
                    }
                    desktop.startActivity(new Intent(desktop, VideoActivity.class)
                            .setData(LinuxFiles.video(app, what, kernel.hasPhoneStorage())));
                    return;
                }
                Intent i = LinuxFiles.intent(from, verb, what);
                if (!verb.equals("open") || !what.startsWith("http"))
                    i = Intent.createChooser(i, null).putExtra(Intent.EXTRA_EXCLUDE_COMPONENTS,
                            new ComponentName[] {new ComponentName(app, MainActivity.class)});
                if (from == app) i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
                from.startActivity(i);
            } catch (IOException | ActivityNotFoundException e) {
                if (verb.equals("video")) Log.w(Kernel.TAG, "Video open failed: " + e.getClass().getSimpleName());
                Toast.makeText(app, e.getMessage(), Toast.LENGTH_LONG).show();
            }
        });
    }

    @Override
    public void onEnded(SessionRun run, boolean restart) {
        kernel.finish(run);
        main.post(run.guard(() -> {
            link.close();
            link = null;
            ended();
            if (desktop == null) return;
            if (restart) desktop.launch(null);
            else desktop.finishAndRemoveTask();
        }));
    }

    @Override
    public void onLost(SessionRun run) {
        if (!run.active()) return;
        tell("lost");
        kernel.awaitExit();
        main.post(run.guard(() -> {
            link.close();
            link = null;
            String why = kernel.why();
            kernel.stop();
            ended();
            if (desktop != null) desktop.onLost(why);
            else Toast.makeText(app, app.getString(R.string.lost_title) + ". " + why, Toast.LENGTH_LONG).show();
        }));
    }

    // ---- The clipboard ----

    private final ClipboardManager clipboard;
    private volatile int clipVersion;
    private Uri picture;
    private final java.util.concurrent.ExecutorService images = java.util.concurrent.Executors.newSingleThreadExecutor();

    @Override
    public void onImage(String line) {
        main.post(() -> {
            int version = ++clipVersion;
            Link target = link;
            if (target == null) return;
            images.execute(() -> {
                if (version != clipVersion) return;
                try {
                    Uri uri = ClipboardImage.write(app, line);
                    main.post(() -> {
                        if (version != clipVersion || target != link) return;
                        picture = uri;
                        shared = null;
                        clipboard.setPrimaryClip(new ClipData("PocketLinux", new String[]{"image/png"}, new ClipData.Item(uri)));
                    });
                } catch (IOException | RuntimeException e) {
                    Log.w(Kernel.TAG, "Cannot export clipboard image", e);
                }
            });
        });
    }

    private void importImage(Uri uri) {
        Link target = link;
        picture = uri;
        shared = null;
        int version = ++clipVersion;
        images.execute(() -> {
            if (version != clipVersion) return;
            try {
                String line = ClipboardImage.read(app, uri);
                main.post(() -> {
                    if (version == clipVersion && target == link) target.image(line);
                });
            } catch (IOException | RuntimeException e) {
                main.post(() -> { if (version == clipVersion) picture = null; });
                Log.w(Kernel.TAG, "Cannot import clipboard image", e);
            }
        });
    }

    private String shared;  // what both clipboards hold

    @Override
    public void onClipboard(String text) {
        main.post(() -> {
            if (text.equals(shared)) return;  // our own, coming back
            ++clipVersion;
            picture = null;
            shared = text;
            clipboard.setPrimaryClip(ClipData.newPlainText("PocketLinux", text));
        });
    }

    /** Android's clipboard may only be read while a window of ours has the focus. */
    void sendClipboard() {
        if (link == null) return;
        if (!clipboard.hasPrimaryClip()) {
            // Without focus Android can hide the clip. A real clear must let Debian copy the same text again.
            if (front != null && front.hasWindowFocus()) {
                shared = null;
                ++clipVersion;
                picture = null;
            }
            return;
        }
        ClipData clip = clipboard.getPrimaryClip();
        if (clip == null || clip.getItemCount() == 0) return;
        Uri uri = clip.getItemAt(0).getUri();
        if (uri != null && clip.getDescription().hasMimeType("image/*")) {
            if ("content".equals(uri.getScheme()) && !uri.equals(picture)) importImage(uri);
            return;
        }
        ++clipVersion;
        picture = null;
        CharSequence c = clip.getItemAt(0).coerceToText(app);
        if (c == null || c.length() == 0 || c.length() > 100000) {
            shared = null;
            return;
        }
        String text = c.toString().replace("\r", "");
        if (text.equals(shared)) return;
        shared = text;
        link.clipboard(text);
    }
}
