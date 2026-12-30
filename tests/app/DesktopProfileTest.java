package com.pocketlinux.app;

import java.io.ByteArrayInputStream;
import java.io.IOException;
import java.nio.file.Files;

public final class DesktopProfileTest {
    public static void main(String[] args) throws Exception {
        var root = Files.createTempDirectory("profile");
        var custom = Files.createDirectories(root.resolve("root/.config/labwc")).resolve("autostart");
        Files.writeString(custom, "personal");
        var bindings = Files.writeString(custom.resolveSibling("rc.xml"), "user settings");
        DesktopProfile.Source assets = file -> new ByteArrayInputStream(file.getBytes());
        DesktopProfile.install(root, assets, 1);
        var ui = root.resolve("run/pocket/desktop");
        assert Files.isExecutable(ui.resolve("swaybg"));
        assert Files.isExecutable(ui.resolve("labwc/autostart"));
        assert Files.readString(ui.resolve("labwc/rc.xml")).equals("desktop/labwc/rc.xml");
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
        assert Files.readString(bindings).equals("user settings");
        assert !Files.isSymbolicLink(ui.resolve("labwc/autostart"));
        var unsafe = Files.createTempDirectory("profile-link");
        Files.createSymbolicLink(unsafe.resolve("run"), root);
        try {
            DesktopProfile.install(unsafe, assets, 1);
            throw new AssertionError("followed symlink");
        } catch (IOException expected) {
            assert Files.notExists(root.resolve("pocket"));
        }
        var xfce = Files.createTempDirectory("xfce");
        DesktopProfile.installXfce(xfce, assets);
        var config = xfce.resolve("root/.config/xfce4");
        assert Files.readString(config.resolve("helpers.rc")).equals("xfce/helpers.rc");
        assert Files.isRegularFile(xfce.resolve("root/.local/share/xfce4/helpers/netsurf.desktop"));
        var background = config.resolve("xfconf/xfce-perchannel-xml/xfce4-desktop.xml");
        Files.writeString(background, "personal");
        var browser = config.resolve("helpers.rc");
        Files.writeString(browser, "WebBrowser=netsurf\n");
        var ready = xfce.resolve("run/pocket/xfce/session-ready");
        Files.createFile(ready);
        DesktopProfile.installXfce(xfce, file -> {throw new AssertionError("overwriting preferences");});
        assert Files.readString(background).equals("personal");
        assert Files.readString(browser).equals("WebBrowser=netsurf\n");
        assert Files.notExists(ready);
        assert Files.isRegularFile(ready.resolveSibling("check-session"));
        assert Files.isRegularFile(xfce.resolve("root/.config/autostart/xfce-ready.desktop"));
        assert Files.notExists(xfce.resolve("run/pocket/desktop"));
        assert Files.isExecutable(xfce.resolve("run/pocket/xfce/swaybg"));
        var writer = xfce.resolve("usr/local/bin/libreoffice");
        assert Files.isExecutable(writer);
        Files.writeString(writer, "user launcher");
        DesktopProfile.installXfce(xfce, assets);
        assert Files.readString(writer).equals("user launcher");
        assert Files.isRegularFile(xfce.resolve("root/.config/autostart/xfce-wallpaper.desktop"));
        assert Releases.profile(Releases.PLASMA_ID).equals("plasma");
        assert Releases.profile(Releases.XFCE_ID).equals("xfce");
        assert Releases.profile("com.pocketlinux.app") == null;
        var plasma = Files.createTempDirectory("plasma");
        var firefoxDir = Files.createDirectories(plasma.resolve("usr/lib/firefox-esr/browser"));
        Files.createSymbolicLink(firefoxDir.resolve("defaults"), java.nio.file.Path.of("../../../share/firefox-esr/browser/defaults"));
        DesktopProfile.installPlasma(plasma, assets);
        assert Files.readString(plasma.resolve("etc/firefox-esr/pocketlinux.js")).equals("plasma/pocketlinux.js");
        var runtime = plasma.resolve("run/pocket/plasma");
        var prefs = plasma.resolve("root/.config/kdeglobals");
        assert Files.readString(prefs).equals("plasma/kdeglobals");
        assert Files.readString(runtime.resolve("session")).equals("plasma/session");
        assert Files.notExists(plasma.resolve("usr/local/bin/pocket-gpu"));
        DesktopProfile.installPlasma(plasma, assets, true);
        assert Files.isExecutable(plasma.resolve("usr/local/bin/pocket-gpu"));
        Files.writeString(prefs, "personal");
        Files.createFile(runtime.resolve("session-ready"));
        Files.writeString(runtime.resolve("workspace"), "old");
        DesktopProfile.installPlasma(plasma, assets);
        assert Files.readString(prefs).equals("personal");
        assert Files.readString(runtime.resolve("input.py")).equals("plasma/input.py");
        assert Files.readString(runtime.resolve("video.py")).equals("plasma/video.py");
        assert Files.isExecutable(plasma.resolve("root/.local/share/kio/servicemenus/pocket-video.desktop"));
        assert Files.readString(runtime.resolve("workspace")).equals("plasma/workspace");
        assert Files.notExists(runtime.resolve("session-ready"));
        assert Files.notExists(plasma.resolve("root/.config/xfce4"));
        System.out.println("DesktopProfileTest PASS");
    }
}
