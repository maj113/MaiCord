// The sign-in page and Android's Autofill framework (autofill.hpp), so that a password manager (Google Password
// Manager, Samsung Pass, Bitwarden, 1Password) offers its saved sign-in and offers to save a new one. The page draws its
// fields itself, so they are virtual children of the Editor view, which holds the input connection:
// - the structure: the framework asks the Editor for its virtual children (Editor.onProvideAutofillVirtualStructure, a
//   native here) and gets the fields that the page shows, with their hints, input types, bounds and the name's text
//   (never the password's);
// - the values: a fill (Editor.autofill, a native here) replaces the fields' text;
// - each loop turn tells the activity's AutofillManager of the field that has the text focus (notifyViewEntered and
//   notifyViewExited), of the focused field's new text (notifyValueChanged) and of the end of the page: commit after a
//   sign-in that the form sent, so that the manager offers to save, cancel otherwise.
// A keyboard that shows suggestions inline (Gboard) gets them for these fields too: the framework matches the
// keyboard's request to the focused field by the Editor's own autofill id, which the EditorInfo carries.
// Nothing here logs a field's text.
#include "autofill.hpp"
#include "android.hpp"
#include "../account/login/geometry.hpp"
#include "../account/login/input.hpp"
#include "../account/login/ui.hpp"
#include "../shell/content_point.hpp"
#include "../shell/state.hpp"
#include "maicord/core/android/jni_scope.hpp"
#include "maicord/core/log_event.hpp"

