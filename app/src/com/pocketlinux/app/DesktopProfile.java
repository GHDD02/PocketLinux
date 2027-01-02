package com.pocketlinux.app;

import java.io.IOException;
import java.io.InputStream;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;

/** Optional session defaults for the existing Debian image. Never edit user configuration. */
final class DesktopProfile {
    interface Source {
        InputStream open(String name) throws IOException;
    }

    private static final String[] ASSETS = {
            "horizon.png", "launcher", "browser", "swaybg", "swaybg-copyright", "waybar/config.jsonc",
            "waybar/config-ru.jsonc", "waybar/style.css", "labwc/autostart", "labwc/rc.xml"
    };

    private static Path directory(Path parent, String name) throws IOException {
        Path path = parent.resolve(name);
        if (Files.notExists(path, LinkOption.NOFOLLOW_LINKS)) Files.createDirectory(path);
        if (!Files.isDirectory(path, LinkOption.NOFOLLOW_LINKS))
            throw new IOException("unexpected desktop path " + name);
        return path;
    }

    /** The APK owns the adapter. Plasma owns the user's settings and layout. */
    static void installPlasma(Path root, Source source) throws IOException {
        installPlasma(root, source, false);
    }

    static void installPlasma(Path root, Source source, boolean virgl) throws IOException {
        Path config = directory(directory(root, "root"), ".config");
        Path runtime = directory(directory(directory(root, "run"), "pocket"), "plasma");
        Files.deleteIfExists(runtime.resolve("session-ready"));
        for (String name : new String[]{"session", "workspace", "check-session", "layout.js", "scale.py", "input.py", "video.py", "draw.py"}) {
            Path tmp = Files.createTempFile(runtime, ".plasma-", null);
            try (InputStream in = source.open("plasma/" + name)) {
                Files.copy(in, tmp, StandardCopyOption.REPLACE_EXISTING);
                Files.move(tmp, runtime.resolve(name), StandardCopyOption.ATOMIC_MOVE);
            } finally {
                Files.deleteIfExists(tmp);
            }
        }
        Source profile = name -> source.open("plasma/" + name);
        Path local = directory(directory(root, "root"), ".local");
        Path menus = directory(directory(directory(local, "share"), "kio"), "servicemenus");
        seedExecutable(menus, "pocket-video.desktop", profile);
        seed(runtime, "solstice.png", profile);
        for (String name : new String[]{"kdeglobals", "kwinrc", "baloofilerc", "kscreenlockerrc"})
            seed(config, name, profile);
        seed(directory(config, "gtk-3.0"), "settings.ini", profile);
        Path usr = directory(root, "usr");
        if (virgl) seedExecutable(directory(directory(usr, "local"), "bin"), "pocket-gpu", profile);
        // Debian's browser/defaults/syspref points here. Never follow a guest symlink on Android.
        seed(directory(directory(root, "etc"), "firefox-esr"), "pocketlinux.js", profile);
        seedExecutable(directory(directory(usr, "local"), "bin"), "libreoffice", profile);
    }

    /** Seed only missing preferences. The panel, menus and desktop come from Xfce. */
    static void installXfce(Path root, Source assets) throws IOException {
        Source source = name -> assets.open("xfce/" + name);
        Path home = directory(root, "root");
        Path config = directory(directory(home, ".config"), "xfce4");
        Path xfconf = directory(directory(config, "xfconf"), "xfce-perchannel-xml");
        Path share = directory(directory(home, ".local"), "share");
        Path helpers = directory(directory(share, "xfce4"), "helpers");
        seed(helpers, "netsurf.desktop", source);
        seed(config, "helpers.rc", source);
        seed(xfconf, "xfce4-desktop.xml", source);
        Path runtime = directory(directory(directory(root, "run"), "pocket"), "xfce");
        seedExecutable(runtime, "swaybg", source);
        Path local = directory(directory(root, "usr"), "local");
        seedExecutable(directory(local, "bin"), "libreoffice", source);
        seed(runtime, "background", source);
        Files.deleteIfExists(runtime.resolve("session-ready"));
        seed(runtime, "check-session", source);
        seed(directory(config.getParent(), "autostart"), "xfce-ready.desktop", source);
        seed(directory(directory(home, ".config"), "autostart"), "xfce-wallpaper.desktop", source);
    }

    private static void seedExecutable(Path dir, String name, Source source) throws IOException {
        Path dest = dir.resolve(name);
        if (!Files.notExists(dest, LinkOption.NOFOLLOW_LINKS)) return;
        Path tmp = Files.createTempFile(dir, ".desktop-", null);
        try (InputStream in = source.open(name)) {
            Files.copy(in, tmp, StandardCopyOption.REPLACE_EXISTING);
            if (!tmp.toFile().setExecutable(true, true))
                throw new IOException("could not prepare " + name);
            Files.move(tmp, dest);
        } finally {
            Files.deleteIfExists(tmp);
        }
    }

    private static void seed(Path dir, String name, Source source) throws IOException {
        Path dest = dir.resolve(name);
        if (!Files.notExists(dest, LinkOption.NOFOLLOW_LINKS)) return;
        try (InputStream in = source.open(name)) {
            Files.copy(in, dest);
        }
    }

    static void install(Path root, Source source, long version) throws IOException {
        Path ui = directory(directory(directory(root, "run"), "pocket"), "desktop");
        directory(ui, "labwc");
        directory(ui, "waybar");
        Path stamp = ui.resolve(".installed");
        boolean current = Files.isRegularFile(stamp, LinkOption.NOFOLLOW_LINKS)
                && Files.size(stamp) == 8;
        if (current) {
            try (java.io.DataInputStream in = new java.io.DataInputStream(Files.newInputStream(stamp))) {
                current = in.readLong() == version;
            }
        }
        for (String file : ASSETS) {
            if (!Files.isRegularFile(ui.resolve(file), LinkOption.NOFOLLOW_LINKS)) current = false;
        }
        if (current && Files.isExecutable(ui.resolve("swaybg")) &&
                Files.isExecutable(ui.resolve("labwc/autostart"))) return;
        Files.deleteIfExists(stamp);
        for (String file : ASSETS) {
            Path tmp = Files.createTempFile(ui, ".new", null);
            try (InputStream in = source.open("desktop/" + file)) {
                Files.copy(in, tmp, StandardCopyOption.REPLACE_EXISTING);
                if ((file.equals("swaybg") || file.equals("labwc/autostart")) &&
                        !tmp.toFile().setExecutable(true, true))
                    throw new IOException("could not set desktop permissions");
                Files.move(tmp, ui.resolve(file), StandardCopyOption.ATOMIC_MOVE);
            } finally {
                Files.deleteIfExists(tmp);
            }
        }
        try (java.io.DataOutputStream out = new java.io.DataOutputStream(Files.newOutputStream(stamp,
                java.nio.file.StandardOpenOption.CREATE_NEW))) {
            out.writeLong(version);
        }
    }
}
