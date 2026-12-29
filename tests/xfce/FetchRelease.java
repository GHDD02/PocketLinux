package com.pocketlinux.app;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Path;
import java.util.zip.ZipFile;

/** Exercise the app downloader with the descriptor from the public, digest-pinned APK. */
public final class FetchRelease {
    public static void main(String[] args) throws IOException {
        Path output = Path.of(args[0]);
        try (ZipFile apk = new ZipFile(output.resolve("PocketLinux-Xfce-arm64.apk").toFile())) {
            String[] lines = new String(apk.getInputStream(apk.getEntry("assets/xfce.sha256")).readAllBytes(),
                    StandardCharsets.US_ASCII).split("\n");
            if (lines.length != 3 || !lines[2].equals(args[1] + "/" + Releases.XFCE_ARCHIVE))
                throw new IOException("Unexpected release URL");
            ImageDownload image = new ImageDownload(lines[2], Long.parseLong(lines[1]), lines[0]);
            image.fetch(output.resolve(Releases.XFCE_ARCHIVE).toFile(), (done, total, stage) -> {
                if (done == 0 || done == total) System.out.println(stage + " " + done + "/" + total);
            });
            System.out.println("XFCE_PUBLIC_APK_IMAGE_PASS " + image.sha);
        }
    }
}
