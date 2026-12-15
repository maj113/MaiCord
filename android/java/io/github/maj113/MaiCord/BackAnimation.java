package io.github.maj113.MaiCord;

import android.window.BackEvent;
import android.window.OnBackAnimationCallback;

// Predictive back on Android 14 and later: the gesture's progress drives the page's pop (MainActivity.onBack). On
// Android 13 a plain OnBackInvokedCallback invokes back without progress; this class is not loaded there.
final class BackAnimation implements OnBackAnimationCallback {
    @Override
    public void onBackStarted(BackEvent event) {
        MainActivity.onBack(0, event.getProgress());
    }

    @Override
    public void onBackProgressed(BackEvent event) {
        MainActivity.onBack(1, event.getProgress());
    }

    @Override
    public void onBackCancelled() {
        MainActivity.onBack(2, 0);
    }

    @Override
    public void onBackInvoked() {
        MainActivity.onBack(3, 1);
    }
}
