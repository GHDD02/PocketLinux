package com.pocketlinux.app;

import android.app.Activity;
import android.app.ActivityManager;
import android.app.Instrumentation;
import android.content.Intent;
import android.os.Bundle;
import android.os.SystemClock;

import java.io.File;

/** Runs only in the disposable x86_64 emulator build. */
public final class RestartTest extends Instrumentation {
    private Link first, current;
    private boolean ready;

    @Override public void onCreate(Bundle args) {
        super.onCreate(args);
        start();
    }

    private boolean desktop(MainActivity activity, Link previous) {
        for (int i = 0; i < 150; i++) {
            runOnMainSync(() -> {
                Session session = Session.get(activity);
                current = session.link();
                ready = !activity.isDestroyed() && current != previous &&
                        session.running() && session.kernel.desktopSeen();
            });
            if (ready) return true;
            SystemClock.sleep(200);
        }
        return false;
    }

    @SuppressWarnings("deprecation")
    private boolean foreground() {
        ActivityManager manager = getTargetContext().getSystemService(ActivityManager.class);
        for (ActivityManager.RunningServiceInfo service : manager.getRunningServices(50))
            if (service.foreground && SessionService.class.getName().equals(service.service.getClassName()))
                return true;
        return false;
    }

    @Override public void onStart() {
        Bundle result = new Bundle();
        try {
            Intent intent = new Intent(getTargetContext(), MainActivity.class)
                    .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK)
                    .putExtra("gpu", "off");
            MainActivity activity = (MainActivity) startActivitySync(intent);
            if (!desktop(activity, null) || !foreground()) throw new AssertionError("initial session");
            // Launch curl as an actual guest program with the app UID, its
            // resolver configuration and Debian's CA store. No adb shell fetch.
            File proof = new File(activity.getFilesDir(), "rootfs/root/download-check");
            if (proof.exists()) throw new AssertionError("expected a fresh test root");
            current.start("curl -fsS --retry 1 --max-time 12 https://deb.debian.org/debian/dists/trixie/Release"
                    + " -o /tmp/release-check && grep -qx 'Codename: trixie' /tmp/release-check"
                    + " && mv /tmp/release-check /root/download-check");
            for (int i = 0; i < 145 && !proof.exists(); i++) SystemClock.sleep(200);
            long downloaded = proof.length();
            if (downloaded < 1024) throw new AssertionError("Debian HTTPS download");
            result.putString("download", "ANDROID_DEBIAN_HTTPS_PASS");
            first = current;
            // Same restart as accepting the shared storage prompt. Do it again
            // immediately, before the service can handle its pending start.
            runOnMainSync(() -> {
                activity.restart();
                activity.restart();
            });
            if (!desktop(activity, first)) throw new AssertionError("replacement desktop");
            Link replacement = current;
            SystemClock.sleep(6500);
            if (!foreground() || !desktop(activity, first) || current != replacement)
                throw new AssertionError("lost replacement session or foreground service");
            if (proof.length() != downloaded) throw new AssertionError("download lost on restart");
            result.putString("result", "ANDROID_RESTART_PASS");
            finish(Activity.RESULT_OK, result);
        } catch (Throwable failure) {
            result.putString("error", failure.toString());
            finish(Activity.RESULT_CANCELED, result);
        }
    }
}
