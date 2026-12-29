package com.pocketlinux.app;

import java.io.DataInputStream;
import java.io.File;
import java.io.IOException;
import java.nio.file.FileVisitResult;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.NoSuchFileException;
import java.nio.file.Path;
import java.nio.file.SimpleFileVisitor;
import java.nio.file.attribute.BasicFileAttributes;

/** A root switch on one filesystem. Only rootfs.retired is safe to discard. */
final class Rootfs {
    final File live, staging;
    private final File old, retired;

    private final boolean x86Test;

    Rootfs(File files) {
        this(files, false);
    }

    Rootfs(File files, boolean x86Test) {
        this.x86Test = x86Test;
        live = new File(files, "rootfs");
        staging = new File(files, "rootfs.importing");
        old = new File(files, "rootfs.old");
        retired = new File(files, "rootfs.retired");
    }

    private static boolean usable(File root) {
        return Files.isDirectory(root.toPath(), LinkOption.NOFOLLOW_LINKS)
                && (new File(root, "lib/ld-linux-aarch64.so.1").isFile()
                || new File(root, "usr/lib/aarch64-linux-gnu/ld-linux-aarch64.so.1").isFile()
                || new File(root, "bin/sh").isFile());
    }

    boolean pending() {
        return !Files.notExists(old.toPath(), LinkOption.NOFOLLOW_LINKS);
    }

    boolean installed() {
        return !pending() && usable(live);
    }

    // The host runs /bin/sh /usr/local/bin/pocketlinux-session. A random archive
    // containing bin/sh is not enough reason to replace an existing desktop.
    private File required(String path) throws IOException {
        File file = new File(staging, path).getCanonicalFile();
        if (!file.toPath().startsWith(staging.getCanonicalFile().toPath()) || !file.isFile() || file.length() == 0)
            throw new IOException("Missing " + path);
        return file;
    }

    private void validateStaging() throws IOException {
        if (!Files.isDirectory(staging.toPath(), LinkOption.NOFOLLOW_LINKS))
            throw new IOException("Invalid " + staging);
        required("usr/local/bin/pocketlinux-session");
        required(x86Test ? "usr/lib/x86_64-linux-gnu/ld-linux-x86-64.so.2" : "lib/ld-linux-aarch64.so.1");
        byte[] header = new byte[20];
        try (DataInputStream in = new DataInputStream(Files.newInputStream(required("bin/sh").toPath()))) {
            in.readFully(header);
        }
        // ELF64, little endian. Only the x86_64 emulator accepts EM_X86_64.
        if (header[0] != 0x7f || header[1] != 'E' || header[2] != 'L' || header[3] != 'F'
                || header[4] != 2 || header[5] != 1 || (header[18] & 255) != (x86Test ? 62 : 183) || header[19] != 0)
            throw new IOException("Wrong architecture for ELF /bin/sh");
    }

    synchronized void replace() throws IOException {
        recover();
        validateStaging();
        cleanRetired();
        if (stat(live) != null) move(live, old);
        try {
            move(staging, live);
        } catch (IOException e) {
            if (pending()) move(old, live);
            throw e;
        }
        recover();
    }

    /** Retry after either rename or any individual file move, before starting Debian. */
    synchronized void recover() throws IOException {
        BasicFileAttributes previous = stat(old);
        if (previous == null) return;
        if (!previous.isDirectory()) throw new IOException("Invalid " + old);
        if (stat(live) == null) {
            move(old, live);
            return;
        }
        if (!usable(live)) throw new IOException("Cannot recover into " + live);
        cleanRetired();
        for (String home : new String[]{"root", "home"}) {
            File source = new File(old, home);
            if (stat(source) != null) merge(source, new File(live, home));
        }
        // Never let a background cleanup target a later installation's recovery directory.
        move(old, retired);
    }

    // Treat symlinks, including dangling ones, as leaves on BOTH sides. An unreadable
    // entry must abort recovery, since mistaking it for a missing entry could lose data.
    private static BasicFileAttributes stat(File file) throws IOException {
        try {
            return Files.readAttributes(file.toPath(), BasicFileAttributes.class, LinkOption.NOFOLLOW_LINKS);
        } catch (NoSuchFileException missing) {
            return null;
        }
    }

    private static void move(File from, File to) throws IOException {
        if (stat(to) != null || !from.renameTo(to)) throw new IOException("Cannot move " + from + " to " + to);
    }

    private static void merge(File source, File target) throws IOException {
        BasicFileAttributes dest = stat(target);
        if (dest != null && dest.isDirectory() && stat(source).isDirectory()) {
            File[] entries = source.listFiles();
            if (entries == null) throw new IOException("Cannot read " + source);
            for (File entry : entries) merge(entry, new File(target, entry.getName()));
            Files.delete(source.toPath()); // fails if anything was missed
            return;
        }
        if (dest != null) {
            // Reserve names in the old directory too, regardless of iteration order.
            String base = target.getName() + ".plx-dist";
            if (base.getBytes(java.nio.charset.StandardCharsets.UTF_8).length > 240) base = ".plx-dist";
            for (int n = 0; ; n++) {
                String name = n == 0 ? base : base + "." + n;
                File backup = new File(target.getParentFile(), name);
                if (stat(backup) == null && stat(new File(source.getParentFile(), name)) == null) {
                    move(target, backup);
                    break;
                }
            }
        }
        move(source, target);
    }

    synchronized void cleanRetired() throws IOException {
        remove(retired);
    }

    void clearStaging() throws IOException {
        remove(staging);
    }

    private static void remove(File root) throws IOException {
        if (stat(root) == null) return;
        Files.walkFileTree(root.toPath(), new SimpleFileVisitor<Path>() {
            @Override public FileVisitResult visitFile(Path file, BasicFileAttributes attrs) throws IOException {
                Files.delete(file);
                return FileVisitResult.CONTINUE;
            }

            @Override public FileVisitResult postVisitDirectory(Path dir, IOException error) throws IOException {
                if (error != null) throw error;
                Files.delete(dir);
                return FileVisitResult.CONTINUE;
            }
        });
    }
}
