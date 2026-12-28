package com.pocketlinux.app;

/** Labwc exposes logical pixels. PanelView scales the result once, including input. */
final class DesktopGeometry {
    static int[] size(int width, int height, int dpi) {
        if (width <= 0 || height <= 0) return new int[] {0, 0};
        // Keep usable space for dialogs and preserve the aspect ratio on rotation.
        float fit = Math.min(Math.max(width, height) / 640f, Math.min(width, height) / 400f);
        float zoom = Math.max(1f, Math.min(dpi / 96f, fit));
        return new int[] {Math.round(width / zoom), Math.round(height / zoom)};
    }
}
