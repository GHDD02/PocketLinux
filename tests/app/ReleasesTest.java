package com.pocketlinux.app;

import java.io.IOException;

public final class ReleasesTest {
    private static void invalidImage(String suite, String arch, String name, long size, String sha) {
        try {
            Releases.validateImage(suite, arch, name, size, sha);
            throw new AssertionError("Invalid manifest accepted");
        } catch (IOException expected) {
            // Expected to fail before downloading or extracting anything.
        }
    }

    public static void main(String[] args) throws IOException {
        String project = "https://github.com/GHDD02/PocketLinux";
        assert Releases.DOWNLOAD.equals(project + "/releases/latest/download/");
        assert Releases.apk("0.4.0").equals(project + "/releases/download/v0.4.0/PocketLinux.apk");
        assert "0.4.0".equals(Releases.versionAt(project + "/releases/tag/v0.4.0"));
        assert Releases.versionAt(project + "/releases/tag/v0.4.0-rc") == null;
        assert Releases.versionAt("https://github.com/other/project/releases/tag/v9.9.9") == null;
        assert Releases.versionAt(null) == null;
        assert Releases.newer("0.10.0", "0.9.1");
        assert !Releases.newer("0.4", "0.4.0");
        String notes = "## v0.4.0 — Stage 4\nnew\n## v0.3.0 — Stage 3\nold\n";
        assert Releases.changes(notes, "0.3.0").equals("## v0.4.0 — Stage 4\nnew\n");

        String hash = "ab".repeat(32);
        assert Releases.apkChecksum(hash + "  PocketLinux.apk\n").equals(hash);
        for (String line : new String[]{hash, hash + "  Another.apk", "abc  PocketLinux.apk",
                hash + "  PocketLinux.apk\n" + hash + "  PocketLinux.apk"}) {
            try {
                Releases.apkChecksum(line);
                throw new AssertionError("Invalid checksum accepted");
            } catch (IOException expected) { }
        }
        String image = "debian13-arm64-labwc.tar.zst";
        Releases.validateImage("trixie", "arm64", image, 230678008, hash);
        Releases.validateImage("trixie", "arm64", Releases.XFCE_ARCHIVE, 916266446, hash);
        invalidImage("trixie", "arm64", "../" + Releases.XFCE_ARCHIVE, 1, hash);
        invalidImage("trixie", "amd64", Releases.XFCE_ARCHIVE, 1, hash);
        invalidImage("bookworm", "arm64", image, 1, hash);
        invalidImage("trixie", "amd64", image, 1, hash);
        invalidImage("trixie", "arm64", "../" + image, 1, hash);
        invalidImage("trixie", "arm64", image, -1, hash);
        invalidImage("trixie", "arm64", image, 1, "invalid");
        System.out.println("ReleasesTest PASS");
    }
}
