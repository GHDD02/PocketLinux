package com.pocketlinux.app;

import android.graphics.Bitmap;
import android.graphics.Rect;
import android.net.LocalSocket;
import android.net.LocalSocketAddress;
import android.system.ErrnoException;
import android.system.Os;
import android.util.Log;

import java.io.ByteArrayOutputStream;
import java.io.DataInputStream;
import java.io.DataOutputStream;
import java.io.FileDescriptor;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.Buffer;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.IntBuffer;
import java.nio.channels.FileChannel;
import java.nio.charset.StandardCharsets;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * The app's end of the session host's socket (display/link_server.cpp implements the
 * protocol): the frame is shared memory the host composes into, told apart by dirty
 * rectangles; input, clipboard text and programs to start go back as lines.
 */
final class Link {
    /** What the host says; all of it on the link's thread. */
    interface Listener {
        /** A part of the frame changed, or the frame is new. */
        default void onFrame(Bitmap frame) { }

        /** KWin has activated or deactivated a Wayland text input. */
        default void onEditor(boolean enabled) { }

        /** Where the caret is, and the window it is in; empty when there is none. */
        default void onCaret(Rect caret, Rect window) { }

        /** Whether a finger that moves drags what is at this place, or scrolls. */
        default void onTouchKind(boolean drags, int x, int y) { }

        /** The pointer's shape, one of Win32 IDC_ numbers. */
        default void onPointerShape(int shape) { }

        /** Where the pointer is now, in Debian pixels; buttons: 1 left, 2 right, 4 middle. */
        default void onCursor(int x, int y, int buttons) { }

        /** Where a mouse can go, in Debian pixels: a program may keep it in. */
        default void onCursorClip(Rect clip) { }

        /** A view's window was closed, or minimized. */
        default void onWindowGone() { }

        default void onWindowMinimized() { }

        // For the desktop's link only.

        default void onImage(String line) { }

        default void onClipboard(String text) { }

        /** A window is new, or has another title or state. */
        default void onWindow(long hwnd, boolean minimized, String program, String title) { }

        default void onWindowEnded(long hwnd) { }

        /** This window is in front now, 0 if none is; it may be one that has a view. */
        default void onFront(long hwnd, boolean hasView) { }

        default void onIcon(long hwnd, Bitmap icon) { }

        /** The shell is there: Start and the taskbar. */
        default void onShell() { }

        /** A program records sound. */
        default void onRecording() { }

        /** A program needs the screen to stay on, as for a video, or no more. */
        default void onStayAwake(boolean on) { }

        /** The user wants the app's menu, or a file, or a web address, opened or shared by an app. */
        default void onHandOver(String verb, String what) { }

        /** Debian was shut down, or is to start again. */
        default void onEnded(SessionRun run, boolean restart) { }

        /** The session closed the connection without saying so. */
        default void onLost(SessionRun run) { }
    }

    private final String name;
    private final SessionRun sessionRun;
    private final Listener listener;
    private final long window;  // the one it shows alone, 0: the desktop
    private int width, height;  // of the display, 0 while nobody sees it
    // Lines go out in order on one thread, so a drag never overtakes the tap before it.
    private final ExecutorService out = Executors.newSingleThreadExecutor();
    private volatile boolean open = true;
    private volatile boolean ended;
    private volatile boolean editor;

    boolean editorActive() { return editor; }
    private volatile LocalSocket socket;
    private final Object connected = new Object();

    // A presenter borrows the live mapping. It must keep its own buffer position
    // and consume the rectangle list synchronously. A count of zero means refresh all.
    interface Presenter {
        boolean offer(Bitmap image, IntBuffer pixels, int stride, int[] rects, int count);
    }

    private Presenter presenter;
    private final Object imageLock = new Object();

    private DesktopFrames remote;

