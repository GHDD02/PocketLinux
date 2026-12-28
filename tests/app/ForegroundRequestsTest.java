package com.pocketlinux.app;

public final class ForegroundRequestsTest {
    public static void main(String[] args) {
        ForegroundRequests service = new ForegroundRequests();
        service.requested();
        assert !service.stopNow();
        assert service.promoted() : "finish only after startForeground";
        service.requested();
        assert !service.stopNow();
        service.requested(); // permission restart supersedes deferred stop
        assert !service.promoted();
        assert !service.promoted();
        assert service.stopNow();
        service.requested();
        service.requested(); // locale update while still starting
        assert !service.stopNow();
        assert !service.promoted();
        assert service.promoted();
        System.out.println("ForegroundRequestsTest PASS");
    }
}
