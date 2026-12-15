package io.github.maj113.MaiCord;

import android.app.AlarmManager;
import android.app.NotificationManager;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.net.ConnectivityManager;

// The broadcasts MaiCord sends itself: a notification's Reply and Mark as Read; and the system's BOOT_COMPLETED and
// MY_PACKAGE_REPLACED. src/app/android/stay_connected.cpp registers the natives while the client runs, and then sets
// `registered`. An instance it makes is also Stay connected's listener of the default network's activity, while the
// service runs, and of the alarm of the next heartbeat.
public final class Broadcasts extends BroadcastReceiver
        implements ConnectivityManager.OnNetworkActiveListener, AlarmManager.OnAlarmListener {
    static native void onBroadcast(Intent intent);
    static native void onWake(boolean alarm);
    static volatile boolean registered;

    // On a binder thread.
    @Override
    public void onNetworkActive() {
        onWake(false);
    }

    // On the main thread.
    @Override
    public void onAlarm() {
        onWake(true);
    }

    @Override
    public void onReceive(Context context, Intent intent) {
        if (registered) {
            onBroadcast(intent);
            return;
        }
        // No client registered the native: the process started for this broadcast (the boot and an update come here
        // too), or the activity's client has no session yet. The client that posted the notifications is gone, and
        // with it the session their actions need. Stay connected's service starts it again when it ran, except for the
        // BOOT_COMPLETED that Android 15+ sends to an app a launch takes out of the stopped state (force stop): the
        // launch starts the client, which starts the service, and a start here put the service's startForeground on
        // the main thread before the first frame (54-194 ms on the SM-X210). Only that broadcast includes stopped
        // packages (ActivityManagerService.sendBootBroadcastToAppLocked; not the boot's own, UserController, nor
        // MY_PACKAGE_REPLACED, BroadcastHelper).
        context.getSystemService(NotificationManager.class).cancelAll();
        if (StayService.wanted(context) && (intent.getFlags() & Intent.FLAG_INCLUDE_STOPPED_PACKAGES) == 0) {
            try {
                context.startForegroundService(new Intent(context, StayService.class));
            } catch (IllegalStateException refused) {
                // A start from the background that the system refuses: the service's own restart is left.
            }
        }
    }
}
