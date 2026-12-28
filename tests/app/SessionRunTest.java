package com.pocketlinux.app;

import java.util.ArrayDeque;

public final class SessionRunTest {
    public static void main(String[] args) {
        // onEnded from the old host can be queued before the storage
        // permission restart but delivered after the next startForegroundService.
        var queue = new ArrayDeque<Runnable>();
        var calls = new StringBuilder();
        var first = new SessionRun();
        queue.add(first.guard(() -> calls.append("old end")));
        queue.add(first.guard(() -> calls.append("delayed exit")));
        first.close();
        var second = new SessionRun();
        queue.add(first.guard(() -> calls.append("late disconnect")));
        queue.add(second.guard(() -> calls.append("current")));
        while (!queue.isEmpty()) queue.remove().run();
        assert calls.toString().equals("current") : calls;
        second.guard(() -> {
            second.close();
            calls.append(" stopped");
        }).run();
        second.guard(() -> calls.append("twice")).run();
        assert calls.toString().equals("current stopped") : calls;
        System.out.println("SessionRunTest PASS");
    }
}
