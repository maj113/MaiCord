package io.github.maj113.MaiCord;

import android.os.Bundle;
import android.text.Editable;
import android.view.KeyEvent;
import android.view.View;
import android.view.inputmethod.BaseInputConnection;
import android.view.inputmethod.InputContentInfo;
import android.view.inputmethod.TextAttribute;

// The soft keyboard's edits of the client's focused text field, each one native call (src/app/android/adapter.cpp
// onto the text store's secure_text_store_ime_*). No Editable: the text stays in the client. Key events (sendKeyEvent)
// go through BaseInputConnection to the activity's input queue, as a hardware key does, but for the Enter key in the
// message, which breaks the line (MainActivity.key).
final class Connection extends BaseInputConnection {
    Connection(View view) {
        super(view, true);
    }

    @Override
    public Editable getEditable() {
        return null;
    }

    @Override
    public CharSequence getTextBeforeCursor(int length, int flags) {
        return MainActivity.text(0, length);
    }

    @Override
    public CharSequence getSelectedText(int flags) {
        return MainActivity.text(1, 0);
    }

    @Override
    public CharSequence getTextAfterCursor(int length, int flags) {
        return MainActivity.text(2, length);
    }

    @Override
    public boolean setComposingText(CharSequence text, int newCursorPosition) {
        return MainActivity.replace(text.toString(), newCursorPosition, true, -1, -1);
    }

    @Override
    public boolean commitText(CharSequence text, int newCursorPosition) {
        return MainActivity.replace(text.toString(), newCursorPosition, false, -1, -1);
    }

    @Override
    public boolean replaceText(int start, int end, CharSequence text, int newCursorPosition, TextAttribute attribute) {
        return MainActivity.replace(text.toString(), newCursorPosition, false, start, end);
    }

    @Override
    public boolean setComposingRegion(int start, int end) {
        return MainActivity.region(start, end);
    }

    @Override
    public boolean finishComposingText() {
        return MainActivity.region(0, 0);
    }

    @Override
    public boolean deleteSurroundingText(int before, int after) {
        return MainActivity.delete(before, after, false);
    }

    @Override
    public boolean deleteSurroundingTextInCodePoints(int before, int after) {
        return MainActivity.delete(before, after, true);
    }

    @Override
    public boolean setSelection(int start, int end) {
        return MainActivity.select(start, end);
    }

    @Override
    public boolean beginBatchEdit() {
        return MainActivity.batch(true);
    }

    @Override
    public boolean endBatchEdit() {
        return MainActivity.batch(false);
    }

    @Override
    public boolean performEditorAction(int action) {
        return MainActivity.action();
    }

    @Override
    public boolean commitContent(InputContentInfo info, int flags, Bundle options) {
        return MainActivity.content(info, flags);
    }

    @Override
    public boolean performContextMenuAction(int id) {
        return MainActivity.menu(id);
    }

    @Override
    public boolean sendKeyEvent(KeyEvent event) {
        return MainActivity.key(event.getKeyCode(), event.getAction()) || super.sendKeyEvent(event);
    }
}
