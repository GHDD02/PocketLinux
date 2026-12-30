package com.pocketlinux.app;

import java.util.Locale;

final class DisplayDriver {
    private DisplayDriver() { }

    // Android may expose ES 3 through CPU rasterization. ANGLE itself can use
    // real hardware, so check the backend instead of rejecting the translator.
    static boolean software(String name) {
        if (name == null || name.trim().isEmpty()) return true;
        String id = name.toLowerCase(Locale.ROOT);
        return id.contains("swiftshader") || id.contains("llvmpipe") || id.contains("softpipe")
                || id.contains("lavapipe") || id.contains("software rasterizer");
    }
}
