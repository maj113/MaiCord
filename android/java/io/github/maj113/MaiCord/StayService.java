package io.github.maj113.MaiCord;

import android.app.Notification;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.os.IBinder;
import java.io.File;

// Stay connected's foreground service (specialUse): it holds the process in the foreground state while the activity is
// stopped, so that the client's gateway session stays open and keeps its network in Doze. It does nothing else: the
// client starts it while visible with its ongoing notification as the extra "notification"
// (src/app/android/stay_connected.cpp) and stops it. A call takes it over (src/app/android/call.cpp) with its CallStyle
// notification and the extra "types" (microphone, camera, media projection); the client learns the types it holds.
// When the process ends while it runs, the system starts it again (START_STICKY) without an intent, and Broadcasts
// starts it at boot and after an update: then, when the client's marker says it ran, it loads the client and starts
// it without an activity (src/app/android/entry.cpp), which gives the notification.
public final class StayService extends Service {
    static native void onForeground(int types);
    static native Notification onStartClient(Context context);

    // The file the client keeps while the service runs: read before anything loads the library.
    static boolean wanted(Context context) {
        return new File(context.getFilesDir(), "maicord/stay-service").exists();
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int id) {
        Notification notification =
                intent == null ? null : intent.getParcelableExtra("notification", Notification.class);
        int types = intent == null ? ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE
                                   : intent.getIntExtra("types", ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE);
        if (notification == null && wanted(this)) {
            System.loadLibrary("maicord");
            notification = onStartClient(this);
        }
        if (notification == null) {
            stopSelf();
            return START_NOT_STICKY;
        }
        try {
            startForeground(1, notification, types);
        } catch (SecurityException e) {
            // A microphone or camera type the system refuses from the background: the process stays in the
            // foreground, and the client asks again when the activity is back in front.
            types = ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE;
            startForeground(1, notification, types);
        } catch (IllegalStateException e) {
            // A start from the background that the system refuses (MaiCord is not exempt from battery optimization).
            stopSelf();
            return START_NOT_STICKY;
        }
        onForeground(types);
        return START_STICKY;
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }
}
