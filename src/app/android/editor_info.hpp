#pragma once

#include "maicord/core/base.hpp"

namespace maicord::app_detail {

// What the input connection edits: one line of text whose Enter is the field's action (a form's accept, Settings'
// editors), the first of two fields (a forum post's title: Enter goes on to its body), lines of text (Settings'
// multi-line editors, a forum post's body), a search field (Settings', the messages', the emoji and GIF search, the
// members' and the conversations'), the message (the composer), the sign-in name (an e-mail address), a code (digits),
// the password or a backup code; these two take typed characters only.
enum class ImeField : u8 { none, text, next, lines, search, message, email, number, password, backup_code };

// EditorInfo.inputType and EditorInfo.imeOptions.
struct ImeEditorInfo {
    i32 input_type, ime_options;
};

inline constexpr i32 kImeKeycodeEnter = 66; // KeyEvent.KEYCODE_ENTER

// The action key's label, as the keyboard draws it (EditorInfo.IME_ACTION_*): Gboard and Samsung Keyboard draw a
// magnifier for Search, an arrow to the right for Next and a tick for Done.
inline constexpr i32 kImeActionSearch = 3, kImeActionNext = 5, kImeActionDone = 6;

// Text has capitals at sentence starts and autocorrect (TYPE_CLASS_TEXT, CAP_SENTENCES, AUTO_CORRECT). Every field has
// no extracted text view and no full screen (IME_FLAG_NO_EXTRACT_UI, NO_FULLSCREEN). A one-line field's Enter key is
// its action, which the adapter's action() gives as the field's key (ime_action_key): Done, Next before a second
// field, Next for the sign-in name (its Enter goes on to the password) and Done for a code and the password. A backup
// code is a visible password (TYPE_TEXT_VARIATION_VISIBLE_PASSWORD: letters and digits, the keyboard's number row, no
// capitals, suggestions or corrections), as the field shows it unmasked. Lines
// (TYPE_TEXT_FLAG_MULTI_LINE) have no action (IME_FLAG_NO_ENTER_ACTION): the Enter key breaks the line, as an
// EditText's does; the message too, as in Discord's app, where only the composer's Send button sends. A search field
// is Search with no suggestions of the keyboard (TYPE_TEXT_FLAG_NO_SUGGESTIONS): its results are the suggestions,
// and Gboard shows its toolbar in the strip's place, as over Chrome's address bar. The password learns nothing
// (IME_FLAG_NO_PERSONALIZED_LEARNING).
inline constexpr ImeEditorInfo ime_editor_info(ImeField field) noexcept {
    constexpr i32 kText = 0x1 | 0x4000 | 0x8000, kWindow = 0x10000000 | 0x2000000, kLines = 0x40000000 | kWindow;
    return field == ImeField::text       ? ImeEditorInfo{kText, kImeActionDone | kWindow}
           : field == ImeField::next     ? ImeEditorInfo{kText, kImeActionNext | kWindow}
           : field == ImeField::lines    ? ImeEditorInfo{kText | 0x20000, kLines}
           : field == ImeField::search   ? ImeEditorInfo{0x1 | 0x80000, kImeActionSearch | kWindow}
           : field == ImeField::message  ? ImeEditorInfo{kText | 0x20000, kLines}
           : field == ImeField::email    ? ImeEditorInfo{0x1 | 0x20, kImeActionNext | kWindow}
           : field == ImeField::number   ? ImeEditorInfo{0x2, kImeActionDone | kWindow}
           : field == ImeField::password    ? ImeEditorInfo{0x1 | 0x80, kImeActionDone | kWindow | 0x1000000}
           : field == ImeField::backup_code ? ImeEditorInfo{0x1 | 0x90, kImeActionDone | kWindow | 0x1000000}
                                            : ImeEditorInfo{};
}
// The fields whose edit takes no input method: the keyboard's text goes to them as characters.
inline constexpr bool ime_characters_only(ImeField field) noexcept {
    return field == ImeField::password || field == ImeField::backup_code;
}

// A key that the keyboard sends (InputConnection.sendKeyEvent): its Enter breaks the line of the message and of lines
// (secure_text_store_ime_break_line); in a one-line field, and for every other key, the key reaches the window.
// A hardware keyboard's keys reach the window directly: in the message Enter sends, Shift+Enter breaks the line.
inline constexpr bool ime_enter_breaks_line(ImeField field, i32 key_code) noexcept {
    return (field == ImeField::message || field == ImeField::lines) && key_code == kImeKeycodeEnter;
}

// The key the action key presses (performEditorAction): Tab, which moves to the next field, for Next before a second
// field; else Enter, the field's own action (the sign-in name's Enter moves on to the password itself).
inline constexpr bool ime_action_tabs(ImeField field) noexcept { return field == ImeField::next; }

// The client's hold of the soft keyboard over a field (application_android_soft_input(false): the expression keyboard
// or the media sheet in its place): while it holds, neither a tap nor the field's return shows the keyboard. `field` and
// `context` name the held field (none: the next field that takes the focus holds).
struct ImeHold {
    bool held;
    ImeField field;
    const void* context;
};
inline void ime_hold_take(ImeHold* hold, bool held, ImeField field, const void* context) noexcept {
    *hold = {held, held ? field : ImeField::none, context};
}
// The focus went to `field` (`context` its text input): another field ends the hold; the held field's return (its new
// document after a send included) keeps it, and so does no field, which the media sheet's add button leaves while its
// emoji button gives the composer's focus back with the expression keyboard up.
inline void ime_hold_focus(ImeHold* hold, ImeField field, const void* context) noexcept {
    if (field == ImeField::none) return;
    hold->held = hold->held && (hold->field == ImeField::none || (field == hold->field && context == hold->context));
    hold->field = hold->held ? field : ImeField::none;
    hold->context = context;
}

}
