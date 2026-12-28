package com.pocketlinux.app;

/** Android requires each pending foreground service launch to reach startForeground. */
final class ForegroundRequests {
    private int pending;
    private boolean stopWhenReady;

    synchronized void requested() {
        pending++;
        stopWhenReady = false;
    }

    synchronized boolean stopNow() {
        stopWhenReady = true;
        return pending == 0;
    }

    /** Returns true when the last outstanding start can be followed by a stop. */
    synchronized boolean promoted() {
        if (pending > 0) pending--;
        return pending == 0 && stopWhenReady;
    }
}
