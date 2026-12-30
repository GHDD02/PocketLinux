package com.pocketlinux.app;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Path;
import java.util.zip.ZipFile;

/** Exercise the app downloader with the descriptor from the public, digest-pinned APK. */
public final class FetchRelease {
    public static void main(String[] args) throws IOException {
        Path output = Path.of(args[0]);
        String profile = args.length == 3 ? args[2] : "xfce";
        String name = switch (profile) {
            case "xfce" -> "Xfce";
            case "plasma" -> "Plasma";
            default -> throw new IllegalArgumentException("Unexpected profile");
        };
        String archive = "debian13-arm64-" + profile + ".tar.zst";
        try (ZipFile apk = new ZipFile(output.resolve("PocketLinux-" + name + "-arm64.apk").toFile())) {
            String[] lines = new String(apk.getInputStream(apk.getEntry("assets/" + profile + ".sha256")).readAllBytes(),
                    StandardCharsets.US_ASCII).split("\n");
            if (lines.length != 3 || !lines[2].equals(args[1] + "/" + archive))
                throw new IOException("Unexpected release URL");
            ImageDownload image = new ImageDownload(lines[2], Long.parseLong(lines[1]), lines[0]);
            image.fetch(output.resolve(archive).toFile(), (done, total, stage) -> {
                if (done == 0 || done == total) System.out.println(stage + " " + done + "/" + total);
            });
            System.out.println(profile.toUpperCase(java.util.Locale.ROOT) + "_PUBLIC_APK_IMAGE_PASS " + image.sha);
        }
    }
}
