package com.pocketlinux.app;

import java.io.IOException;
import java.util.Locale;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/** Locations and file formats shared by the Debian installer and the APK updater. */
final class Releases {
    static final String XFCE_ID = "com.pocketlinux.app.xfce";
    static final String PLASMA_ID = "com.pocketlinux.app.plasma";

    static String profile(String id) {
        if (PLASMA_ID.equals(id)) return "plasma";
        if (XFCE_ID.equals(id)) return "xfce";
        return null;
    }

    static final String XFCE_ARCHIVE = "debian13-arm64-xfce.tar.zst";
    static final String REPO = "GHDD02/PocketLinux";
    static final String PROJECT = "https://github.com/" + REPO;
    static final String LATEST = PROJECT + "/releases/latest";
    static final String DOWNLOAD = LATEST + "/download/";
    private static final String VERSION = "(\\d+(?:\\.\\d+)*)";
    private static final Pattern TAG = Pattern.compile(Pattern.quote(PROJECT) + "/releases/tag/v" + VERSION);
    private static final Pattern HEADING = Pattern.compile("## v?" + VERSION + "(?:\\s.*)?");
    private static final Pattern CHECKSUM = Pattern.compile("([0-9a-fA-F]{64})[ \\t]+\\*?PocketLinux\\.apk");

    private Releases() { }

    static String versionAt(String location) {
        if (location == null) return null;
        Matcher tag = TAG.matcher(location);
        return tag.matches() ? tag.group(1) : null;
    }

    static String apk(String version) {
        return PROJECT + "/releases/download/v" + version + "/PocketLinux.apk";
    }

    static String apkChecksum(String contents) throws IOException {
        Matcher m = CHECKSUM.matcher(contents.trim());
        if (!m.matches()) throw new IOException("Invalid PocketLinux.apk.sha256");
        return m.group(1).toLowerCase(Locale.ROOT);
    }

    static void validateImage(String suite, String arch, String name, long size, String sha) throws IOException {
        if (!"trixie".equals(suite) || !"arm64".equals(arch)
                || !("debian13-arm64-labwc.tar.zst".equals(name) || XFCE_ARCHIVE.equals(name))
                || size <= 0 || !sha.matches("[0-9a-f]{64}"))
            throw new IOException("Invalid Debian 13 ARM64 manifest");
    }

    static String changes(String log, String current) {
        StringBuilder text = new StringBuilder();
        boolean include = false;
        for (String line : log.split("\n")) {
            if (line.startsWith("## ")) {
                Matcher heading = HEADING.matcher(line.trim());
                include = heading.matches() && newer(heading.group(1), current);
            }
            if (include) text.append(line).append('\n');
        }
        return text.toString();
    }

    static boolean newer(String a, String b) {
        String[] x = a.split("\\."), y = b.split("\\.");
        for (int i = 0; i < Math.max(x.length, y.length); i++) {
            int d = Integer.compare(number(x, i), number(y, i));
            if (d != 0) return d > 0;
        }
        return false;
    }

    private static int number(String[] parts, int i) {
        try {
            return i < parts.length ? Integer.parseInt(parts[i]) : 0;
        } catch (NumberFormatException e) {
            return 0;
        }
    }
}
