#pragma once

// A run of framework calls through JNI on one thread, in one local reference frame, that stops at the first failure:
// once a class or method is missing or a call throws, every later call does nothing and gives null (or zero), and the
// end of the scope clears the exception and frees every local reference. Callers check ok() or the last result only.

#include "maicord/core/android/jni.hpp"

namespace maicord {

struct JniScope {
    JNIEnv* env;
    JniScope() noexcept : env(jni_env()) {
        if (env && env->PushLocalFrame(64) != kJniOk) env = nullptr;
    }
    ~JniScope() noexcept {
        if (env) {
            jni_exception_clear(env);
            env->PopLocalFrame(nullptr);
        }
    }
    JniScope(const JniScope&) = delete;
    JniScope& operator=(const JniScope&) = delete;

    bool ok() const noexcept { return env && !env->ExceptionCheck(); }
    // A framework class (the boot class loader holds them all).
    jclass type(const char* name) noexcept { return ok() ? env->FindClass(name) : nullptr; }
    jstring text(const char* utf8) noexcept { return ok() ? env->NewStringUTF(utf8) : nullptr; }
    // The method `name` of the class `type_name` (the class also in *found when asked), or null when either is
    // missing: looked up out of line, so that a call site keeps only its call.
    [[gnu::noinline]] jmethodID method(const char* type_name, const char* name, const char* signature,
                                       jclass* found = nullptr, bool is_static = false) noexcept {
        const jclass type_found = type(type_name);
        if (found) *found = type_found;
        return !type_found ? nullptr
               : is_static ? env->GetStaticMethodID(type_found, name, signature)
                           : env->GetMethodID(type_found, name, signature);
    }
    template <class... A> jobject make(const char* type_name, const char* signature, A... arguments) noexcept {
        jclass found = nullptr;
        const jmethodID make = method(type_name, "<init>", signature, &found);
        return make ? env->NewObject(found, make, arguments...) : nullptr;
    }
    // The method `name` of `type_name` as method() finds it, kept in `cache` by the first call that finds it: for a
    // call that repeats on a loop turn, a touch or a key. A framework class stays loaded, so its method ID holds for
    // the process. A pending exception still stops the scope (null), found or not.
    [[gnu::noinline]] jmethodID cached(jmethodID& cache, const char* type_name, const char* name,
                                       const char* signature) noexcept {
        if (!ok()) return nullptr;
        jmethodID found = __atomic_load_n(&cache, __ATOMIC_RELAXED);
        if (!found) {
            found = method(type_name, name, signature);
            if (found) __atomic_store_n(&cache, found, __ATOMIC_RELAXED);
        }
        return found;
    }
    // target.method(arguments): R is void, jboolean, jint, jlong, jfloat or jobject. A null method calls nothing.
    template <class R, class... A> R invoke(jobject target, jmethodID method, A... arguments) noexcept {
        if constexpr (__is_same(R, void)) {
            if (method) env->CallVoidMethod(target, method, arguments...);
        } else {
            if (!method) return R{};
            if constexpr (__is_same(R, jboolean))
                return env->CallBooleanMethod(target, method, arguments...);
            else if constexpr (__is_same(R, jint))
                return env->CallIntMethod(target, method, arguments...);
            else if constexpr (__is_same(R, jlong))
                return env->CallLongMethod(target, method, arguments...);
            else if constexpr (__is_same(R, jfloat))
                return env->CallFloatMethod(target, method, arguments...);
            else return static_cast<R>(env->CallObjectMethod(target, method, arguments...));
        }
    }
    // target.name(arguments). A null target calls nothing.
    template <class R, class... A>
    R call(jobject target, const char* type_name, const char* name, const char* signature, A... arguments) noexcept {
        return invoke<R>(target, target ? this->method(type_name, name, signature) : nullptr, arguments...);
    }
    // call() with the method kept in `cache` (cached()): the call site's own static.
    template <class R, class... A>
    R call_cached(jmethodID& cache, jobject target, const char* type_name, const char* name, const char* signature,
                  A... arguments) noexcept {
        return invoke<R>(target, target ? cached(cache, type_name, name, signature) : nullptr, arguments...);
    }
    template <class... A>
    jobject call_static(const char* type_name, const char* name, const char* signature, A... arguments) noexcept {
        jclass found = nullptr;
        const jmethodID method = this->method(type_name, name, signature, &found, true);
        return method ? env->CallStaticObjectMethod(found, method, arguments...) : nullptr;
    }
};

// A global reference to `local` (null stays null; the second form also stops with the scope), and the release of one:
// the reference is null after.
inline jobject jni_global(JNIEnv* env, jobject local) noexcept {
    return local ? env->NewGlobalRef(local) : nullptr;
}
inline jobject jni_global(JniScope& jni, jobject local) noexcept {
    return local && jni.ok() ? jni.env->NewGlobalRef(local) : nullptr;
}
inline void jni_drop(JNIEnv* env, jobject* reference) noexcept {
    if (*reference && env) env->DeleteGlobalRef(*reference);
    *reference = nullptr;
}

// Framework calls the Android glue shares (src/core/android/jni.cpp), all on the application context. The system
// service `name` (Context.getSystemService), an explicit intent to MaiCord's `component` (android/java/io/github/
// maj113/MaiCord), and the resource id of the notifications' small icon (android/res/drawable/notification.xml: the
// mark alone, which the system tints and shows in the status bar and as the badge of a conversation's picture).
jobject jni_system_service(JniScope& jni, const char* name) noexcept;
jobject jni_own_intent(JniScope& jni, const char* component) noexcept;
// PendingIntent.<kind> ("getActivity", "getBroadcast") of `intent` with request code 0 and `flags`; null without one.
jobject jni_pending_intent(JniScope& jni, const char* kind, jobject intent, jint flags) noexcept;
jint jni_notification_icon(JniScope& jni) noexcept;
// The activity starts `intent` (Activity.startActivity, or startActivityForResult with a `request` code of 0 or more);
// false without an intent or an activity, or when the system refused it (no activity takes the intent).
bool jni_start_activity(JniScope& jni, jobject intent, jint request = -1) noexcept;
// A Notification.Builder for the notification channel `channel`, with the small icon `icon` (jni_notification_icon's).
jobject jni_notification_builder(JniScope& jni, const char* channel, jint icon) noexcept;
// The class of the app (the dotted name of one in io.github.maj113.MaiCord) from the application's class loader, which
// finds it from any thread; the framework's FindClass does not. Null, with the exception pending, when it is missing.
jclass jni_app_class(JniScope& jni, const char* name) noexcept;
// A notification channel made on `manager` (NotificationManager); `ringing` gives it the default ringtone as its sound.
void jni_create_channel(JniScope& jni, jobject manager, const char* id, const char* name, jint importance,
                        bool ringing = false) noexcept;
// The Bitmap of the image file that a file: URI (a Java string) names, null without one; and an android.app.Person with
// the name (a CharSequence), the icon made of `bitmap` when there is one, and Person.setImportant when `important`.
jobject jni_file_bitmap(JniScope& jni, jstring uri) noexcept;
jobject jni_person(JniScope& jni, jobject name, jobject bitmap, bool important) noexcept;
// A 32-bit ARGB Bitmap (Bitmap.Config.ARGB_8888) `width` x `height`, of `pixels` (ARGB words) when given.
jobject jni_argb_bitmap(JniScope& jni, i32 width, i32 height, const u32* pixels) noexcept;
// The picture of a server without an icon, as Discord draws it: `text` (its acronym, of `characters` characters) in
// white on blurple, 128 pixels square.
jobject jni_initials_bitmap(JniScope& jni, jstring text, u32 characters) noexcept;

} // namespace maicord
