package com.pocketlinux.app;

/** Exercise the app's actual protocol parser without starting an Android socket. */
public final class LinkTest implements Link.Listener {
    int shell, mic;
    boolean editor;
    @Override public void onEditor(boolean enabled) { editor = enabled; }

    @Override public void onShell() { shell++; }
    @Override public void onRecording() { mic++; }

    public static void main(String[] args) {
        int[] regions = new int[128];
        assert Link.parseDamage("d 0 0 4096 1", regions) == 4;
        assert Link.parseDamage("d 2 3 4 5 6 7 8 9", regions) == 8;
        assert regions[0] == 2 && regions[4] == 6 && regions[7] == 9;
        assert Link.parseDamage("d" + " 0 0 1 1".repeat(32), regions) == 128;
        assert Link.parseDamage("d" + " 0 0 1 1".repeat(33), regions) == 0;
        for (String invalid : new String[]{"d -1 0 1 1", "d 0 1 2", "d 0 1 2 4294967296", "d  1 2 3 4"})
            assert Link.parseDamage(invalid, regions) == 0;
        for (String driver : new String[]{null, "", "SwiftShader", "ANGLE (Google SwiftShader Device)",
                "llvmpipe (LLVM 17)", "softpipe", "Mesa Lavapipe", "Software Rasterizer"})
            assert DisplayDriver.software(driver);
        for (String driver : new String[]{"Adreno (TM) 740", "Mali-G715", "ANGLE (Qualcomm, Adreno)", "Xclipse 940"})
            assert !DisplayDriver.software(driver);
        DisplayDamage pending = new DisplayDamage();
        int[] out = new int[256];
        pending.add(new int[]{3, 5, 1, 2, 3, 5, 1, 2}, 8);
        pending.add(new int[]{14, 11, 7, 9}, 4);
        assert pending.drain(1000, 500, out) == 8 && out[4] == 14 && out[7] == 9;
        assert pending.drain(1000, 500, out) == 0;
        for (int i = 0; i < 80; i++) pending.add(new int[]{i, 1, 1, 1}, 4);
        assert pending.drain(1000, 500, out) == 4 && out[2] == 1000 && out[3] == 500;
        LinkTest listener = new LinkTest();
        Link link = new Link("unused", 0, 2340, 1080, listener, new SessionRun());
        link.take("h");
        link.checkContent(new int[]{0, 0xFF000000}, 2);
        assert listener.shell == 0 : "empty frame reported as visible";
        link.checkContent(new int[]{0, 0xFF1B1F27, 0xFF238636}, 3);
        link.take("h");
        link.take("a");
        link.take("j 1");
        assert listener.editor;
        link.take("j 0");
        assert !listener.editor;
        assert listener.shell == 1 : "host readiness message lost";
        assert listener.mic == 1 : "recording request lost";
        link.close();
        link.take("a");
        assert listener.mic == 1;
        Link other = new Link("unused", 0, 2340, 1080, listener, new SessionRun());
        other.checkContent(new int[]{0, 0xFF238636}, 2);
        assert listener.shell == 1;
        other.take("h");
        assert listener.shell == 2 : "first image preceded the ready signal";
        other.close();
        Link xfce = new Link("unused", 0, 2340, 1080, listener, new SessionRun());
        xfce.requireSession();
        xfce.take("h");
        int[] frame = new int[2340 * 1080];
        frame[frame.length - 1] = 0xff008800;
        xfce.checkContent(frame, frame.length);
        assert listener.shell == 2 : "one pixel was mistaken for a usable Xfce session";
        xfce.confirmSession();
        xfce.confirmSession();
        assert listener.shell == 3;
        xfce.close();
        Link closed = new Link("unused", 0, 20, 20, listener, new SessionRun());
        closed.requireSession();
        closed.take("h");
        closed.checkContent(new int[]{0, 1}, 2);
        closed.close();
        closed.confirmSession();
        assert listener.shell == 3;
        System.out.println("LinkTest PASS");
    }
}
