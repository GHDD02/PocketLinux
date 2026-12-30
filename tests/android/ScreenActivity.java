package com.pocketlinux.app;

import android.app.Activity;
import android.content.Intent;
import android.graphics.Bitmap;
import android.graphics.Color;
import android.net.LocalServerSocket;
import android.net.LocalSocket;
import android.os.Bundle;
import android.os.SystemClock;
import android.util.Log;
import android.widget.FrameLayout;
import java.io.File;
import java.io.FileDescriptor;
import java.io.IOException;
import java.io.RandomAccessFile;
import java.nio.ByteOrder;
import java.nio.IntBuffer;
import java.nio.channels.FileChannel;
import java.nio.charset.StandardCharsets;

/** Only in the isolated display test APK. Feed a known 1-pixel grid over the real Link. */
public final class ScreenActivity extends Activity implements Link.Listener {
    private static final int W = 2340, H = 1080, STRIDE = W + 13;
    private static final int[] GRID = {0x112233, 0xeecc55, 0x1122dd, 0x88aa99};
    private PanelView panel;
    private Link link;
    private volatile LocalSocket client;
    private IntBuffer pixels;

    @Override public void onCreate(Bundle saved) {
        super.onCreate(saved);
        Older.wholeScreen(getWindow());
        FrameLayout root = new FrameLayout(this);
        root.setBackgroundColor(Color.BLACK);
        panel = new PanelView(this);
        root.addView(panel.createOutput(), new FrameLayout.LayoutParams(-1, -1));
        panel.output.enable(true, true);
        root.addView(panel, new FrameLayout.LayoutParams(-1, -1));
        setContentView(root);
        Older.hideBars(getWindow());
        String name = getPackageName() + "." + System.nanoTime();
        link = new Link(name, 0, W, H, this, new SessionRun());
        panel.attach(link);
        new Thread(() -> serve(name)).start();
    }

    private void serve(String name) {
        File tmp = new File(getCacheDir(), "display-test");
        try (LocalServerSocket server = new LocalServerSocket(name);
             RandomAccessFile file = new RandomAccessFile(tmp, "rw")) {
            int length = STRIDE * H * 4;
            file.setLength(length);
            pixels = file.getChannel().map(FileChannel.MapMode.READ_WRITE, 0, length)
                    .order(ByteOrder.nativeOrder()).asIntBuffer();
            for (int y = 0; y < H; ++y)
                for (int x = 0; x < W; ++x)
                    pixels.put(y * STRIDE + x, GRID[(x & 1) + (y & 1) * 2]);
            link.connect();
            LocalSocket socket = server.accept();
            socket.setFileDescriptorsForSend(new FileDescriptor[]{file.getFD()});
            socket.getOutputStream().write(("f " + W + " " + H + " " + STRIDE * 4 + " 0\n")
                    .getBytes(StandardCharsets.US_ASCII));
            socket.setFileDescriptorsForSend(null);
            socket.getOutputStream().write(("d 0 0 " + W + " " + H + "\n").getBytes(StandardCharsets.US_ASCII));
            client = socket;
        } catch (IOException failure) {
            throw new IllegalStateException(failure);
        } finally {
            tmp.delete();
        }
    }

    @Override public void onFrame(Bitmap frame) { panel.show(frame); }

    @Override public void onWindowFocusChanged(boolean focused) {
        super.onWindowFocusChanged(focused);
        // After HOME the system gesture indicator can be restored after
        // onNewIntent. Test the entire desktop, including the bottom row.
        if (focused && panel != null) panel.post(() -> {
            if (hasWindowFocus()) Older.hideBars(getWindow());
        });
    }

    @Override protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        Older.hideBars(getWindow());
        String phase = intent.getStringExtra("phase");
        if ("load".equals(phase)) {
            new Thread(this::stream).start();
        } else if ("patch".equals(phase)) {
            LocalSocket socket = client;
            if (socket == null) throw new IllegalStateException("no client");
            for (int y = 510; y < 581; ++y)
                for (int x = 973; x < 1282; ++x)
                    pixels.put(y * STRIDE + x, 0x3ba246);
            pixels.put(1024 * STRIDE + 2243, 0xabcdef);
            try {
                socket.getOutputStream().write("d 973 510 309 71 2243 1024 1 1\n".getBytes(StandardCharsets.US_ASCII));
            } catch (IOException e) { throw new IllegalStateException(e); }
        } else if ("bitmap".equals(phase)) {
            panel.output.enable(false, true);
        } else if ("automatic".equals(phase)) {
            panel.output.enable(true, false);
        } else if ("again".equals(phase)) {
            panel.output.enable(true, true);
        }
        Log.i(Kernel.TAG, "SCREEN_TEST " + phase);
    }

    // Keep the source, workload and host identical when comparing presentation paths.
    // Send 300 updates, without manufacturing extra frames while the sender is late.
    private void stream() {
        int[] row = new int[1500];
        LocalSocket socket = client;
        byte[] line = "d 390 216 1500 648\n".getBytes(StandardCharsets.US_ASCII);
        long cpu = android.os.Process.getElapsedCpuTime(), start = SystemClock.elapsedRealtime();
        try {
            for (int i = 0; i < 300; i++) {
                long t = SystemClock.elapsedRealtime();
                java.util.Arrays.fill(row, (i & 1) == 0 ? 0x443399 : 0x006655);
                for (int y = 216; y < 864; y++) {
                    pixels.position(y * STRIDE + 390);
                    pixels.put(row);
                }
                socket.getOutputStream().write(line);
                SystemClock.sleep(Math.max(0, 33 - (SystemClock.elapsedRealtime() - t)));
            }
        } catch (IOException failure) { throw new IllegalStateException(failure); }
        long elapsed = SystemClock.elapsedRealtime() - start;
        Log.i(Kernel.TAG, "SCREEN_LOAD ms=" + elapsed + " cpu_ms=" +
                (android.os.Process.getElapsedCpuTime() - cpu));
    }

    @Override protected void onDestroy() {
        link.close();
        try { if (client != null) client.close(); } catch (IOException ignored) { }
        super.onDestroy();
    }
}