    void stream(DesktopFrames next) {
        synchronized (imageLock) {
            remote = next;
            if (next != null && content && frame != null)
                next.offer(frame.getWidth(), frame.getHeight(), shared, stride, damage, 0);
        }
    }

    void presentTo(Presenter next) {
        synchronized (imageLock) {
            presenter = next;
            if (content && frame != null) next.offer(frame, shared, stride, damage, 0);
        }
    }

    void detach(Presenter previous) {
        synchronized (imageLock) {
            if (presenter != previous) return;
            presenter = null;
            if (frame == null || !content || !open) return;
            // A static desktop may never send another update after a GL failure.
            synchronized (frame) {
                copyRegion(0, 0, frame.getWidth(), frame.getHeight());
            }
            listener.onFrame(frame);
        }
    }

    private IntBuffer shared;
    private volatile Bitmap frame;
    private int stride;
    private int[] row = new int[0];

    Link(String name, long window, int width, int height, Listener listener, SessionRun sessionRun) {
        this.sessionRun = sessionRun;
        this.name = name;
        this.window = window;
        this.width = width;
        this.height = height;
        this.listener = listener;
    }

    void connect() {
        new Thread(this::run, "pocketlinux-link").start();
    }

    // KScreen runs inside the existing session bus. Serialize scale changes, but
    // never make the UI, video or keyboard wait for a KWin round trip.
    private static final ExecutorService scaling = Executors.newSingleThreadExecutor();
    private int wantedScale, appliedScale, generation;
    private String scaleSocket;
    private boolean changing;

    void size(int w, int h) {
        size(w, h, 0, null);
    }

    synchronized void size(int w, int h, int units, String path) {
        if (w == width && h == height && units == wantedScale) return;
        width = w;
        height = h;
        if (units == wantedScale) {
            if (!changing) send(hello());
            return;
        }
        wantedScale = units;
        if (path != null) scaleSocket = path;
        changing = true;
        int ticket = ++generation;
        scaling.execute(() -> {
            synchronized (this) {
                if (!open || generation != ticket) return;
            }
            int result = -1;
            try (LocalSocket peer = new LocalSocket()) {
                peer.connect(new LocalSocketAddress(scaleSocket, LocalSocketAddress.Namespace.FILESYSTEM));
                peer.setSoTimeout(17000);
                new DataOutputStream(peer.getOutputStream()).writeInt(units);
                result = new DataInputStream(peer.getInputStream()).readInt();
            } catch (IOException e) {
                Log.w(Kernel.TAG, "Cannot change nested Plasma scale", e);
            }
            synchronized (this) {
                if (!open || generation != ticket) return;
                if (result >= 120 && result <= 420) appliedScale = result;
                changing = false;
                send(hello());
            }
        });
    }

    private synchronized String hello() {
        return (window == 0 ? "z " : "v " + window + " ") + width + " " + height
                + (window == 0 && appliedScale != 0 ? " " + appliedScale : "");
    }

    /** Debian was shut down, and said so. */
    boolean ended() {
        return ended;
    }

    /** What the display shows, null before there is anything. */
    Bitmap frame() {
        return frame;
    }

    void close() {
        sessionRun.close();
        open = false;
        LocalSocket s = socket;
        try {
            if (s != null) s.close();
        } catch (IOException ignored) {
        }
        synchronized (connected) {
            connected.notifyAll();
        }
        out.shutdownNow();
    }

    private void run() {
        while (open) {
            LocalSocket s = new LocalSocket(LocalSocket.SOCKET_STREAM);
            try {
                s.connect(new LocalSocketAddress(name, LocalSocketAddress.Namespace.ABSTRACT));
                s.getOutputStream().write((hello() + "\n").getBytes(StandardCharsets.UTF_8));
                synchronized (connected) {
                    socket = s;
                    connected.notifyAll();
                }
                read(s);
            } catch (IOException | RuntimeException e) {
                if (socket != null) Log.i(Kernel.TAG, "link: " + e);
            }
            boolean lost = socket != null && open && !ended;
            socket = null;
            if (lost) listener.onLost(sessionRun);
            try {
                s.close();
                Thread.sleep(50);  // the host is still starting, or has just ended
            } catch (IOException | InterruptedException ignored) {
            }
        }
    }

