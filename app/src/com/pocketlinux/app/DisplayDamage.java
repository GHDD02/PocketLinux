package com.pocketlinux.app;

/** Accumulate changes to the shared image while a swap is in progress. */
final class DisplayDamage {
    private final int[] rects = new int[4 * 64];
    private int count;
    private boolean all;

    void full() {
        count = 0;
        all = true;
    }

    void add(int[] src, int size) {
        if (all) return;
        for (int i = 0; i < size; i += 4) {
            int x = src[i], y = src[i + 1], w = src[i + 2], h = src[i + 3];
            if (count >= 4 && rects[count - 4] == x && rects[count - 3] == y &&
                    rects[count - 2] == w && rects[count - 1] == h) continue;
            if (count == rects.length) {
                full();
                return;
            }
            System.arraycopy(src, i, rects, count, 4);
            count += 4;
        }
    }

    int drain(int width, int height, int[] dest) {
        int n = count;
        if (all) {
            dest[0] = dest[1] = 0;
            dest[2] = width;
            dest[3] = height;
            n = 4;
        } else {
            System.arraycopy(rects, 0, dest, 0, n);
        }
        count = 0;
        all = false;
        return n;
    }
}
