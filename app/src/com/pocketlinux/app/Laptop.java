package com.pocketlinux.app;

import android.app.AlertDialog;
import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.hardware.usb.UsbAccessory;
import android.hardware.usb.UsbManager;
import android.net.LocalServerSocket;
import android.net.LocalSocket;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.os.ParcelFileDescriptor;
import android.os.SystemClock;
import android.system.Os;
import android.system.OsConstants;
import android.util.Log;
import android.view.WindowManager;
import android.widget.Toast;

import java.io.BufferedInputStream;
import java.io.BufferedOutputStream;
import java.io.Closeable;
import java.io.DataInputStream;
import java.io.DataOutputStream;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;

/** One foreground, user-initiated Debian session. No Android display capture or network listener. */
final class Laptop {
    private final MainActivity owner;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private final Link link;
    private final DesktopFrames frames = new DesktopFrames();
    private final boolean[] pressed = new boolean[256];
    private final AlertDialog dialog;
    private volatile long deadline;
    private volatile boolean closed;
    private Closeable connection;
    private BroadcastReceiver permission;
    private int width, height, scale, x, y, buttons;

    Laptop(MainActivity owner, Link link) {
        this.owner = owner;
        this.link = link;
        dialog = new AlertDialog.Builder(owner)
                .setTitle(R.string.laptop)
                .setMessage(R.string.laptop_wait)
                .setNegativeButton(R.string.laptop_stop, (d, w) -> stop())
                .setOnCancelListener(d -> stop()).create();
        dialog.setCanceledOnTouchOutside(false);
    }

    private final Runnable watchdog = new Runnable() {
        public void run() {
            if (closed) return;
            if (owner.link() != link || SystemClock.elapsedRealtime() > deadline) {
                ended(R.string.laptop_lost);
            } else ui.postDelayed(this, 1000);
        }
    };

    void begin(boolean adb) {
        deadline = SystemClock.elapsedRealtime()+90000;
        dialog.show();
        dialog.getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        ui.post(watchdog);
        if (adb) {
            start(null);
            return;
        }
        try {
            UsbManager usb = owner.getSystemService(UsbManager.class);
            UsbAccessory[] devices = usb == null ? null : usb.getAccessoryList();
            if (devices != null) for (UsbAccessory accessory : devices) {
                if (!"PocketLinux".equals(accessory.getManufacturer()) ||
                        !"Desktop".equals(accessory.getModel())) continue;
                if (usb.hasPermission(accessory)) start(accessory);
                else request(usb, accessory);
                return;
            }
            ended(R.string.laptop_no_usb);
        } catch (RuntimeException e) {
            ended(R.string.laptop_no_usb);
        }
    }

    private void request(UsbManager usb, UsbAccessory accessory) {
        String action = owner.getPackageName()+".DESKTOP_PERMISSION";
        permission = new BroadcastReceiver() {
            @Override public void onReceive(Context ctx, Intent intent) {
                if (!action.equals(intent.getAction()) || closed || permission == null) return;
                owner.unregisterReceiver(this);
                permission = null;
                if (usb.hasPermission(accessory)) start(accessory);
                else stop();
            }
        };
        IntentFilter filter = new IntentFilter(action);
        if (Build.VERSION.SDK_INT >= 33)
            owner.registerReceiver(permission, filter, Context.RECEIVER_NOT_EXPORTED);
        else owner.registerReceiver(permission, filter);
        usb.requestPermission(accessory, PendingIntent.getBroadcast(owner, 0,
                new Intent(action).setPackage(owner.getPackageName()), PendingIntent.FLAG_IMMUTABLE));
    }

    private synchronized void hold(Closeable socket) throws IOException {
        if (closed) {
            socket.close();
            throw new IOException("closed");
        }
        connection = socket;
    }

    private void start(UsbAccessory usb) {
        new Thread(() -> {
            try {
                if (usb == null) adb();
                else {
                    ParcelFileDescriptor fd = owner.getSystemService(UsbManager.class).openAccessory(usb);
                    if (fd == null) throw new IOException("accessory not opened");
                    hold(fd);
                    try (ParcelFileDescriptor file = fd) {
                        run(new FileInputStream(file.getFileDescriptor()), new FileOutputStream(file.getFileDescriptor()));
                    }
                }
            } catch (IOException | RuntimeException e) {
                if (!closed) Log.w(Kernel.TAG, "Desktop disconnected: " + e.getClass().getSimpleName());
            } finally {
                ui.post(() -> ended(R.string.laptop_lost));
            }
        }, "desktop-input").start();
    }

