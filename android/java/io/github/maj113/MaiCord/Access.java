package io.github.maj113.MaiCord;

import android.os.Bundle;
import android.view.accessibility.AccessibilityNodeInfo;
import android.view.accessibility.AccessibilityNodeProvider;

// The virtual node tree of the Editor view, which TalkBack and the other accessibility services read: the client
// builds each node from its accessibility snapshot and carries out each action (src/app/android/accessibility.cpp).
final class Access extends AccessibilityNodeProvider {
    @Override
    public AccessibilityNodeInfo createAccessibilityNodeInfo(int id) {
        return MainActivity.accessNode(id);
    }

    @Override
    public boolean performAction(int id, int action, Bundle arguments) {
        return MainActivity.accessAction(id, action, arguments);
    }

    @Override
    public AccessibilityNodeInfo findFocus(int focus) {
        return MainActivity.accessFocus(focus);
    }
}
