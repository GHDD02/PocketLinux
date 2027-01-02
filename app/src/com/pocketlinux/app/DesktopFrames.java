package com.pocketlinux.app;

import java.io.DataOutputStream;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.IntBuffer;
import java.util.zip.Deflater;

/** One lossless desktop stream. The display thread never compresses or writes to USB. */
final class DesktopFrames {
    static final int MAGIC = 0x504c5831; // PLX1
    static final int MAX_PIXELS = 4096 * 2160;
    private byte[] pixels = new byte[0], snapshot = new byte[0], compressed = new byte[0];
    private int width, height, left, top, right, bottom;
    private boolean closed;

    synchronized void close() {
        closed = true;
        notifyAll();
    }

    /** Borrow the Wayland mapping only for the duration of this call. */
    synchronized void offer(int w, int h, IntBuffer shared, int stride, int[] damage, int count) {
        if (closed) return;
        if (w < 1 || h < 1 || w > 4096 || h > 4096 || w*h > MAX_PIXELS ||
                stride < w || (long) stride * (h-1) + w > shared.capacity()) {
            close();
            return;
        }
        if (width != w || height != h) {
            width = w;
            height = h;
            pixels = new byte[w*h*4];
            count = 0;
        }
        IntBuffer src = shared.duplicate();
        IntBuffer dst = ByteBuffer.wrap(pixels).order(ByteOrder.LITTLE_ENDIAN).asIntBuffer();
        for (int i = 0; i < Math.max(1, count)*4; i += 4) {
            int x = count == 0 ? 0 : damage[i], y = count == 0 ? 0 : damage[i+1];
            int rw = count == 0 ? w : damage[i+2], rh = count == 0 ? h : damage[i+3];
            if (rw <= 0 || rh <= 0 || x < 0 || x > w-rw || y < 0 || y > h-rh) continue;
            if (rw == stride && rw == w) {
                src.limit((y+rh)*stride).position(y*stride);
                dst.position(y*w);
                dst.put(src);
            } else {
                for (int row = y; row < y+rh; row++) {
                    int start = row*stride+x;
                    src.limit(start+rw).position(start);
                    dst.position(row*w+x);
                    dst.put(src);
                }
            }
            if (right == 0 || count == 0) {
                left = x; top = y; right = x+rw; bottom = y+rh;
            } else {
                left = Math.min(left,x); top = Math.min(top,y);
                right = Math.max(right,x+rw); bottom = Math.max(bottom,y+rh);
            }
        }
        notifyAll();
    }

    void writeTo(DataOutputStream out) throws IOException, InterruptedException {
        Deflater codec = new Deflater(Deflater.BEST_SPEED);
        try {
            for (;;) {
                int w, h, x, y, rw, rh, len;
                synchronized (this) {
                    if (right == 0 && !closed) wait(1000);
                    if (closed) return;
                    w = width; h = height;
                    x = left; y = top; rw = right-left; rh = bottom-top;
                    if (right == 0) w = h = x = y = rw = rh = 0; // keepalive
                    len = rw*rh*4;
                    if (snapshot.length < len) snapshot = new byte[len];
                    for (int i = 0; i < rh; i++)
                        System.arraycopy(pixels, ((y+i)*w+x)*4, snapshot, i*rw*4, rw*4);
                    right = 0;
                }
                int n = 0;
                if (len != 0) {
                    codec.reset();
                    codec.setInput(snapshot, 0, len);
                    codec.finish();
                    if (compressed.length < len+len/100+128) compressed = new byte[len+len/100+128];
                    while (!codec.finished()) {
                        int written = codec.deflate(compressed, n, compressed.length-n);
                        if (written == 0) throw new IOException("frame compression failed");
                        n += written;
                    }
                }
                out.writeInt(MAGIC);
                out.writeInt(w); out.writeInt(h);
                out.writeInt(x); out.writeInt(y); out.writeInt(rw); out.writeInt(rh);
                out.writeInt(n);
                out.write(compressed, 0, n);
                out.flush();
            }
        } finally {
            codec.end();
        }
    }
}