    private void adb() throws IOException {
        try (LocalServerSocket server = new LocalServerSocket("pocketlinux.desktop.v1")) {
            hold(() -> {
                try { Os.shutdown(server.getFileDescriptor(), OsConstants.SHUT_RDWR); }
                catch (Exception ignored) { }
                server.close();
            });
            while (!closed) {
                try (LocalSocket peer = server.accept()) {
                    int uid = peer.getPeerCredentials().getUid();
                    if (uid != 2000 && uid != 0) continue; // adbd, never another Android app
                    hold(peer);
                    peer.setSoTimeout(10000);
                    run(peer.getInputStream(), peer.getOutputStream());
                    return;
                }
            }
        }
    }

    private void run(InputStream input, OutputStream output) throws IOException {
        DataInputStream in = new DataInputStream(new BufferedInputStream(input, 16384));
        DataOutputStream out = new DataOutputStream(new BufferedOutputStream(output, 16384));
        out.writeInt(DesktopFrames.MAGIC);
        out.flush();
        if (in.readInt() != DesktopFrames.MAGIC) throw new IOException("protocol");
        int w = in.readInt(), h = in.readInt();
        if (in.readInt() != 0 || w < 640 || h < 400 || w > 1920 || h > 1200)
            throw new IOException("size");
        ui.post(() -> {
            if (closed || owner.link() != link) return;
            link.stream(frames);
            // A legacy viewer has no scale message. Use a desktop default.
            ui.postDelayed(() -> { if (width == 0) configure(w, h, 120); }, 200);
            link.focus();
        });
        new Thread(() -> {
            try {
                frames.writeTo(out);
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
            } catch (IOException ignored) {
                // Both directions use the same lifetime.
            } finally {
                ui.post(() -> ended(R.string.laptop_lost));
            }
        }, "desktop-video").start();
        while (!closed) {
            deadline = SystemClock.elapsedRealtime()+10000;
            int kind = in.readInt(), a = in.readInt(), b = in.readInt(), c = in.readInt();
            if (kind == 6) {
                ui.post(this::stop);
                return;
            }
            event(kind,a,b,c);
        }
    }

    private void configure(int w, int h, int units) {
        if (closed || owner.link() != link) return;
        if (w == width && h == height && scale == units) return;
        width = w;
        height = h;
        scale = units;
        dialog.setMessage(owner.getString(R.string.laptop_active, w, h));
        owner.onSize();
    }

    private synchronized void event(int kind, int a, int b, int c) throws IOException {
        if (closed) return;
        switch (kind) {
            case 0: // PLX1 keepalive, optionally carrying a new output and scale in 120ths
                if (a == 0 && b == 0 && c == 0) break;
                if (a < 640 || b < 400 || a > 4096 || b > 4096 ||
                        a*b > DesktopFrames.MAX_PIXELS || c < 120 || c > 420)
                    throw new IOException("invalid output");
                ui.post(() -> configure(a,b,c));
                break;
            case 1:
                if (a < 0 || a >= 4096 || b < 0 || b >= 4096 || (c & ~7) != 0)
                    throw new IOException("pointer");
                x = a; y = b; buttons = c;
                link.pointer(x,y,buttons);
                break;
            case 2:
                if (a < -1200 || a > 1200 || b < -1200 || b > 1200) throw new IOException("wheel");
                if (a != 0) link.wheel(a);
                if (b != 0) link.wheelSideways(b);
                break;
            case 3:
                if (a < 1 || a >= pressed.length || (b & ~1) != 0) throw new IOException("key");
                if (pressed[a] != (b == 1)) link.key(a, pressed[a] = (b == 1));
                break;
            case 4:
                if (!Character.isValidCodePoint(a) || Character.isISOControl(a) ||
                        (a >= 0xd800 && a <= 0xdfff)) throw new IOException("text");
                link.text(new String(Character.toChars(a)));
                break;
            case 5: release(); break;
            default: throw new IOException("event");
        }
    }

    private void release() {
        for (int k = 0; k < pressed.length; k++)
            if (pressed[k]) link.key(k, pressed[k] = false);
        if (buttons != 0) link.pointer(x,y,buttons = 0);
    }

    boolean overrideSize() {
        if (closed || width == 0) return false;
        link.size(width, height, scale,
                owner.session.kernel.root() + "/run/pocket/plasma/scale.sock");
        return true;
    }

    private void ended(int reason) {
        if (!closed) {
            stop();
            Toast.makeText(owner, reason, Toast.LENGTH_LONG).show();
        }
    }

    void stop() {
        synchronized (this) {
            if (closed) return;
            closed = true;
            release();
        }
        ui.removeCallbacks(watchdog);
        if (permission != null) {
            try { owner.unregisterReceiver(permission); } catch (IllegalArgumentException ignored) { }
            permission = null;
        }
        link.stream(null);
        frames.close();
        if (connection != null) {
            try { connection.close(); } catch (IOException ignored) { }
        }
        dialog.dismiss();
        owner.laptopEnded();
    }
}
