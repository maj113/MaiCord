package io.github.maj113.MaiCord;

import android.content.Context;
import android.util.SparseArray;
import android.view.View;
import android.view.ViewStructure;
import android.view.accessibility.AccessibilityNodeProvider;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;

// The view the soft keyboard types into: it draws nothing and holds the focus, and its input connection edits the
// client's focused text field. MainActivity.startInput fills the EditorInfo from that field. It also hosts the client's
// virtual accessibility nodes (Access) and the sign-in page's fields as virtual children for autofill.
final class Editor extends View {
    private final Access access = new Access();

    Editor(Context context) {
        super(context);
        setFocusableInTouchMode(true);
    }

    @Override
    public AccessibilityNodeProvider getAccessibilityNodeProvider() {
        return access;
    }

    @Override
    public boolean onCheckIsTextEditor() {
        return true;
    }

    @Override
    public InputConnection onCreateInputConnection(EditorInfo info) {
        return MainActivity.startInput(info) ? new Connection(this) : null;
    }

    // The sign-in page's fields for a password manager, and the values it fills in: natives of
    // src/app/android/autofill.cpp, registered on this class before the activity makes the view. The values'
    // SparseArray<AutofillValue> is taken raw: a generic parameter costs the dex a Signature annotation.
    @Override
    public native void onProvideAutofillVirtualStructure(ViewStructure structure, int flags);

    @Override
    @SuppressWarnings("rawtypes")
    public native void autofill(SparseArray values);
}
