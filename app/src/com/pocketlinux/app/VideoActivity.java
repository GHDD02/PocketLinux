package com.pocketlinux.app;

import android.app.Activity;
import android.graphics.Color;
import android.media.MediaPlayer;
import android.os.Bundle;
import android.util.Log;
import android.view.Gravity;
import android.widget.FrameLayout;
import android.widget.MediaController;
import android.widget.Toast;
import android.widget.VideoView;

/** Local playback only. Android selects the decoder and composites its Surface directly. */
public final class VideoActivity extends Activity {
    private VideoView video;
    private int position;
    private boolean play = true;

    @Override public void onCreate(Bundle saved) {
        super.onCreate(saved);
        if (getIntent().getData() == null ||
                !(getPackageName() + ".files").equals(getIntent().getData().getAuthority())) {
            finish();
            return;
        }
        if (saved != null) {
            position = saved.getInt("position");
            play = saved.getBoolean("play", true);
        }
        Older.wholeScreen(getWindow());
        FrameLayout screen = new FrameLayout(this);
        screen.setBackgroundColor(Color.BLACK);
        video = new VideoView(this);
        screen.addView(video, new FrameLayout.LayoutParams(-1, -1, Gravity.CENTER));
        setContentView(screen);
        Older.hideBars(getWindow());
        video.setMediaController(new MediaController(this));
        video.setOnErrorListener((mp, what, extra) -> {
            Log.w(Kernel.TAG, "Video playback failed " + what + "/" + extra);
            Toast.makeText(this, R.string.video_failed, Toast.LENGTH_LONG).show();
            finish();
            return true;
        });
        video.setOnInfoListener((mp, what, extra) -> {
            if (what == MediaPlayer.MEDIA_INFO_VIDEO_RENDERING_START)
                Log.i(Kernel.TAG, "VIDEO_SURFACE " + mp.getVideoWidth() + "x" + mp.getVideoHeight());
            return false;
        });
        video.setOnCompletionListener(mp -> finish());
        video.setVideoURI(getIntent().getData());
    }

    @Override protected void onResume() {
        super.onResume();
        if (video == null) return;
        if (position > 0) video.seekTo(position);
        if (play) video.start();
    }

    @Override protected void onPause() {
        if (video != null) {
            position = video.getCurrentPosition();
            play = video.isPlaying() || position == 0;
            video.pause();
        }
        super.onPause();
    }

    @Override protected void onSaveInstanceState(Bundle out) {
        super.onSaveInstanceState(out);
        out.putInt("position", position);
        out.putBoolean("play", play);
    }

    @Override protected void onDestroy() {
        if (video != null) video.stopPlayback();
        super.onDestroy();
    }
}