    private void read(LocalSocket s) throws IOException {
        InputStream in = s.getInputStream();
        ByteArrayOutputStream line = new ByteArrayOutputStream();
        byte[] buf = new byte[8192];
        FileDescriptor fd = null;
        for (int n; open && (n = in.read(buf)) > 0; ) {
            FileDescriptor[] got = s.getAncillaryFileDescriptors();
            if (got != null && got.length > 0) fd = got[0];
            for (int i = 0; i < n; i++) {
                if (buf[i] != '\n') {
                    line.write(buf[i]);
                    continue;
                }
                String text = line.toString(StandardCharsets.UTF_8.name());
                line.reset();
                if (text.startsWith("f ")) {
                    synchronized (imageLock) { map(text, fd); }
                    fd = null;
                } else {
                    take(text);
                }
            }
        }
    }

    private static int[] numbers(String line) {
        String[] f = line.substring(2).split(" ");
        int[] v = new int[f.length];
        for (int i = 0; i < f.length; i++) v[i] = Integer.parseInt(f[i]);
        return v;
    }

    private void map(String line, FileDescriptor fd) throws IOException {
        if (fd == null) throw new IOException("no frame descriptor");
        int[] v = numbers(line);  // width, height, bytes a row, where the pixels start
        try (FileInputStream f = new FileInputStream(fd)) {
            Buffer all = f.getChannel().map(FileChannel.MapMode.READ_ONLY, 0, v[3] + (long) v[2] * v[1]);
            all.position(v[3]);
            shared = ((ByteBuffer) all).slice().order(ByteOrder.LITTLE_ENDIAN).asIntBuffer();
        } finally {
            try {
                Os.close(fd);
            } catch (ErrnoException ignored) {
            }
        }
        stride = v[2] / 4;
        // What is in the memory can be of another size still. All of it is drawn next, and shown then.
        Bitmap b = Bitmap.createBitmap(v[0], v[1], Bitmap.Config.ARGB_8888);
        b.setHasAlpha(false);
        frame = b;
    }

    void take(String line) {
        if (!open || line.isEmpty()) return;
        if (line.length() == 1) {
            switch (line.charAt(0)) {
                case 'e': listener.onWindowGone(); break;
                case 'm': listener.onWindowMinimized(); break;
                case 'a': listener.onRecording(); break;
                case 'h':
                    hostReady = true;
                    notifyReady();
                    break;
            }
            return;
        }
        switch (line.charAt(0)) {
            case 'd':
                synchronized (imageLock) { copy(parseDamage(line, damage)); }
                break;
            case 'j':
                editor = line.equals("j 1");
                listener.onEditor(editor);
                break;
            case 'i': {
                int[] v = numbers(line);
                listener.onCaret(new Rect(v[0], v[1], v[0] + v[2], v[1] + v[3]),
                        new Rect(v[4], v[5], v[4] + v[6], v[5] + v[7]));
                break;
            }
            case 'g': {
                int[] v = numbers(line);
                listener.onTouchKind(v[0] == 2, v[1], v[2]);
                break;
            }
            case 'q':
                listener.onPointerShape(numbers(line)[0]);
                break;
            case 'c': {
                int[] v = numbers(line);
                listener.onCursor(v[0], v[1], v[2]);
                break;
            }
            case 'k': {
                int[] v = numbers(line);
                listener.onCursorClip(new Rect(v[0], v[1], v[2], v[3]));
                break;
            }
            case 'l': {
                String[] f = line.split("\t", 3);
                int[] v = numbers(f[0]);
                listener.onWindow(v[0], v[1] != 0, f[1], f[2]);
                break;
            }
            case '-':
                listener.onWindowEnded(numbers(line)[0]);
                break;
            case 'w':
            case 'u':
                listener.onFront(numbers(line)[0], line.charAt(0) == 'u');
                break;
            case 'o': {
                String[] f = line.split(" ");
                int size = Integer.parseInt(f[2]);
                int[] px = new int[size * size];
                for (int i = 0; i < px.length; i++) px[i] = Integer.parseUnsignedInt(f[3].substring(i * 8, i * 8 + 8), 16);
                listener.onIcon(Long.parseLong(f[1]), Bitmap.createBitmap(px, size, size, Bitmap.Config.ARGB_8888));
                break;
            }
            case 'y':
                listener.onStayAwake(numbers(line)[0] != 0);
                break;
            case 's': {
                int space = line.indexOf(' ', 2);
                if (space > 0) listener.onHandOver(line.substring(2, space), line.substring(space + 1));
                break;
            }
            case 'x':
                ended = true;
                listener.onEnded(sessionRun, numbers(line)[0] != 0);
                break;
            case 'I':
                listener.onImage(line);
                break;
            case 'p':
                listener.onClipboard(unescape(line.substring(2)));
                break;
            default:
        }
    }

