// The adapter's calls into the client (android/java: MainActivity, InsetsAnimation, Editor, Connection, BackAnimation)
// and the client's calls back, all on the main thread:
// - the input connection: the soft keyboard edits the focused field through the text store (secure_text_store_ime_*),
//   reads the text around the caret from it, and is told of the selection, the composition and another field;
// - back: the system's back (the key, the gesture and Android 14's predictive progress) drives the touch shell's back,
//   and the callback is registered only while the shell can go back;
// - the insets: the system bars, the cutout and the keyboard, the keyboard's rise and fall frame by frame;
// - the answers to the permission requests by request code: 1 the notifications', 3 the camera's, 4 the call's
//   microphone and camera, 5 the media sheet's;
// - the keyboard's images and GIFs (commitContent), attached to the composer.
#include "../account/login/ui.hpp"
#include "../chat/composer/attachments.hpp"
#include "../chat/composer/input.hpp"
#include "../chat/composer/text_form.hpp"
#include "../chat/composer/text_input.hpp"
#include "../chat/composer/text_input_state.hpp"
#include "../chat/threads/forum_form.hpp"
#include "../shell/state.hpp"
#include "../shell/touch_shell.hpp"
#include "../shell/window_runtime.hpp"
#include "../shell/window_state.hpp"
#include "android.hpp"
#include "editor_info.hpp"
#include "media_sheet.hpp"
#include "permissions.hpp"
#include "maicord/core/android/jni_scope.hpp"
#include "maicord/core/log_event.hpp"
#include "maicord/core/time.hpp"
#include "maicord/os/wait.hpp"
#include "maicord/platform/capture/camera_capture.hpp"
#include "maicord/platform/desktop/clipboard_attachment.hpp"
#include "maicord/platform/desktop/notifications.hpp"
#include "maicord/render/d3d11/renderer.hpp"
#include "maicord/ui/chat/threads/forum_post_scene.hpp"
#include "maicord/ui/text/secure_text_store.hpp"

