package com.pocketlinux.app;

import android.app.Activity;
import android.app.Instrumentation;
import android.os.Bundle;

/** Only the x86_64 emulator test allows software video decoders. */
public final class CodecTest extends Instrumentation {
    @Override public void onCreate(Bundle args) { super.onCreate(args); start(); }

    @Override public void onStart() {
        Bundle report = new Bundle();
        boolean ok = true;
        for (String file : new String[]{"avc.mp4", "hevc.mp4", "vp9.webm", "av1.mp4"}) {
            try {
                String result = VideoProbe.run(getTargetContext(), file, true);
                report.putString(file, result);
                if (!result.endsWith(" 8/8")) ok = false;
            } catch (Exception e) {
                report.putString(file, e.toString());
                ok = false;
            }
        }
        if (ok) report.putString("result", "ANDROID_CODEC_PASS");
        finish(ok ? Activity.RESULT_OK : Activity.RESULT_CANCELED, report);
    }
}