namespace maicord::app_detail {
namespace {

constexpr char kManager[] = "android/view/autofill/AutofillManager";
constexpr char kStructure[] = "android/view/ViewStructure";
constexpr char kValue[] = "android/view/autofill/AutofillValue";

struct Autofill {
    jfieldID editor_field; // MainActivity.editor
    jobject editor;        // the Editor view and the activity's AutofillManager (global references)
    jobject manager;
    AutofillField refused; // the field that autofill was off for when it took the focus: asked again for the next one
    AutofillTracker tracker;
};
Autofill g;
// The Editor class has its natives (the process keeps the class across activities).
bool g_registered;

SecureEdit* edit_of(AutofillField field) noexcept {
    LoginRuntime& login = g_app.login;
    return field == AutofillField::name ? &login.login : field == AutofillField::password ? &login.password : &login.mfa;
}

// The code field holds the security key's PIN while the key waits for it: there is no code to fill then.
UserAuthMfaType mfa_type() noexcept {
    return g_app.login.security_key_pin ? UserAuthMfaType::webauthn : g_app.login.mfa_type;
}

// The list of methods stands in for the code field.
u8 shown_fields() noexcept {
    const LoginRuntime& login = g_app.login;
    return autofill_fields(login.initialized && login.visible && g_app.renderer.login_visible && !login.mfa_list,
                           login.status, login.remote_status, login.reset_mode, mfa_type());
}

AutofillField focused_field() noexcept {
    const SecureEdit* edit = application_active_login_edit();
    const LoginRuntime& login = g_app.login;
    return edit == &login.login ? AutofillField::name
           : edit == &login.password ? AutofillField::password
           : edit == &login.mfa      ? AutofillField::code
                                     : AutofillField::none;
}

// The field's box in the window's pixels: left, top, width and height. The Editor view lies at the window's origin, so
// these are also its virtual child's bounds in the Editor.
void field_box(AutofillField field, jint* box) noexcept {
    const UiRect rectangle = login_scene_rectangle(
        g_app.login_scene, field == AutofillField::name ? LoginElement::login_field : LoginElement::password_field);
    const float scale = static_cast<float>(g_app.renderer.dpi) / 96.0f;
    POINT origin{};
    application_content_to_client(&origin);
    box[0] = origin.x + static_cast<jint>(rectangle.left * scale + 0.5f);
    box[1] = origin.y + static_cast<jint>(rectangle.top * scale + 0.5f);
    box[2] = static_cast<jint>((rectangle.right - rectangle.left) * scale + 0.5f);
    box[3] = static_cast<jint>((rectangle.bottom - rectangle.top) * scale + 0.5f);
}

// The field's text as an AutofillValue, or null for a sign-in link in the name (masked: it holds a token). The copy on
// the stack is erased.
jobject value_of(JniScope& jni, AutofillField field) noexcept {
    const SecureEdit& edit = *edit_of(field);
    // A field's UTF-16 units never outnumber its UTF-8 bytes; the password's capacity is the largest.
    u16 units[kUserAuthMaximumPasswordBytes];
    u32 count = 0, written = 0, next = 0;
    if ((field == AutofillField::name && edit.password) || !jni.ok() ||
        secure_edit_utf16_length(edit, &count) != SecureEditResult::unchanged ||
        count > kUserAuthMaximumPasswordBytes ||
        secure_edit_copy_utf16(edit, 0, count, {units, kUserAuthMaximumPasswordBytes}, &written, &next) !=
            SecureEditResult::unchanged)
        return nullptr;
    const jstring text = jni.env->NewString(units, static_cast<jsize>(written));
    secure_clear_bytes(units, written * sizeof(u16));
    return text ? jni.call_static(kValue, "forText", "(Ljava/lang/CharSequence;)Landroid/view/autofill/AutofillValue;",
                                  text)
                : nullptr;
}

// The activity's Editor view and AutofillManager, once a field takes the focus while autofill is on (a service is
// chosen and the user did not turn it off for the app). The Editor becomes important for autofill: else the
// framework's structure leaves it, and its fields, out.
bool attach(JNIEnv* env) noexcept {
    if (g.manager) return true;
    const jobject activity = jni_activity();
    if (!g_registered || !g.editor_field || !activity) return false;
    JniScope jni;
    const jobject editor = env->GetObjectField(activity, g.editor_field);
    const jobject manager = jni.call<jobject>(activity, "android/content/Context", "getSystemService",
                                              "(Ljava/lang/String;)Ljava/lang/Object;", jni.text("autofill"));
    if (!editor || !jni.call<jboolean>(manager, kManager, "isEnabled", "()Z")) return false;
    constexpr jint kImportantForAutofillYes = 1; // View.IMPORTANT_FOR_AUTOFILL_YES
    jni.call<void>(editor, "android/view/View", "setImportantForAutofill", "(I)V", kImportantForAutofillYes);
    if (!jni.ok()) return false;
    g.editor = env->NewGlobalRef(editor);
    g.manager = env->NewGlobalRef(manager);
    return true;
}

// Editor.onProvideAutofillVirtualStructure: a child for each field that the page shows. Its value is the name's text;
// the password's and the code's reach the framework only through notifyValueChanged.
void provide(JniScope& jni, jobject structure) noexcept {
    const u8 fields = shown_fields();
    const AutofillField focus = focused_field();
    const jobject parent =
        jni.call<jobject>(structure, kStructure, "getAutofillId", "()Landroid/view/autofill/AutofillId;");
    jint index = jni.call<jint>(structure, kStructure, "addChildCount", "(I)I", __builtin_popcount(fields));
    const jmethodID new_child = jni.method(kStructure, "newChild", "(I)Landroid/view/ViewStructure;");
    const jmethodID set_id = jni.method(kStructure, "setAutofillId", "(Landroid/view/autofill/AutofillId;I)V");
    const jmethodID set_type = jni.method(kStructure, "setAutofillType", "(I)V");
    const jmethodID set_hints = jni.method(kStructure, "setAutofillHints", "([Ljava/lang/String;)V");
    const jmethodID set_input = jni.method(kStructure, "setInputType", "(I)V");
    const jmethodID set_class = jni.method(kStructure, "setClassName", "(Ljava/lang/String;)V");
    const jmethodID set_focusable = jni.method(kStructure, "setFocusable", "(Z)V");
    const jmethodID set_focused = jni.method(kStructure, "setFocused", "(Z)V");
    const jmethodID set_dimens = jni.method(kStructure, "setDimens", "(IIIIII)V");
    const jmethodID set_value = jni.method(kStructure, "setAutofillValue", "(Landroid/view/autofill/AutofillValue;)V");
    const jclass string_type = jni.type("java/lang/String");
    // Services that read the class name (not only the hints) take the children for text fields.
    const jstring class_name = jni.text("android.widget.EditText");
    constexpr jint kAutofillTypeText = 1; // View.AUTOFILL_TYPE_TEXT
    for (u8 id = 1; id < static_cast<u8>(AutofillField::count) && jni.ok(); ++id) {
        const AutofillField field = static_cast<AutofillField>(id);
        if (!(fields & autofill_bit(field))) continue;
        const AutofillFieldInfo info = autofill_field_info(field, mfa_type());
        const jobject child = jni.invoke<jobject>(structure, new_child, index++);
        if (!child) return;
        const jint hint_count = info.hints[1] ? 2 : 1;
        const jobjectArray hints = jni.env->NewObjectArray(hint_count, string_type, nullptr);
        for (jint hint = 0; hint < hint_count && jni.ok(); ++hint)
            jni.env->SetObjectArrayElement(hints, hint, jni.text(info.hints[hint]));
        jint box[4];
        field_box(field, box);
        jni.invoke<void>(child, set_id, parent, static_cast<jint>(id));
        jni.invoke<void>(child, set_type, kAutofillTypeText);
        jni.invoke<void>(child, set_hints, hints);
        jni.invoke<void>(child, set_input, info.input_type);
        jni.invoke<void>(child, set_class, class_name);
        jni.invoke<void>(child, set_focusable, static_cast<jboolean>(true));
        jni.invoke<void>(child, set_focused, static_cast<jboolean>(field == focus));
        jni.invoke<void>(child, set_dimens, box[0], box[1], 0, 0, box[2], box[3]);
        if (field == AutofillField::name) {
            const jobject value = value_of(jni, field);
            if (value) jni.invoke<void>(child, set_value, value);
        }
        jni.env->DeleteLocalRef(hints);
        jni.env->DeleteLocalRef(child);
    }
}

// Editor.autofill: each value goes into its field while the page shows that field. The framework knows these values,
// so the turn does not tell them back.
void fill(JniScope& jni, jobject values) noexcept {
    constexpr char kArray[] = "android/util/SparseArray";
    const u8 fields = shown_fields();
    application_android_end_composition();
    u8 filled = 0;
    const jint count = jni.call<jint>(values, kArray, "size", "()I");
    for (jint i = 0; i < count && jni.ok(); ++i) {
        const jint id = jni.call<jint>(values, kArray, "keyAt", "(I)I", i);
        const AutofillField field = static_cast<AutofillField>(id);
        const jobject value = jni.call<jobject>(values, kArray, "valueAt", "(I)Ljava/lang/Object;", i);
        if (id <= 0 || id >= static_cast<jint>(AutofillField::count) || !(fields & autofill_bit(field)) ||
            !jni.call<jboolean>(value, kValue, "isText", "()Z"))
            continue;
        const jobject sequence = jni.call<jobject>(value, kValue, "getTextValue", "()Ljava/lang/CharSequence;");
        const jstring text = static_cast<jstring>(
            jni.call<jobject>(sequence, "java/lang/Object", "toString", "()Ljava/lang/String;"));
        if (!text || !jni.ok()) continue;
        const jsize units = jni.env->GetStringLength(text);
        const jchar* chars = jni.env->GetStringChars(text, nullptr);
        SecureEdit* edit = edit_of(field);
        if (chars && autofill_fill(edit, field, {chars, static_cast<u32>(units)})) {
            filled = static_cast<u8>(filled | autofill_bit(field));
            g.tracker.revisions[id] = edit->revision;
        }
        if (chars) jni.env->ReleaseStringChars(text, chars);
    }
    if (!filled) return;
    if (filled & autofill_bit(AutofillField::name)) application_login_prepare_identifier();
    if (filled & autofill_bit(AutofillField::code)) application_login_code_edited(&g_app.login.status);
    if (!application_refresh_login_view()) log_write(LogLevel::error, "ui", "login_text_refresh_failed");
    LogEvent("autofill_filled").field("fields", static_cast<u64>(filled)).write(LogLevel::info, "android");
}

// Editor.onProvideAutofillVirtualStructure and Editor.autofill.
void on_structure(JNIEnv*, jobject, jobject structure, jint) {
    JniScope jni;
    provide(jni, structure);
}

void on_fill(JNIEnv*, jobject, jobject values) {
    JniScope jni;
    fill(jni, values);
}

}

void application_android_autofill_start(JNIEnv* env, jclass activity) noexcept {
    // A new activity has another Editor view and AutofillManager; the last activity's session ended with it.
    jni_drop(env, &g.editor);
    jni_drop(env, &g.manager);
    g = {};
    g.editor_field = env->GetFieldID(activity, "editor", "Lio/github/maj113/MaiCord/Editor;");
    jni_exception_clear(env);
    if (g_registered) return;
    // The natives go on the Editor class before the activity makes the view, which the framework may ask then. The
    // class comes from the activity's class loader: FindClass here would search the framework's (NativeActivity's).
    JniScope jni;
    const jclass editor = jni_app_class(jni, "io.github.maj113.MaiCord.Editor");
    const JNINativeMethod natives[] = {
        {"onProvideAutofillVirtualStructure", "(Landroid/view/ViewStructure;I)V", jni_native<on_structure>()},
        {"autofill", "(Landroid/util/SparseArray;)V", jni_native<on_fill>()},
    };
    g_registered = editor && jni.ok() && env->RegisterNatives(editor, natives, 2) == kJniOk;
}

void application_android_autofill_turn() noexcept {
    const LoginRuntime& login = g_app.login;
    const bool page = login.initialized && login.visible;
    if (!g.tracker.started && !page) return;
    const u8 fields = shown_fields();
    AutofillField focus = focused_field();
    focus = fields & autofill_bit(focus) ? focus : AutofillField::none;
    JNIEnv* env = jni_env();
    if (!env) return;
    // No session yet: one starts when a field takes the focus while autofill is on, which is asked again only when the
    // focus moves.
    if (!g.tracker.started) {
        const AutofillField refused = g.refused;
        g.refused = focus;
        if (focus == AutofillField::none || focus == refused || !attach(env)) return;
        g.refused = AutofillField::none;
    }
    const u32 revisions[] = {0, login.login.revision, login.password.revision, login.mfa.revision};
    const AutofillStep step = autofill_step(&g.tracker, fields, focus, revisions, login.status, page);
    if (step.exited == AutofillField::none && step.entered == AutofillField::none &&
        step.changed == AutofillField::none && !step.commit && !step.cancel)
        return;
    JniScope jni;
    const jint exited = static_cast<jint>(step.exited), entered = static_cast<jint>(step.entered);
    if (step.exited != AutofillField::none)
        jni.call<void>(g.manager, kManager, "notifyViewExited", "(Landroid/view/View;I)V", g.editor, exited);
    if (step.entered != AutofillField::none) {
        // notifyViewEntered takes the field's bounds on the screen: the window's place on it plus the field's box.
        jint box[4];
        field_box(step.entered, box);
        jint screen[2] = {};
        const jintArray place = jni.ok() ? env->NewIntArray(2) : nullptr;
        jni.call<void>(g.editor, "android/view/View", "getLocationOnScreen", "([I)V", place);
        if (place && jni.ok()) env->GetIntArrayRegion(place, 0, 2, screen);
        const jint left = screen[0] + box[0], top = screen[1] + box[1];
        const jobject bounds = jni.make("android/graphics/Rect", "(IIII)V", left, top, left + box[2], top + box[3]);
        jni.call<void>(g.manager, kManager, "notifyViewEntered", "(Landroid/view/View;ILandroid/graphics/Rect;)V",
                       g.editor, entered, bounds);
    }
    if (step.changed != AutofillField::none) {
        const jobject value = value_of(jni, step.changed);
        if (value)
            jni.call<void>(g.manager, kManager, "notifyValueChanged",
                           "(Landroid/view/View;ILandroid/view/autofill/AutofillValue;)V", g.editor,
                           static_cast<jint>(step.changed), value);
    }
    if (step.commit) jni.call<void>(g.manager, kManager, "commit", "()V");
    if (step.cancel) jni.call<void>(g.manager, kManager, "cancel", "()V");
}

}
