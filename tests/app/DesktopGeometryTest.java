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
        int[] phone = DesktopGeometry.size(2340, 1080, 192);
        System.out.println("DesktopGeometryTest PASS bytes per full frame " +
                (2340*1080*4) + " -> " + (phone[0]*phone[1]*4));
    }
}
