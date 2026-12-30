package com.pocketlinux.app;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.PixelFormat;
import android.graphics.RectF;
import android.os.Handler;
import android.os.HandlerThread;
import android.util.Log;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import java.nio.IntBuffer;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;

/** Android's compositor places the desktop under the transparent input and menu views. */
final class DesktopSurface extends SurfaceView implements SurfaceHolder.Callback {
    static final String KEY = "plasma_gles";
    private final PanelView panel;
    private Link link;
    private Worker worker;
    private String device;
    private boolean failed, force;
    private String software;

    String software() { return software; }

    boolean requested() { return getVisibility() == VISIBLE; }

    DesktopSurface(Context context, PanelView panel) {
        super(context);
        this.panel = panel;
        setFocusable(false);
        getHolder().setFormat(PixelFormat.RGBA_8888);
        getHolder().addCallback(this);
    }

    void bind(Link current) {
        if (link == current) return;
        if (link != null && worker != null) link.detach(worker);
        link = current;
        if (link != null && worker != null && device != null) link.presentTo(worker);
    }

    void enable(boolean on, boolean explicit) {
        if (!on) stop();
        force = explicit;
        software = null;
        failed = false;
        setVisibility(on ? VISIBLE : GONE);
    }

    String renderer() {
        return worker != null && worker.visible != null ? device : null;
    }

    boolean failed() { return failed; }

    boolean place(Bitmap image, RectF dst, boolean smooth) {
        Worker w = worker;
        if (w == null || w.visible != image) return false;
        w.position(Math.round(dst.left), Math.round(dst.top),
                Math.round(dst.width()), Math.round(dst.height()), smooth);
        return true;
    }

    @Override public void surfaceCreated(SurfaceHolder holder) { }

    @Override public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
        if (width <= 0 || height <= 0 || getVisibility() != VISIBLE) return;
        if (worker == null) {
            worker = new Worker(holder.getSurface(), width, height);
            worker.start();
        } else {
            worker.resize(width, height);
        }
    }

    @Override public void surfaceDestroyed(SurfaceHolder holder) {
        stop();
    }

    private void stop() {
        Worker old = worker;
        if (old == null) return;
        worker = null;
        device = null;
        old.cancelled = true;
        if (link != null) link.detach(old);
        old.shutdown();
        panel.invalidate();
    }

    private void fallback(Worker source, RuntimeException error) {
        if (source != worker) return;
        Log.w(Kernel.TAG, "GLES presentation failed, using bitmap", error);
        failed = true;
        stop();
        setVisibility(GONE);
    }

    // One queued draw at most. An update arriving during a swap starts a new
    // batch without blocking input, the socket thread or Android's main thread.
    private final class Worker implements Link.Presenter {
        private final Surface surface;
        private final HandlerThread thread = new HandlerThread("plasma-display");
        private final ScreenGl gl = new ScreenGl();
        private final DisplayDamage pending = new DisplayDamage();
        private final int[] rects = new int[256];
        private final Runnable render = this::render;
        private Handler handler;
        private int sw, sh, stride, x, y, w, h;
        private boolean smooth, queued;
        private Bitmap source;
        private IntBuffer pixels;
        private volatile boolean cancelled;
        private volatile Bitmap visible;
        private long swaps, uploaded;

        Worker(Surface surface, int width, int height) {
            this.surface = surface;
            sw = width;
            sh = height;
        }

        void start() {
            thread.start();
            handler = new Handler(thread.getLooper());
            handler.post(() -> {
                if (cancelled) return;
                try {
                    gl.open(surface, sw, sh);
                    post(() -> {
                        if (this != worker || cancelled) return;
                        if (!force && DisplayDriver.software(gl.renderer)) {
                            software = gl.renderer;
                            Log.i(Kernel.TAG, "GLES_SOFTWARE " + software + " using bitmap");
                            stop();
                            setVisibility(GONE);
                            return;
                        }
                        device = gl.renderer;
                        if (link != null) link.presentTo(this);
                    });
                } catch (RuntimeException error) {
                    post(() -> fallback(this, error));
                }
            });
        }

        void shutdown() {
            CountDownLatch closed = new CountDownLatch(1);
            handler.post(() -> {
                try { gl.close(); } finally { closed.countDown(); }
            });
            thread.quitSafely();
            try {
                if (!closed.await(800, TimeUnit.MILLISECONDS))
                    Log.w(Kernel.TAG, "GLES surface release delayed");
            } catch (InterruptedException interrupted) {
                Thread.currentThread().interrupt();
            }
        }

        private void schedule() {
            if (source == null || queued || cancelled) return;
            queued = true;
            handler.post(render);
        }

        synchronized void resize(int width, int height) {
            if (sw == width && sh == height) return;
            sw = width;
            sh = height;
            w = h = 0;
            schedule();
        }

        synchronized void position(int left, int top, int width, int height, boolean linear) {
            if (x == left && y == top && w == width && h == height && smooth == linear) return;
            x = left;
            y = top;
            w = width;
            h = height;
            smooth = linear;
            schedule();
        }

        @Override public synchronized boolean offer(Bitmap image, IntBuffer shared, int pitch, int[] changes, int n) {
            if (cancelled) return false;
            if (image != source) {
                source = image;
                pixels = shared.duplicate();
                pixels.clear();
                stride = pitch;
                w = h = 0;
                pending.full();
            } else if (n == 0) {
                pending.full();
            } else {
                pending.add(changes, n);
            }
            schedule();
            return true;
        }

        private void render() {
            Bitmap image;
            IntBuffer data;
            int pitch, count, left, top, width, height, surfaceHeight;
            boolean linear;
            synchronized (this) {
                queued = false;
                if (cancelled) return;
                image = source;
                data = pixels;
                pitch = stride;
                count = pending.drain(image.getWidth(), image.getHeight(), rects);
                left = x;
                top = y;
                width = w;
                height = h;
                surfaceHeight = sh;
                linear = smooth;
                if (width <= 0 || height <= 0) {
                    float scale = Math.min((float)sw / image.getWidth(), (float)sh / image.getHeight());
                    width = Math.round(image.getWidth() * scale);
                    height = Math.round(image.getHeight() * scale);
                    left = (sw - width) / 2;
                    top = (sh - height) / 2;
                }
            }
            try {
                if (count != 0) gl.upload(data, pitch, image.getWidth(), image.getHeight(), rects, count);
                gl.draw(surfaceHeight, left, top, width, height, linear);
                if (cancelled) return;
                gl.swap();
                for (int i = 0; i < count; i += 4) uploaded += (long)rects[i + 2] * rects[i + 3];
                if (++swaps == 1 || swaps % 300 == 0)
                    Log.i(Kernel.TAG, "GLES_PRESENT " + gl.renderer + " frame=" + image.getWidth() + "x" +
                            image.getHeight() + " viewport=" + width + "x" + height +
                            " swaps=" + swaps + " pixels=" + uploaded);
                if (visible != image && !cancelled) {
                    visible = image;
                    post(() -> {
                        if (worker == this && !cancelled && link != null && image == link.frame())
                            panel.show(image);
                    });
                }
            } catch (RuntimeException error) {
                cancelled = true;
                post(() -> fallback(this, error));
            }
        }
    }
}
