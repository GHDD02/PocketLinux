package com.pocketlinux.app;

import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;

public final class RootfsTest {
    private static Path write(Path root, String file, String text) throws IOException {
        Path path = root.resolve(file);
        Files.createDirectories(path.getParent());
        return Files.writeString(path, text);
    }

    private static void expect(Path root, String file, String text) throws IOException {
        assert Files.readString(root.resolve(file)).equals(text) : file;
    }

    private static void image(Path root, String version) throws IOException {
        write(root, "usr/local/bin/pocketlinux-session", version);
        write(root, "lib/ld-linux-aarch64.so.1", "loader");
        byte[] elf = {127, 'E', 'L', 'F', 2, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 3, 0, (byte)183, 0};
        Files.createDirectories(root.resolve("bin"));
        Files.write(root.resolve("bin/dash"), elf);
        Files.createSymbolicLink(root.resolve("bin/sh"), Path.of("dash"));
    }

    public static void main(String[] args) throws IOException {
        Path files = Files.createTempDirectory("app");
        Rootfs fs = new Rootfs(files.toFile());
        Path live = fs.live.toPath(), stage = fs.staging.toPath(), old = files.resolve("rootfs.old");
        Path outside = write(files, "outside/keep", "phone").getParent();
        image(stage, "v1");
        fs.replace();
        assert fs.installed();
        write(live, "root/.config/foot/foot.ini", "mine");
        write(live, "root/.config/foot/foot.ini.plx-dist", "saved");
        write(live, "root/Downloads/note", "personal");
        write(live, "home/user/.profile", "profile");
        write(live, "home/other/file", "other");
        write(live, "etc/old.conf", "obsolete");
        Files.createSymbolicLink(live.resolve("root/link"), outside);
        Files.createSymbolicLink(live.resolve("home/user/dangling"), Path.of("/nonexistent"));
        Files.createSymbolicLink(live.resolve("etc/link"), outside);

        write(stage, "etc/invalid", "incomplete");
        try {
            fs.replace();
            throw new AssertionError("Invalid installation succeeded");
        } catch (IOException expected) {
            assert fs.installed();
            expect(live, "usr/local/bin/pocketlinux-session", "v1");
        }
        fs.clearStaging();
        image(stage, "wrong ABI");
        byte[] intel = Files.readAllBytes(stage.resolve("bin/dash"));
        intel[18] = 62;
        Files.write(stage.resolve("bin/dash"), intel);
        try {
            fs.replace();
            throw new AssertionError("Wrong architecture accepted");
        } catch (IOException expected) {
            assert fs.installed() && !fs.pending();
            expect(live, "root/Downloads/note", "personal");
        }
        fs.clearStaging();
        image(stage, "v2");
        write(stage, "root/.config/foot/foot.ini", "default");
        write(stage, "root/.config/foot/foot.ini.plx-dist.1", "another");
        write(stage, "root/.config/new", "default");
        write(stage, "root/link/file", "default");
        Files.createSymbolicLink(stage.resolve("root/Downloads"), outside);
        write(stage, "home/user/.profile", "default");
        write(stage, "home/user/dangling", "default");
        fs.replace();
        fs.cleanRetired();
        fs.recover();
        assert fs.installed() && !Files.exists(old);
        expect(live, "usr/local/bin/pocketlinux-session", "v2");
        expect(live, "root/.config/foot/foot.ini", "mine");
        expect(live, "root/.config/foot/foot.ini.plx-dist", "saved");
        expect(live, "root/.config/foot/foot.ini.plx-dist.1", "another");
        expect(live, "root/.config/foot/foot.ini.plx-dist.2", "default");
        expect(live, "root/.config/new", "default");
        expect(live, "root/Downloads/note", "personal");
        expect(live, "root/link.plx-dist/file", "default");
        expect(live, "home/user/.profile", "profile");
        expect(live, "home/user/.profile.plx-dist", "default");
        expect(live, "home/other/file", "other");
        assert Files.isSymbolicLink(live.resolve("home/user/dangling"));
        assert Files.isSymbolicLink(live.resolve("root/link"));
        assert !Files.exists(live.resolve("etc/old.conf"));
        expect(outside, "keep", "phone");
        assert !Files.exists(outside.resolve("note"));

        // Interrupted after the first rename. Roll back without consuming staging.
        image(stage, "v3");
        Files.move(live, old);
        assert fs.pending() && !fs.installed();
        fs.recover();
        expect(live, "usr/local/bin/pocketlinux-session", "v2");
        expect(stage, "usr/local/bin/pocketlinux-session", "v3");

        // Both trees present, but the new installation cannot be used. No deletion.
        Files.move(live, old);
        Files.createDirectory(live);
        try {
            fs.replace();
            throw new AssertionError("Unresolved migration overwritten");
        } catch (IOException expected) {
            expect(old, "root/Downloads/note", "personal");
            assert !fs.installed();
        }
        Files.delete(live);
        Files.move(stage, live);
        // Interrupted after moving one home, and after setting aside a conflicting file.
        Files.move(old.resolve("root"), live.resolve("root"));
        write(live, "home/user/.profile.plx-dist", "v3 default");
        fs.recover();
        fs.recover();
        expect(live, "usr/local/bin/pocketlinux-session", "v3");
        expect(live, "root/Downloads/note", "personal");
        expect(live, "home/user/.profile", "profile");
        expect(live, "home/user/.profile.plx-dist", "default");
        expect(live, "home/user/.profile.plx-dist.plx-dist", "v3 default");

        // Another install before background cleanup. Retired and pending are distinct.
        image(stage, "v4");
        fs.replace();
        fs.cleanRetired();
        expect(live, "usr/local/bin/pocketlinux-session", "v4");
        expect(live, "root/Downloads/note", "personal");
        Files.createSymbolicLink(stage, outside);
        fs.clearStaging();
        expect(outside, "keep", "phone");
        System.out.println("RootfsTest PASS");
    }
}
