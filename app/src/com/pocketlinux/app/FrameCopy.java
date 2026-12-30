package com.pocketlinux.app;

import android.graphics.Bitmap;
import java.nio.IntBuffer;

/** A missing native copy helper must not prevent an existing desktop from starting. */
final class FrameCopy {
    static final boolean available = load();

    private static boolean load() {
        try {
            System.loadLibrary("plxframe");
            return true;
        } catch (UnsatisfiedLinkError unavailable) {
            return false;
        }
    }

    static native boolean blit(Bitmap bitmap, IntBuffer shared, int stride, int x, int y, int w, int h);
}
