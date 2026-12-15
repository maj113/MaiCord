package io.github.maj113.MaiCord;

import android.media.projection.MediaProjection;

// The shared screen's projection callback (Android 14 takes no virtual display without one): the user stopped sharing
// (from the status bar chip, or another projection took over), or the shared content changed its size (a rotation, a
// shared app's window). Each is one forward to the capture (src/platform/capture/android/capture.cpp makes the
// instance). A class of its own, apart from BackAnimation: the activity makes that one at its start, and a
// MediaProjection.Callback superclass there cost the start the load of that class (1.3 ms on the SM-X210).
final class Projection extends MediaProjection.Callback {
    @Override
    public void onStop() {
        MainActivity.onProjection(0, 0);
    }

    @Override
    public void onCapturedContentResize(int width, int height) {
        MainActivity.onProjection(width, height);
    }
}
