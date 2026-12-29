package com.pocketlinux.app;

import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;

/** Exercise the real Android install path inside test_debian13.sh's disposable directory. */
public final class InstallImage {
    public static void main(String[] args) throws IOException {
        Path files = Path.of(args[0]);
        Rootfs fs = new Rootfs(files.toFile());
        Path live = Files.createDirectory(fs.live.toPath());
        Path profile = Files.createDirectory(live.resolve("root")).resolve(".profile");
        Path saved = Files.createDirectories(live.resolve("home/user/Downloads")).resolve("saved");
        Files.writeString(profile, "personal profile");
        Files.writeString(saved, "personal download");
        boolean conflict = Files.exists(fs.staging.toPath().resolve("root/.profile"));
        fs.replace();
        fs.cleanRetired();
        assert fs.installed();
        assert Files.readString(profile).equals("personal profile");
        assert Files.readString(saved).equals("personal download");
        if (conflict) assert Files.isRegularFile(live.resolve("root/.profile.plx-dist"));
        if (args.length > 1) {
            Path assets = Path.of(args[1]);
            DesktopProfile.Source source = file -> Files.newInputStream(assets.resolve(Path.of(file).getFileName()));
            if (args.length > 2 && args[2].equals("plasma")) DesktopProfile.installPlasma(live, source);
            else DesktopProfile.installXfce(live, source);
        }
        System.out.println("ARM64_ROOTFS_UPGRADE_PASS");
    }
}
