package io.github.maj113.MaiCord;

import android.animation.ValueAnimator;
import android.app.AlertDialog;
import android.app.NativeActivity;
import android.content.DialogInterface;
import android.content.Intent;
import android.graphics.Insets;
import android.media.projection.MediaProjectionManager;
import android.os.Build;
import android.os.Bundle;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowManager;
import android.view.accessibility.AccessibilityManager;
import android.view.accessibility.AccessibilityNodeInfo;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputContentInfo;
import android.view.inputmethod.InputMethodManager;
import android.window.OnBackInvokedCallback;
import android.window.OnBackInvokedDispatcher;
import android.window.SplashScreen;
import android.window.SplashScreenView;
import java.lang.reflect.InvocationHandler;
import java.lang.reflect.Method;

// The activity: NativeActivity, which gives libmaicord.so the window, the input queue and the lifecycle, plus what
// NativeActivity does not forward. No logic lives here: every override hands its event to a native method that
// ANativeActivity_onCreate registers (src/app/android/entry.cpp, adapter.cpp), and the client's calls back are one
// framework call each. The activity is its own listener where an interface does (each class costs dex bytes in the
// gap before the library). Framework interfaces the activity cannot implement (newer than Android 13, or several
// callbacks of one name) go through java.lang.reflect.Proxy with the activity as its handler (src/app/android/call.cpp).
public final class MainActivity extends NativeActivity implements View.OnApplyWindowInsetsListener,
        SplashScreen.OnExitAnimationListener, OnBackInvokedCallback, DialogInterface.OnDismissListener,
        InvocationHandler, Runnable, AccessibilityManager.AccessibilityStateChangeListener,
        AccessibilityManager.TouchExplorationStateChangeListener, ValueAnimator.DurationScaleChangeListener {
    // Set when the native entry refuses to start (an unsupported processor): it registers no native methods then.
    private boolean refused;
    // The view the soft keyboard types into, and the keyboard's service.
    private Editor editor;
    private InputMethodManager input;
    // Back (the key, the gesture and its predictive animation), registered while the client has a page to go back to.
    private OnBackInvokedCallback back;

    // The system bars and the display cutout over the window's edges, and the soft keyboard's bottom inset (0 while
    // it is hidden), in pixels: as laid out, or (animated) at a frame of an insets animation.
    static native void onInsets(int left, int top, int right, int bottom, int keyboard, boolean animated);
    // An insets animation starts (the WindowInsets.Type bits it moves) or ends (0).
    static native void onInsetsAnimation(int types);
    // The answer to Activity.requestPermissions, by its request code (1 notifications, 3 the camera, 4 the call, 5 the
    // media sheet).
    static native void onPermissionsResult(int code);
    // A notification's tap: the message its intent names opens; a share, a link from another app or an update install's
    // status goes to the client's route (src/platform/desktop/android/notifications.cpp registers this native).
    static native void onOpen(Intent intent);
    // The answer to startActivityForResult by request code (entry.cpp): 1 = the screen-share consent, 2 = the documents
    // and photo pickers, 5 = the media sheet's camera, 6 = the permission to install apps (an update).
    static native void onResult(int request, int result, Intent data);
    // The shared screen's projection stopping (0, 0) or its content resizing (Projection.java;
    // src/platform/capture/android/capture.cpp registers it).
    static native void onProjection(int width, int height);
    // Back: started (0), progressed (1), cancelled (2) or invoked (3), at the gesture's progress.
    static native void onBack(int phase, float progress);
    // The input connection (Editor, Connection) over the client's focused text field: positions are UTF-16 units.
    static native boolean startInput(EditorInfo info);
    // The text before the selection (0), the selection (1) or the text after it (2), at most `length` units of it.
    static native String text(int part, int length);
    // setComposingText, commitText (start -1) and replaceText (over [start, end)).
    static native boolean replace(String text, int newCursorPosition, boolean compose, int start, int end);
    static native boolean region(int start, int end);
    static native boolean delete(int before, int after, boolean codePoints);
    static native boolean select(int start, int end);
    static native boolean batch(boolean begin);
    static native boolean action();
    // commitContent: an image or GIF the keyboard inserts, attached to the composer.
    static native boolean content(InputContentInfo info, int flags);
    // The keyboard's Select all, Cut, Copy and Paste (performContextMenuAction, android.R.id).
    static native boolean menu(int id);
    // sendKeyEvent: true when the client took the key (the keyboard's Enter breaks the message's line).
    static native boolean key(int code, int action);
    // The virtual accessibility nodes (Access, src/app/android/accessibility.cpp): a node by its virtual id (-1 is the
    // Editor view itself), an action on one, the node with the input focus (1) or the accessibility focus (2).
    static native AccessibilityNodeInfo accessNode(int id);
    static native boolean accessAction(int id, int action, Bundle arguments);
    static native AccessibilityNodeInfo accessFocus(int focus);
    // An accessibility service or touch exploration came or went (the client asks AccessibilityManager which).
    static native void onAccessibility();
    // The animator duration scale changed, on a binder thread (src/app/android/system_settings.cpp).
    static native void onAnimatorScale();
    // A callback of a Proxy's interface: its method's name and arguments (Telecom's call, the audio focus, the
    // communication device, the proximity sensor).
    static native Object onProxy(String method, Object[] arguments);

    // The library loads when the framework makes the activity, before onCreate: its JNI_OnLoad starts the GPU
    // device's worker (src/app/android/entry.cpp), which the start in onCreate then waits for less.
    static {
        System.loadLibrary("maicord");
    }

    @Override
    protected void onCreate(Bundle state) {
        // Starts the client (ANativeActivity_onCreate).
        super.onCreate(state);
        if (refused) {
            return;
        }
        onOpen(getIntent());
        // The window reports drawn once the first frame is swapped: the splash goes at once, without its animation.
        getSplashScreen().setOnExitAnimationListener(this);
        // Edge to edge on every version: the client keeps its pages clear of the insets it is given.
        Window window = getWindow();
        window.setDecorFitsSystemWindows(false);
        // NativeActivity.onCreate sets the window's soft input mode (an unspecified keyboard state, adjustResize) over
        // any of the manifest's. The Editor view is a text editor, so Android then showed the soft keyboard at each
        // start (SHOW_AUTO_EDITOR_FORWARD_NAV): it stays hidden when the window comes up, and only the adapter shows it,
        // for a field (adapter.cpp). The window resizes for the keyboard (adjustResize).
        window.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_HIDDEN
                | WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE);
        editor = new Editor(this);
        addContentView(editor, new ViewGroup.LayoutParams(1, 1));
        editor.requestFocus();
        input = getSystemService(InputMethodManager.class);
        // Android 13 has no back progress: this activity's onBackInvoked.
        back = Build.VERSION.SDK_INT >= 34 ? new BackAnimation() : this;
        View decor = window.getDecorView();
        decor.setOnApplyWindowInsetsListener(this);
        decor.setWindowInsetsAnimationCallback(new InsetsAnimation());
    }

    @Override
    public void onSplashScreenExit(SplashScreenView view) {
        view.remove();
    }

    @Override
    public WindowInsets onApplyWindowInsets(View view, WindowInsets insets) {
        forward(insets, false);
        return view.onApplyWindowInsets(insets);
    }

    @Override
    public void onBackInvoked() {
        onBack(3, 1);
    }

    // Also InsetsAnimation's, at each frame of an insets animation: package access, so that the dex needs no accessor.
    static void forward(WindowInsets insets, boolean animated) {
        Insets edges = insets.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
        onInsets(edges.left, edges.top, edges.right, edges.bottom, insets.getInsets(WindowInsets.Type.ime()).bottom,
                animated);
    }

    // Called by the native entry instead of the start: the reason in a dialog, whose dismissal ends the activity.
    void refuse(String reason) {
        refused = true;
        new AlertDialog.Builder(this).setTitle("MaiCord").setMessage(reason)
                .setPositiveButton(android.R.string.ok, null).setOnDismissListener(this).show();
    }

    @Override
    public void onDismiss(DialogInterface dialog) {
        finish();
    }

    // Back at Home: with no callback registered, the system's default back asks the activity to finish (on Android 17
    // with target SDK 36, also for a launcher start). The task goes to the background instead, the way Android 12+
    // treats the root activity of a launcher task, and the client stays warm.
    @Override
    public void finishAfterTransition() {
        moveTaskToBack(true);
    }

    @Override
    public void onRequestPermissionsResult(int code, String[] permissions, int[] results) {
        onPermissionsResult(code);
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        onResult(request, result, data);
    }

    // The screen-share consent dialog, which the capture asks for on the main thread (runOnUiThread).
    @Override
    public void run() {
        startActivityForResult(getSystemService(MediaProjectionManager.class).createScreenCaptureIntent(), 1);
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        onOpen(intent);
    }

    // The client's calls (src/app/android/adapter.cpp). Another field (or none) has the focus: a new input connection,
    // and the soft keyboard shown or hidden.
    void restartInput(boolean show) {
        input.restartInput(editor);
        softInput(show);
    }

    // A tap on the focused field brings back a keyboard the user hid; a field whose page leaves the screen hides it
    // (the connection stays for the field until the client lets it go).
    void softInput(boolean show) {
        if (show) {
            input.showSoftInput(editor, 0);
        } else {
            input.hideSoftInputFromWindow(editor.getWindowToken(), 0);
        }
    }

    void updateSelection(int start, int end, int composingStart, int composingEnd) {
        input.updateSelection(editor, start, end, composingStart, composingEnd);
    }

    // Registered only while the client can go back, so that the system animates back to home when it cannot.
    void backCallback(boolean register) {
        OnBackInvokedDispatcher dispatcher = getOnBackInvokedDispatcher();
        if (register) {
            dispatcher.registerOnBackInvokedCallback(OnBackInvokedDispatcher.PRIORITY_DEFAULT, back);
        } else {
            dispatcher.unregisterOnBackInvokedCallback(back);
        }
    }

    // The Proxy's calls: Object's own methods stay the activity's, the rest go to the client.
    @Override
    public Object invoke(Object proxy, Method method, Object[] arguments) throws Throwable {
        return method.getDeclaringClass() == Object.class ? method.invoke(this, arguments)
                : onProxy(method.getName(), arguments);
    }

    // The listeners the client registers on AccessibilityManager and ValueAnimator (accessibility.cpp,
    // system_settings.cpp).
    @Override
    public void onAccessibilityStateChanged(boolean enabled) {
        onAccessibility();
    }

    @Override
    public void onTouchExplorationStateChanged(boolean enabled) {
        onAccessibility();
    }

    @Override
    public void onChanged(float scale) {
        onAnimatorScale();
    }
}
