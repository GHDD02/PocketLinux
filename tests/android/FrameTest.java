package com.pocketlinux.app;

import android.app.Activity;
import android.app.Instrumentation;
import android.graphics.Bitmap;
import android.os.Bundle;
import static android.opengl.GLES30.*;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.IntBuffer;
import java.util.Arrays;

/** Disposable AVD only. Compare equal 2340x1080 updates on the same display. */
public final class FrameTest extends Instrumentation {
    private static final int W = 2340, H = 1080;
    @Override public void onCreate(Bundle args) {
        super.onCreate(args);
        start();
    }

    private static void require(boolean ok) {
        if (!ok) throw new AssertionError("frame mismatch");
    }

    private String testDisplay() {
        int pitch = W + 13;
        IntBuffer src = ByteBuffer.allocateDirect(pitch * H * 4).order(ByteOrder.nativeOrder()).asIntBuffer();
        ByteBuffer out = ByteBuffer.allocateDirect(W * H * 4).order(ByteOrder.nativeOrder());
        int[] patches = {0, 0, 1, 1, 59, 62, 33, 5, W - 3, H - 11, 3, 11};
        for (int y = 0; y < H; ++y) {
            for (int x = 0; x < W; ++x) {
                int rgb = ((x & 1) << 23) | (((x ^ y) & 1) << 15) | (x * 7 + y * 3) & 255;
                src.put(y * pitch + x, rgb);
            }
        }
        try (ScreenGl screen = new ScreenGl()) {
            screen.open(null, W, H);
            for (int pass = 0; pass <= 1; ++pass) {
                if (pass == 1) {
                    for (int i = 0; i < patches.length; i += 4) {
                        for (int y = patches[i+1]; y < patches[i+1] + patches[i+3]; ++y)
                            for (int x = patches[i]; x < patches[i] + patches[i+2]; ++x)
                                src.put(y * pitch + x, 0xaafec952);
                    }
                }
                screen.upload(src.asReadOnlyBuffer(), pitch, W, H, patches, patches.length);
                screen.draw(H, 0, 0, W, H, true);
                glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, out);
                require(glGetError() == GL_NO_ERROR);
                for (int y = 0; y < H; ++y) {
                    for (int x = 0; x < W; ++x) {
                        int actual = out.getInt(((H - 1 - y) * W + x) * 4);
                        int rgb = src.get(y * pitch + x);
                        int expected = 0xff000000 | (rgb & 255) << 16 | (rgb & 0xff00) | ((rgb >>> 16) & 255);
                        if (actual != expected) throw new AssertionError("GL pixel mismatch " + x + "," + y);
                    }
                }
            }
            return " GLES_PIXELS_PASS " + screen.renderer;
        }
    }

    @Override public void onStart() {
        Bundle result = new Bundle();
        try {
            Bitmap dst = Bitmap.createBitmap(W, H, Bitmap.Config.ARGB_8888);
            dst.setHasAlpha(false);
            IntBuffer buf = ByteBuffer.allocateDirect(W * H * 4).order(ByteOrder.nativeOrder()).asIntBuffer();
            int[] tmp = new int[W * H];
            for (int i = 0; i < tmp.length; i++) tmp[i] = i * 0x112233;
            buf.put(tmp);
            require(FrameCopy.available);
            require(!FrameCopy.blit(dst, buf, W, 0, 0, W + 1, 1));
            require(!FrameCopy.blit(dst, buf, W + 1, 0, 0, W, H));
            dst.eraseColor(0xff777777);
            require(FrameCopy.blit(dst, buf, W, 7, 4, 33, 5));
            require(dst.getPixel(6, 4) == 0xff777777 && dst.getPixel(40, 4) == 0xff777777);
            require(dst.getPixel(39, 8) == (0xff000000 | tmp[8 * W + 39]));
            long[] old = new long[21], direct = new long[21];
            for (int i = 0; i < old.length; i++) {
                long t = System.nanoTime();
                for (int j = 0; j < H; j++) {
                    buf.position(j * W);
                    buf.get(tmp, j * W, W);
                }
                dst.setPixels(tmp, 0, W, 0, 0, W, H);
                long u = System.nanoTime();
                require(FrameCopy.blit(dst, buf, W, 0, 0, W, H));
                old[i] = u - t;
                direct[i] = System.nanoTime() - u;
            }
            dst.getPixels(tmp, 0, W, 0, 0, W, H);
            for (int i = 0; i < tmp.length; i++) require(tmp[i] == (0xff000000 | buf.get(i)));
            Arrays.sort(old);
            Arrays.sort(direct);
            result.putString("result", "FRAME_COPY_PASS median_us java=" + old[10]/1000 + " direct=" + direct[10]/1000 + testDisplay());
            finish(Activity.RESULT_OK, result);
        } catch (Throwable failure) {
            result.putString("error", failure.toString());
            finish(Activity.RESULT_CANCELED, result);
        }
    }
}