namespace maicord::app_detail {
namespace {

// WindowInsets.Type.ime().
constexpr jint kInsetsTypeIme = 0x8;
// The most text the keyboard reads at once around the caret (it asks for about 1,000 units).
constexpr u32 kTextUnits = 2048;

struct Adapter {
    jmethodID restart, show, update, back;
    ImeField field;
    TextInputTarget target; // the field the input connection is for
    jint told[4];           // the selection and the composition (-1, -1 for none) the input method has
    bool batch;             // the input method's batch is open: it is told at its end
    bool tapped;            // a tap since the last turn: a keyboard the user hid comes back
    ImeHold hold;           // the client hid the keyboard over the field, which keeps the focus (soft input)
    bool back_registered, ime_moving;
    bool up;                // the keyboard is up (the laid-out insets)
    bool asked;             // the last restart or show asked the input method for the keyboard (no hide since)
    bool page;              // the field lies on the shell's pages (application_android_page_field)
    // The window lost the focus (another app, the notification shade) with a field: the field keeps its focus and the
    // connection, and the keyboard comes back with the window if it was up then (restore), as in Discord's app.
    bool away, restore;
    u64 back_by_us; // with the focus back, how long the field has to come back
    jint insets[5]; // as last laid out: the bars' edges and the keyboard's bottom inset
    jint keyboard;  // the keyboard's bottom inset last applied, laid out or at a frame of its animation
    u32 laid_dpi;   // the DPI they were laid out in (0: none yet)
};
Adapter g;
// The bottom inset (pixels) of the last laid-out insets with the keyboard shown: kept after it hides and across
// activities.
jint g_keyboard_px;

// The renderer's DPI, which the touch shell lays out in.
u32 layout_dpi() noexcept { return g_app.renderer.dpi ? g_app.renderer.dpi : 96; }

// A password field: the sign-in password, a backup code of the sign-in (application_synchronize_login_view keeps text
// services off it, as off a password) or a dialog's (text_form.hpp). Its edit takes no input method, so the keyboard's
// text goes to it as characters and its deletions as Backspace.
bool password_focused() noexcept {
    const SecureEdit* edit = application_active_login_edit();
    return edit == &g_app.login.password ||
           (edit == &g_app.login.mfa && g_app.login.mfa_type == UserAuthMfaType::backup) ||
           application_text_form_secret_focused();
}

// What the input connection edits (editor_info.hpp: ImeField): the sign-in name and a code by their scope; a field of
// the composer's text input by its kind (the message, a search field, a Settings editor: application_composer_text_
// input_field); a forum post's title, then its body; any other field (a form's) is one line of text. A password's
// edit never shows its text to a keyboard.
ImeField focused(SecureTextImeField* field, TextInputSelection* selection) noexcept {
    if (!secure_text_store_ime_field(field) ||
        text_input_selection(field->target, selection) == TextInputResult::invalid_input)
        return !password_focused() ? ImeField::none
               : application_active_login_edit() == &g_app.login.mfa ? ImeField::backup_code
                                                                      : ImeField::password;
    if (field->scope != SecureTextInputScope::text)
        return field->scope == SecureTextInputScope::login_name ? ImeField::email : ImeField::number;
    if (g_app.composer_text_input && field->target == g_app.composer_text_input->target)
        return application_composer_text_input_field();
    if (!g_app.text_form && application_forum_form_active())
        return forum_post_focused(*application_forum_form_scene()).element == ForumPostElement::body ? ImeField::lines
                                                                                                     : ImeField::next;
    return ImeField::text;
}

// The selection and the composition as InputMethodManager.updateSelection takes them.
void positions(ImeField kind, const SecureTextImeField& field, const TextInputSelection& selection, jint* out) noexcept {
    const bool text = kind != ImeField::none && !ime_characters_only(kind);
    const bool composing = field.start != field.end;
    out[0] = text ? static_cast<jint>(minimum(selection.anchor, selection.caret)) : 0;
    out[1] = text ? static_cast<jint>(maximum(selection.anchor, selection.caret)) : 0;
    out[2] = text && composing ? static_cast<jint>(field.start) : -1;
    out[3] = text && composing ? static_cast<jint>(field.end) : -1;
}

// The keyboard lifts the pages only for a field on them (application_android_page_field): the text input going to a
// field of another place lays them out again while the keyboard shows. With no field the keyboard is the last field's
// on its way down, and the pages it lifted ride it down.
void track_page(ImeField kind, const TextInputTarget& target) noexcept {
    const bool page = kind == ImeField::none ? g.page
                                             : g_app.composer_text_input && target == g_app.composer_text_input->target &&
                                                   application_composer_text_input_page();
    if (page == g.page) return;
    g.page = page;
    if (g.keyboard) application_touch_shell_relayout();
}

// Tells the input method what changed: another field, or text the client changed itself (not a key), restarts the
// input connection; a moved selection or composition is an update. Registers back while the shell can go back.
void synchronize() noexcept {
    JNIEnv* env = jni_env();
    if (!g.restart || !env) return;
    const jobject activity = jni_activity();
    SecureTextImeField field{};
    TextInputSelection selection{};
    ImeField kind = focused(&field, &selection);
    // A send clears the composer into a new document, which the composer's text input binds only at its next key or
    // sync: until then its field has no text input, and the field would let its focus go and hide the keyboard. The
    // text input binds the field's new document first, so the connection restarts for it and the keyboard stays up.
    if (kind == ImeField::none && g.field != ImeField::none) {
        application_composer_text_input_synchronize();
        kind = focused(&field, &selection);
    }
    jint now[4];
    positions(kind, field, selection, now);
    // Away: nothing changes until the window is back and its field with it (the text input is the window's focus).
    bool returning = false;
    if (g.away) {
        const u64 now_us = static_cast<u64>(clock_now()) / 1000;
        if (!application_window_keyboard_focus() || (kind == ImeField::none && now_us < g.back_by_us))
            return;
        g.away = false;
        returning = true;
    }
    // The focused field's page left the front, or the field lost the text input under a sheet without a field: it lets
    // the focus go (touch_text_focus_leaves) and the keyboard hides until the user taps a field (not the tap that left).
    if (application_touch_shell_text_leaves(kind != ImeField::none)) {
        application_android_text_leave();
        g.tapped = false;
    }
    // The window keeps the keyboard down as it comes back (SOFT_INPUT_STATE_ALWAYS_HIDDEN): the field's comes back
    // here when it was up.
    const bool show = kind != ImeField::none && !g.hold.held && (!returning || g.restore);
    if (kind != g.field || !(field.target == g.target) || field.stale) {
        // New text in the same field (a send, a paste from a menu) keeps the keyboard as it is, as an EditText's setText
        // does: a keyboard the user hid stays down until a tap on the field, as in Discord's app.
        const bool kept =
            kind == g.field && field.target.context == g.target.context && !g.up && !g.tapped && !returning;
        // Another field ends a hold of the keyboard, and no field keeps it for the held field's return (ime_hold_focus).
        ime_hold_focus(&g.hold, kind, field.target.context);
        g.field = kind;
        g.target = field.target;
        track_page(kind, field.target);
        secure_text_store_ime_known();
        copy_bytes(g.told, now, sizeof(now));
        g.asked = show && !kept;
        env->CallVoidMethod(activity, g.restart, static_cast<jboolean>(g.asked));
    } else if ((g.tapped || (returning && g.restore)) && show) {
        g.asked = true;
        env->CallVoidMethod(activity, g.show, static_cast<jboolean>(true));
    }
    g.tapped = false;
    if (!g.batch && !bytes_equal(now, g.told, sizeof(now))) {
        copy_bytes(g.told, now, sizeof(now));
        env->CallVoidMethod(activity, g.update, now[0], now[1], now[2], now[3]);
    }
    const bool back = application_touch_shell_can_go_back();
    if (back != g.back_registered) {
        g.back_registered = back;
        env->CallVoidMethod(activity, g.back, static_cast<jboolean>(back));
    }
}

// After an edit of the input method (the store has the field's text as the connection's). The input method calls
// from the activity's looper, outside the client's turn: the loop sleeps until something wakes it (with the device's
// animations removed no caret blink does), so the edit wakes it for the turn that draws the field's new text.
jboolean edited(bool done) noexcept {
    synchronize();
    loop_wake();
    return done;
}

// The password takes what the keyboard types as the window's character and key events.
void dispatch(WindowEvent event) noexcept {
    WindowEventResult result{};
    event.time_ms = static_cast<u32>(clock_monotonic_milliseconds());
    application_window_event(event, &result);
}

// The connection is for the field focused now: when the system asks before the client has one (a new activity whose
// window focus is not handled yet), the next turn restarts the connection for the field that comes.
jboolean start_input(JNIEnv* env, jclass, jobject info) {
    SecureTextImeField field{};
    TextInputSelection selection{};
    const ImeField kind = focused(&field, &selection);
    g.field = kind;
    track_page(kind, field.target);
    if (kind == ImeField::none) return false;
    g.target = field.target;
    secure_text_store_ime_known();
    positions(kind, field, selection, g.told);
    const jint* now = g.told;
    const ImeEditorInfo editor = ime_editor_info(kind);
    const jclass type = env->GetObjectClass(info);
    env->SetIntField(info, env->GetFieldID(type, "inputType", "I"), editor.input_type);
    env->SetIntField(info, env->GetFieldID(type, "imeOptions", "I"), editor.ime_options);
    env->SetIntField(info, env->GetFieldID(type, "initialSelStart", "I"), now[0]);
    env->SetIntField(info, env->GetFieldID(type, "initialSelEnd", "I"), now[1]);
    // A field of text and the message take the keyboard's images and GIFs (commitContent); a search field, the sign-in
    // fields and the password do not.
    if (kind == ImeField::text || kind == ImeField::next || kind == ImeField::lines || kind == ImeField::message) {
        const jclass string_type = env->FindClass("java/lang/String");
        const jobjectArray types = env->NewObjectArray(2, string_type, env->NewStringUTF("image/*"));
        env->SetObjectArrayElement(types, 1, env->NewStringUTF("video/*"));
        env->SetObjectField(info, env->GetFieldID(type, "contentMimeTypes", "[Ljava/lang/String;"), types);
        env->DeleteLocalRef(string_type);
    }
    env->DeleteLocalRef(type);
    return true;
}

jstring text(JNIEnv* env, jclass, jint part, jint length) {
    SecureTextImeField field{};
    TextInputSelection selection{};
    u32 total = 0;
    if (focused(&field, &selection) == ImeField::none || !field.target ||
        text_input_length(field.target, &total) == TextInputResult::invalid_input)
        return nullptr;
    const u32 low = minimum(selection.anchor, selection.caret), high = maximum(selection.anchor, selection.caret);
    const u32 wanted = minimum(length < 0 ? 0u : static_cast<u32>(length), kTextUnits);
    u32 from = part == 0 ? low - minimum(low, wanted) : part == 1 ? low : high;
    u32 to = part == 0 ? low : part == 1 ? high : high + minimum(wanted, total - high);
    if (part == 1 && low == high) return nullptr;
    u16 units[kTextUnits];
    u32 written = 0, next = 0;
    // A range that ends inside a surrogate pair leaves the pair out.
    if (text_input_copy(field.target, from, to, {units, kTextUnits}, &written, &next) != TextInputResult::unchanged) {
        part == 0 ? ++from : --to;
        if (text_input_copy(field.target, from, to, {units, kTextUnits}, &written, &next) != TextInputResult::unchanged)
            return nullptr;
    }
    return env->NewString(units, static_cast<jsize>(written));
}

// setComposingText and commitText (start < 0), and replaceText, which commits over [start, end) instead.
jboolean replace(JNIEnv* env, jclass, jstring value, jint new_cursor, jboolean compose, jint start, jint end) {
    const jsize count = env->GetStringLength(value);
    const jchar* units = env->GetStringChars(value, nullptr);
    if (start >= 0) {
        secure_text_store_ime_batch(true);
        secure_text_store_ime_region(0, 0);
        secure_text_store_ime_select(static_cast<u32>(start), static_cast<u32>(maximum(end, 0)));
    }
    bool done = secure_text_store_ime_replace({units, static_cast<u32>(count)}, new_cursor, compose);
    if (start >= 0) secure_text_store_ime_batch(false);
    // The password takes only committed text.
    if (!done && !compose && password_focused()) {
        for (jsize i = 0; i < count; ++i) {
            WindowEvent event{};
            event.type = EventType::character;
            event.character.unit = units[i];
            dispatch(event);
        }
        done = true;
    }
    env->ReleaseStringChars(value, units);
    return edited(done);
}

jboolean region(JNIEnv*, jclass, jint start, jint end) {
    return edited(secure_text_store_ime_region(static_cast<u32>(maximum(start, 0)), static_cast<u32>(maximum(end, 0))));
}

jboolean remove(JNIEnv*, jclass, jint before, jint after, jboolean code_points) {
    const u32 back = static_cast<u32>(maximum(before, 0));
    bool done = secure_text_store_ime_delete(back, static_cast<u32>(maximum(after, 0)), code_points);
    if (!done && password_focused()) {
        for (u32 i = 0; i < back; ++i) application_android_press(key::backspace);
        done = true;
    }
    return edited(done);
}

jboolean select(JNIEnv*, jclass, jint start, jint end) {
    return edited(secure_text_store_ime_select(static_cast<u32>(maximum(start, 0)), static_cast<u32>(maximum(end, 0))));
}

// The batch's start changes no text: the edits in it and its end wake the loop.
jboolean batch(JNIEnv*, jclass, jboolean begin) {
    g.batch = secure_text_store_ime_batch(begin);
    if (begin) synchronize();
    else edited(true);
    return g.batch;
}

// The keyboard's action key: the field's Enter (a form's accept, Settings' search, the sign-in form's next step), or Tab
// before a second field (ime_action_tabs). The word being composed goes with it; a field's new text restarts the
// connection, as an EditText's setText does.
jboolean action(JNIEnv*, jclass) {
    application_android_end_composition();
    application_android_press(ime_action_tabs(g.field) ? key::tab : key::enter);
    return edited(true);
}

// sendKeyEvent: the keyboard's Enter in the message and in lines breaks the line (ime_enter_breaks_line), down and up
// taken as one; any other key goes on to the input queue (false), as a hardware key does, and wakes the loop there.
jboolean sent_key(JNIEnv*, jclass, jint code, jint action) {
    constexpr jint kActionDown = 0; // KeyEvent.ACTION_DOWN
    if (!ime_enter_breaks_line(g.field, code)) return false;
    return edited(action != kActionDown || secure_text_store_ime_break_line());
}

// commitContent: the keyboard's image or GIF, opened while its read grant holds and attached through the composer's
// paste (clipboard_android_offer); what the paste does not take is dropped.
jboolean content(JNIEnv*, jclass, jobject info, jint flags) {
    constexpr char kInfo[] = "android/view/inputmethod/InputContentInfo";
    constexpr jint kGrantRead = 1; // InputConnection.INPUT_CONTENT_GRANT_READ_URI_PERMISSION
    bool offered = false;
    {
        JniScope jni;
        if (flags & kGrantRead) jni.call<void>(info, kInfo, "requestPermission", "()V");
        jobject uri = jni.call<jobject>(info, kInfo, "getContentUri", "()Landroid/net/Uri;");
        offered = uri && clipboard_android_offer(uri);
        if (flags & kGrantRead) jni.call<void>(info, kInfo, "releasePermission", "()V");
    }
    const bool attached = offered && application_paste_attachments();
    clipboard_android_withdraw();
    loop_wake();
    return attached;
}

// performContextMenuAction: the keyboard's own Select all, Cut, Copy and Paste (android.R.id).
jboolean menu(JNIEnv*, jclass, jint id) {
    constexpr jint kSelectAll = 0x0102001f, kCut = 0x01020020, kCopy = 0x01020021, kPaste = 0x01020022;
    const TextEditCommand command = id == kSelectAll ? TextEditCommand::select_all
                                    : id == kCut     ? TextEditCommand::cut
                                    : id == kCopy    ? TextEditCommand::copy
                                    : id == kPaste   ? TextEditCommand::paste
                                                     : TextEditCommand::none;
    return edited(command != TextEditCommand::none && application_android_text_command(command));
}

void on_back(JNIEnv*, jclass, jint phase, jfloat progress) {
    const u64 now = static_cast<u64>(clock_now()) / 1000;
    if (phase <= 1) application_touch_shell_back_progress(progress, now);
    else if (phase == 2) application_touch_shell_back_cancel(now);
    else application_touch_shell_back(now);
    synchronize();
}

// The insets come on the activity's looper, outside the client's turn: the loop sleeps until something wakes it, so
// each one wakes it for the turn that draws it (the keyboard's rise frame by frame).
void lay_out(const jint* edges) noexcept {
    g.laid_dpi = layout_dpi();
    const float scale = 96.0f / static_cast<float>(g.laid_dpi);
    g.keyboard = edges[4];
    application_touch_shell_insets(static_cast<float>(edges[0]) * scale, static_cast<float>(edges[1]) * scale,
                                   static_cast<float>(edges[2]) * scale, static_cast<float>(edges[3]) * scale,
                                   static_cast<float>(edges[4]) * scale);
    application_repaint();
    loop_wake();
}

// Laid-out insets apply at once, but while the keyboard moves: then each frame of its animation does, and its end
// applies the last laid-out ones. Laid-out insets with the keyboard shown give its height.
void on_insets(JNIEnv*, jclass, jint left, jint top, jint right, jint bottom, jint keyboard, jboolean animated) {
    const jint edges[] = {left, top, right, bottom, keyboard};
    if (!animated) {
        LogEvent("insets").field("left", static_cast<u64>(left)).field("top", static_cast<u64>(top))
            .field("right", static_cast<u64>(right)).field("bottom", static_cast<u64>(bottom))
            .field("keyboard", static_cast<u64>(keyboard)).write(LogLevel::info, "android");
        copy_bytes(g.insets, edges, sizeof(edges));
        g.up = keyboard > 0;
        if (g.up) g_keyboard_px = maximum(bottom, keyboard);
        if (g.ime_moving) return;
    }
    lay_out(edges);
}

void on_insets_animation(JNIEnv*, jclass, jint types) {
    g.ime_moving = (types & kInsetsTypeIme) != 0;
    if (!g.ime_moving) lay_out(g.insets);
}

// onRequestPermissionsResult, by the request's code: 3 is the camera's own, 4, 6 and 7 a call's or the Voice page's
// (permissions.hpp), 5 the media sheet's photos (or its camera tile), anything else the notification permission.
void on_permissions_result(JNIEnv*, jclass, jint code) {
    if (application_android_permission_answered(code)) return;
    switch (code) {
    case 3:
        camera_android_permission_answered();
        break;
    case kMediaSheetRequest:
        application_media_sheet_permissions();
        break;
    default:
        desktop_notifications_permission_answered();
        break;
    }
}

}

void application_android_adapter_start(JNIEnv* env, jclass activity) noexcept {
    // Each activity starts with no input connection, no back callback and no insets yet.
    g = {};
    const JNINativeMethod natives[] = {
        {"onPermissionsResult", "(I)V", jni_native<on_permissions_result>()},
        {"onInsets", "(IIIIIZ)V", jni_native<on_insets>()},
        {"onInsetsAnimation", "(I)V", jni_native<on_insets_animation>()},
        {"onBack", "(IF)V", jni_native<on_back>()},
        {"startInput", "(Landroid/view/inputmethod/EditorInfo;)Z", jni_native<start_input>()},
        {"text", "(II)Ljava/lang/String;", jni_native_quiet<text>()},
        {"replace", "(Ljava/lang/String;IZII)Z", jni_native_quiet<replace>()},
        {"region", "(II)Z", jni_native_quiet<region>()},
        {"delete", "(IIZ)Z", jni_native_quiet<remove>()},
        {"select", "(II)Z", jni_native_quiet<select>()},
        {"batch", "(Z)Z", jni_native_quiet<batch>()},
        {"action", "()Z", jni_native_quiet<action>()},
        {"content", "(Landroid/view/inputmethod/InputContentInfo;I)Z", jni_native_quiet<content>()},
        {"menu", "(I)Z", jni_native_quiet<menu>()},
        {"key", "(II)Z", jni_native_quiet<sent_key>()},
    };
    static constexpr JniMethod kMethods[] = {
        {"restartInput", "(Z)V", false},
        {"softInput", "(Z)V", false},
        {"updateSelection", "(IIII)V", false},
        {"backCallback", "(Z)V", false},
    };
    jmethodID methods[4];
    if (env->RegisterNatives(activity, natives, static_cast<jint>(sizeof(natives) / sizeof(natives[0]))) != kJniOk ||
        !jni_methods(env, activity, kMethods, 4, methods)) {
        jni_exception_clear(env);
        return;
    }
    g.restart = methods[0];
    g.show = methods[1];
    g.update = methods[2];
    g.back = methods[3];
}

// A new density or Zoom level applies in a turn: insets laid out before it (in the same configuration change) are laid
// out again in its DIPs.
void application_android_adapter_turn() noexcept {
    if (g.laid_dpi && g.laid_dpi != layout_dpi() && !g.ime_moving) lay_out(g.insets);
    synchronize();
}

void application_android_tapped() noexcept { g.tapped = true; }

void application_android_window_focus(bool focused) noexcept {
    // A second away (the shade over another app's return) keeps the first one's keyboard.
    if (!focused && g.field != ImeField::none && !g.away) {
        g.away = true;
        g.restore = g.up;
    }
    if (focused) g.back_by_us = static_cast<u64>(clock_now()) / 1000 + 1'000'000;
}

// Shows or hides the keyboard of the focused field. A keyboard that is down (not up, not moving, and not shown since
// the last restart or hide) needs no hide: each call is a binder round trip to the input method service, 2.7 ms of
// the expression keyboard's open on a tablet.
static void soft_input(JNIEnv* env, bool show) noexcept {
    if (!g.show || !env || g.field == ImeField::none || !(show || g.asked || g.up || g.ime_moving)) return;
    g.asked = show;
    env->CallVoidMethod(jni_activity(), g.show, static_cast<jboolean>(show));
}

void application_android_text_leave() noexcept {
    if (g_app.message_composer.focused) {
        release_message_composer_focus();
        application_request_frame();
    }
    soft_input(jni_env(), false);
}

void application_android_soft_input(bool show) noexcept {
    ime_hold_take(&g.hold, !show, g.field, g.target.context);
    soft_input(jni_env(), show);
}

void application_android_soft_input_release() noexcept {
    ime_hold_take(&g.hold, false, ImeField::none, nullptr);
}

float application_android_keyboard_height() noexcept {
    return static_cast<float>(g_keyboard_px) * 96.0f / static_cast<float>(layout_dpi());
}

bool application_android_page_field() noexcept { return g.page; }

void application_android_end_composition() noexcept {
    SecureTextImeField field{};
    if (secure_text_store_ime_field(&field) && field.start != field.end) secure_text_store_ime_region(0, 0);
}

void application_android_keyed() noexcept { secure_text_store_ime_known(); }

void application_android_press(Key key) noexcept {
    WindowEvent event{};
    event.type = EventType::key_down;
    event.key.key = key;
    dispatch(event);
    event.type = EventType::key_up;
    dispatch(event);
}

}
