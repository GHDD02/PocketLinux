package com.pocketlinux.app;

import android.app.Activity;
import android.app.Instrumentation;
import android.graphics.Bitmap;
import android.os.Bundle;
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
            result.putString("result", "FRAME_COPY_PASS median_us java=" + old[10]/1000 + " direct=" + direct[10]/1000);
            finish(Activity.RESULT_OK, result);
        } catch (Throwable failure) {
            result.putString("error", failure.toString());
            finish(Activity.RESULT_CANCELED, result);
        }
    }
}
