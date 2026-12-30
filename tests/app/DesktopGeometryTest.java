package com.pocketlinux.app;

import java.util.Arrays;

public final class DesktopGeometryTest {
    private static void check(int w, int h, int dpi, int expectedW, int expectedH) {
        int[] actual = DesktopGeometry.size(w, h, dpi);
        assert actual[0] == expectedW && actual[1] == expectedH : Arrays.toString(actual);
    }

    public static void main(String[] args) {
        check(2340, 1080, 192, 1170, 540);
        check(1080, 2340, 192, 540, 1170);
        check(1920, 1080, 96, 1920, 1080);
        check(1920, 1080, 120, 1536, 864);
        check(1280, 720, 288, 711, 400);
        check(0, 0, 96, 0, 0);
        check(800, 360, 192, 800, 360);
        assert Arrays.equals(DesktopGeometry.pixels(2340, 1080), new int[]{2340, 1080});
        assert Arrays.equals(DesktopGeometry.pixels(5120, 2880), new int[]{4096, 2304});
        assert DesktopGeometry.plasmaScale(2340, 1080, 192) == 240;
        assert DesktopGeometry.plasmaScale(1080, 2340, 168) == 210;
        assert DesktopGeometry.plasmaScale(1280, 720, 192) == 216;
        assert DesktopGeometry.plasmaScale(800, 360, 192) == 120;
        int[] phone = DesktopGeometry.size(2340, 1080, 192);
        System.out.println("DesktopGeometryTest PASS bytes per full frame " +
                (2340*1080*4) + " -> " + (phone[0]*phone[1]*4));
    }
}
