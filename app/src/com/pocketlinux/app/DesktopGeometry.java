package com.pocketlinux.app;

/** Labwc exposes logical pixels. PanelView scales the result once, including input. */
final class DesktopGeometry {
    // On Plasma the buffer is in physical pixels. KWin scales its own toolkit
    // and clients. Keep the aspect ratio even on displays beyond the host limit.
    static int[] pixels(int width, int height) {
        if (width <= 0 || height <= 0) return new int[] {0, 0};
        double fit = Math.min(1, 4096.0 / Math.max(width, height));
        return new int[] {(int)Math.round(width * fit), (int)Math.round(height * fit)};
    }

    // Wayland fractional scale is expressed in 120ths. Keep room for dialogs.
    static int plasmaScale(int width, int height, int dpi) {
        int fit = Math.min(Math.max(width, height) * 120 / 640, Math.min(width, height) * 120 / 400);
        return Math.max(120, Math.min(Math.round(dpi * 1.25f), fit));
    }

    static int[] size(int width, int height, int dpi) {
        if (width <= 0 || height <= 0) return new int[] {0, 0};
        // Keep usable space for dialogs and preserve the aspect ratio on rotation.
        float fit = Math.min(Math.max(width, height) / 640f, Math.min(width, height) / 400f);
        float zoom = Math.max(1f, Math.min(dpi / 96f, fit));
        return new int[] {Math.round(width / zoom), Math.round(height / zoom)};
    }
}
