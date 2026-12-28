package com.pocketlinux.app;

/** Exercise the app's actual protocol parser without starting an Android socket. */
public final class LinkTest implements Link.Listener {
    int shell, mic;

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
        System.out.println("LinkTest PASS");
    }
}
