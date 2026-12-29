package com.pocketlinux.app;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.os.Build;
import android.os.IBinder;

/** Keeps the app, and so Debian, running while the user is elsewhere; its notification leads back. */
public final class SessionService extends Service {
    private static final String CHANNEL = "session", STOP = "com.pocketlinux.app.STOP", SETUP = "com.pocketlinux.app.SETUP";
    private static final ForegroundRequests requests = new ForegroundRequests();
    private boolean setup;

    static void start(Context ctx) {
        start(ctx, null);
    }

    /** While the Debian files are being made, which takes minutes. */
    static void startSetup(Context ctx) {
        start(ctx, SETUP);
    }

    private static void start(Context ctx, String action) {
        try {
            // The caller and onStartCommand run on the main thread.
            if (ctx.startForegroundService(new Intent(ctx, SessionService.class).setAction(action)) != null)
                requests.requested();
        } catch (IllegalStateException e) {  // not while in the background
            android.util.Log.i(Kernel.TAG, "service: " + e);
        }
    }

    static void stop(Context ctx) {
        if (requests.stopNow()) ctx.stopService(new Intent(ctx, SessionService.class));
    }

    private static PendingIntent opener(Context ctx) {
        return PendingIntent.getActivity(ctx, 0, new Intent(ctx, MainActivity.class).setAction(Intent.ACTION_MAIN),
                PendingIntent.FLAG_IMMUTABLE);
    }

    private static Notification.Builder atWork(Context ctx) {
        return new Notification.Builder(ctx, CHANNEL).setSmallIcon(R.drawable.ic_notification)
                .setContentTitle(ctx.getString(R.string.work_title)).setContentIntent(opener(ctx)).setOngoing(true)
                .setOnlyAlertOnce(true);
    }

    private static int lastPercent = -1, lastWhat;

    /** How far the setup is. */
    static void progress(Context ctx, int percent, int what) {
        if (percent == lastPercent && what == lastWhat) return;
        lastPercent = percent;
        lastWhat = what;
        if (!active) return;
        ctx.getSystemService(NotificationManager.class).notify(1,
                atWork(ctx).setContentText(ctx.getString(what)).setProgress(100, Math.max(0, percent), percent < 0).build());
    }

    /** The end of the setup, for a user who is elsewhere. */
    static void tell(Context ctx, String what) {
        NotificationManager m = ctx.getSystemService(NotificationManager.class);
        m.createNotificationChannel(new NotificationChannel("setup", ctx.getString(R.string.channel_setup),
                NotificationManager.IMPORTANCE_DEFAULT));
        m.notify(2, new Notification.Builder(ctx, "setup").setSmallIcon(R.drawable.ic_notification)
                .setContentTitle(what).setContentIntent(opener(ctx)).setAutoCancel(true).build());
    }

    private static volatile boolean active;  // the setup's notification is there

    @Override
    public void onDestroy() {
        super.onDestroy();
        active = false;
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int id) {
        if (intent != null && STOP.equals(intent.getAction())) {
            Session.get(this).stop();
            return START_NOT_STICKY;
        }
        setup = intent != null && SETUP.equals(intent.getAction());
        NotificationChannel ch = new NotificationChannel(CHANNEL, getString(R.string.running), NotificationManager.IMPORTANCE_LOW);
        ch.setShowBadge(false);
        getSystemService(NotificationManager.class).createNotificationChannel(ch);
        PendingIntent open = opener(this);
        PendingIntent stop = PendingIntent.getService(this, 1, new Intent(this, SessionService.class).setAction(STOP),
                PendingIntent.FLAG_IMMUTABLE);
        Notification n = setup ? atWork(this).build() : new Notification.Builder(this, CHANNEL)
                .setSmallIcon(R.drawable.ic_notification).setContentTitle(getString(R.string.running)).setContentIntent(open)
                .setOngoing(true).addAction(new Notification.Action.Builder(null, getString(R.string.turn_off), stop).build())
                .build();
        if (Build.VERSION.SDK_INT >= 34) startForeground(1, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE);
        else startForeground(1, n);
        active = setup;
        if (requests.promoted()) stopSelfResult(id);
        return START_NOT_STICKY;
    }

    @Override
    public void onTaskRemoved(Intent intent) {
        if (!setup) return;
        Setup.abandon();
        stopSelf();
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }
}