    private volatile boolean hostReady, content;
    private boolean ready;
    private boolean sessionReady = true;

    // Set before connecting. A single changed pixel is not proof of an Xfce login.
    void requireSession() { sessionReady = false; }

    synchronized void confirmSession() {
        sessionReady = true;
        notifyReady();
    }
    private int firstColor = -1;

    // Labwc may commit a solid background before Waybar draws at the bottom.
    // Look at all dirty regions, including ones outside the middle of the screen.
    void checkContent(int[] pixels, int count) {
        if (content || !open || count == 0) return;
        if (firstColor == -1) firstColor = pixels[0] & 0xFFFFFF;
        for (int i = 0; i < count; ++i) {
            if ((pixels[i] & 0xFFFFFF) != firstColor) {
                content = true;
                notifyReady();
                return;
            }
        }
    }

    private synchronized void notifyReady() {
        if (!ready && sessionReady && hostReady && content && sessionRun.active()) {
            ready = true;
            listener.onShell();
        }
    }

    // One line per committed frame. Keep the four-integer single-region form
    // and avoid allocating an array and a String per coordinate on every frame.
    private final int[] damage = new int[32 * 4];

    static int parseDamage(String line, int[] dest) {
        if (!line.startsWith("d ")) return 0;
        int n = 0, value = -1;
        for (int i = 2; i <= line.length(); ++i) {
            char c = i == line.length() ? ' ' : line.charAt(i);
            if (c == ' ') {
                if (value < 0 || n >= dest.length) return 0;
                dest[n++] = value;
                value = -1;
            } else {
                if (c < '0' || c > '9') return 0;
                value = Math.max(0, value) * 10 + c - '0';
                if (value > 4096) return 0;
            }
        }
        return n % 4 == 0 ? n : 0;
    }

    private void copy(int count) {
        Bitmap target = frame;
        if (count == 0 || shared == null || target == null) return;
        for (int i = 0; i < count; i += 4) {
            int x = damage[i], y = damage[i + 1], w = damage[i + 2], h = damage[i + 3];
            if (w == 0 || h == 0 || w > target.getWidth() - x || h > target.getHeight() - y ||
                    w > stride - x || (long)(y + h - 1) * stride + x + w > shared.capacity()) return;
        }
        // Preserve the original content/desktop handshake on the CPU. Once it
        // has succeeded the native mapping goes straight to the display texture.
        if (remote != null)
            remote.offer(target.getWidth(), target.getHeight(), shared, stride, damage, count / 4);
        if (content && presenter != null && presenter.offer(target, shared, stride, damage, count)) return;
        synchronized (target) {
            for (int i = 0; i < count; i += 4) {
                copyRegion(damage[i], damage[i + 1], damage[i + 2], damage[i + 3]);
            }
        }
        listener.onFrame(target);
        if (content && presenter != null) presenter.offer(target, shared, stride, damage, 0);
    }

