package com.pocketlinux.app;

/** One lifetime for a host process, its Link and their queued callbacks. */
final class SessionRun {
    private volatile boolean closed;

    void close() {
        closed = true;
    }

    boolean active() {
        return !closed;
    }

    /** Test at dispatch time because a replacement can start while this is queued. */
    Runnable guard(Runnable callback) {
        return () -> {
            if (active()) callback.run();
        };
    }
}
