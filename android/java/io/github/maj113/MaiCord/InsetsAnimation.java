package io.github.maj113.MaiCord;

import android.view.WindowInsets;
import android.view.WindowInsetsAnimation;
import java.util.List;

// The window's insets animation (the soft keyboard coming or going) for MainActivity: its start and end, and the insets
// at each frame. A class of its own: an anonymous class in the activity costs the dex its outer field and the
// annotations that name the enclosing method. The running animations' List<WindowInsetsAnimation> is taken raw: a
// generic parameter costs the dex a Signature annotation.
final class InsetsAnimation extends WindowInsetsAnimation.Callback {
    InsetsAnimation() {
        super(DISPATCH_MODE_STOP);
    }

    @Override
    public void onPrepare(WindowInsetsAnimation animation) {
        MainActivity.onInsetsAnimation(animation.getTypeMask());
    }

    @Override
    @SuppressWarnings("rawtypes")
    public WindowInsets onProgress(WindowInsets insets, List running) {
        MainActivity.forward(insets, true);
        return insets;
    }

    @Override
    public void onEnd(WindowInsetsAnimation animation) {
        MainActivity.onInsetsAnimation(0);
    }
}