    private void copyRegion(int x, int y, int w, int h) {
        // Before the first visible frame, retain the colour check used by
        // startup. The bounded fallback also works if JNI is unavailable.
        if (!content || !FrameCopy.available || !FrameCopy.blit(frame, shared, stride, x, y, w, h)) {
            int rows = Math.min(h, Math.max(1, 65536 / w));
            if (row.length < rows * w) row = new int[rows * w];
            for (int j = 0; j < h; j += rows) {
                int lines = Math.min(rows, h - j);
                if (stride == w) {
                    shared.position((y + j) * stride);
                    shared.get(row, 0, lines * w);
                } else {
                    for (int k = 0; k < lines; k++) {
                        shared.position((y + j + k) * stride + x);
                        shared.get(row, k * w, w);
                    }
                }
                frame.setPixels(row, 0, w, x, y + j, w, lines);
                checkContent(row, lines * w);
            }
        }
    }

    void pointer(int x, int y, int buttons) {
        send("m " + x + " " + y + " " + buttons);
    }

    /** A mouse that says how far it went, which is more than the pointer does at the edge of the screen. */
    void pointer(int x, int y, int buttons, int dx, int dy) {
        send("m " + x + " " + y + " " + buttons + " " + dx + " " + dy);
    }

    void click(int x, int y, int button) {
        pointer(x, y, 0);
        pointer(x, y, button);
        pointer(x, y, 0);
    }

    void wheel(int delta) {
        send("w " + delta);
    }

    /** The wheel sideways; positive is to the right. */
    void wheelSideways(int delta) {
        send("h " + delta);
    }

    /** The user is here now. */
    void focus() {
        send("f");
    }

    void askForIcon(long hwnd) {
        send("o " + hwnd);
    }

    void closeWindow(long hwnd) {
        send("x " + hwnd);
    }

    void key(int vk, boolean down) {
        send("k " + vk + " " + (down ? 1 : 0));
    }

    void press(int vk) {
        key(vk, true);
        key(vk, false);
    }

    void text(String s) {
        send("t " + s.replace("\n", ""));
    }

    void battery(int state) {
        send("B " + state);
    }

    void dns(String csv) {
        send("D " + csv);
    }

    void image(String line) {
        send(line);
    }

    void clipboard(String s) {
        send("p " + s.replace("\\", "\\\\").replace("\r", "").replace("\n", "\\n"));
    }

    /** Starts another program on the same desktop. */
    void start(String program) {
        send("r\t" + program);
    }

    private static String unescape(String s) {
        StringBuilder b = new StringBuilder(s.length());
        for (int i = 0; i < s.length(); i++) {
            char c = s.charAt(i);
            if (c == '\\' && i + 1 < s.length()) c = s.charAt(++i) == 'n' ? '\n' : s.charAt(i);
            b.append(c);
        }
        return b.toString();
    }

    private void send(String line) {
        if (!open) return;
        out.execute(() -> {
            try {
                synchronized (connected) {
                    while (open && socket == null) connected.wait();
                }
                LocalSocket s = socket;
                if (s == null) return;
                OutputStream o = s.getOutputStream();
                o.write((line + "\n").getBytes(StandardCharsets.UTF_8));
            } catch (IOException e) {
                Log.i(Kernel.TAG, "link: " + e);
            } catch (InterruptedException ignored) {
            }
        });
    }

    static String readAll(InputStream in) throws IOException {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        byte[] b = new byte[4096];
        int r;
        while ((r = in.read(b)) > 0) out.write(b, 0, r);
        return out.toString(StandardCharsets.UTF_8.name());
    }
}
