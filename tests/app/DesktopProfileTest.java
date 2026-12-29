package com.pocketlinux.app;

import java.io.ByteArrayInputStream;
import java.io.IOException;
import java.nio.file.Files;

public final class DesktopProfileTest {
    public static void main(String[] args) throws Exception {
        var root = Files.createTempDirectory("profile");
        var custom = Files.createDirectories(root.resolve("root/.config/labwc")).resolve("autostart");
        Files.writeString(custom, "personal");
        DesktopProfile.Source assets = file -> new ByteArrayInputStream(file.getBytes());
        DesktopProfile.install(root, assets, 1);
        var ui = root.resolve("run/pocket/desktop");
        assert Files.isExecutable(ui.resolve("swaybg"));
        assert Files.isExecutable(ui.resolve("labwc/autostart"));
        DesktopProfile.install(root, file -> {throw new AssertionError("unnecessary copy");}, 1);
        try {
            DesktopProfile.install(root, file -> { throw new IOException("interrupted"); }, 2);
            throw new AssertionError("accepted incomplete profile");
        } catch (IOException expected) {
            assert Files.notExists(ui.resolve(".installed"));
        }
        DesktopProfile.install(root, assets, 2);
        Files.delete(ui.resolve("labwc/autostart"));
        Files.createSymbolicLink(ui.resolve("labwc/autostart"), custom);
        DesktopProfile.install(root, assets, 2);
        assert Files.readString(custom).equals("personal");
        assert !Files.isSymbolicLink(ui.resolve("labwc/autostart"));
        var unsafe = Files.createTempDirectory("profile-link");
        Files.createSymbolicLink(unsafe.resolve("run"), root);
        try {
            DesktopProfile.install(unsafe, assets, 1);
            throw new AssertionError("followed symlink");
        } catch (IOException expected) {
            assert Files.notExists(root.resolve("pocket"));
        }
        System.out.println("DesktopProfileTest PASS");
    }
}
