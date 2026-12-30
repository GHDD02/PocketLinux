package com.pocketlinux.app;

/** Exercise the app's actual protocol parser without starting an Android socket. */
public final class LinkTest implements Link.Listener {
    int shell, mic;
    boolean editor;
    @Override public void onEditor(boolean enabled) { editor = enabled; }

    @Override public void onShell() { shell++; }
    @Override public void onRecording() { mic++; }

    public static void main(String[] args) {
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
