#pragma once

// Android's runtime permissions through framework calls: Context.checkSelfPermission on the application context (any
// thread, with or without an activity), and Activity.requestPermissions on the activity.
// MainActivity.onRequestPermissionsResult hands each answer to src/app/android/adapter.cpp by its code.

#include "maicord/core/android/jni_scope.hpp"

namespace maicord {

// The permission is granted. A process without a VM (a shell executable) has no runtime permissions to check: true,
// and the system service decides.
[[gnu::noinline]] inline bool android_permission_granted(JniScope& jni, const char* permission) noexcept {
    if (!jni.env) return true;
    return jni.call<jint>(jni_context(), "android/content/Context", "checkSelfPermission", "(Ljava/lang/String;)I",
                          jni.text(permission)) == 0 &&
           jni.ok();
}

// Asks for the `count` permissions with the system's dialog; the answer comes to onRequestPermissionsResult with
// `code`. False without an activity or when the call failed.
[[gnu::noinline]] inline bool android_permission_request(JniScope& jni, const char* const* permissions, u32 count,
                                                         jint code) noexcept {
    const jclass text = jni.type("java/lang/String");
    const jobjectArray names = text ? jni.env->NewObjectArray(static_cast<jsize>(count), text, nullptr) : nullptr;
    for (u32 i = 0; names && i < count; ++i)
        jni.env->SetObjectArrayElement(names, static_cast<jsize>(i), jni.text(permissions[i]));
    jni.call<void>(names ? jni_activity() : nullptr, "android/app/Activity", "requestPermissions",
                   "([Ljava/lang/String;I)V", names, code);
    return names && jni_activity() && jni.ok();
}

} // namespace maicord
