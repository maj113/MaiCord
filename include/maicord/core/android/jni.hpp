#pragma once

// The Java VM of the app process, for Android code that calls framework classes (src/core/android/jni.cpp). The
// entry hands it each activity (jni_initialize, on the main thread; the first before any other thread starts); from
// then on any thread gets its JNIEnv from jni_env().

#include "maicord/core/base.hpp"
#include "maicord/os/wait.hpp"
#include "maicord/sys/android/jni.hpp"
#include "maicord/sys/android/native_activity.hpp"

namespace maicord {

// Keeps the activity's VM and the activity. Main thread: at start, and again for each new activity that takes over
// the running client.
void jni_initialize(ANativeActivity* activity) noexcept;
// Keeps the VM and the application context of a process started without an activity (Stay connected's service, at
// boot or after the process ended): jni_activity() stays null until an activity comes. Main thread, once.
void jni_initialize_context(JNIEnv* env, jobject context) noexcept;
// The activity (a global reference, valid on every thread). Null before jni_initialize, and in a process started
// without one until one comes. It stays valid after its activity is destroyed, until the next activity replaces it.
jobject jni_activity() noexcept;
// The application context (a global reference): the Context of framework calls that need no activity (system
// services, intents, notifications, alarms). Null before the first jni_initialize or jni_initialize_context.
jobject jni_context() noexcept;
// This thread's JNIEnv. A thread the VM does not know is attached on its first call and detached when it ends. Null
// before jni_initialize or when the VM refuses to attach.
JNIEnv* jni_env() noexcept;
// Clears a pending Java exception. True when there was one: the call before it failed.
bool jni_exception_clear(JNIEnv* env) noexcept;
// A new global reference to the framework class `name` ("java/lang/String"), or null (the exception
// cleared, the name logged). On a thread the VM did not start, FindClass sees only the system's classes.
jclass jni_class(JNIEnv* env, const char* name) noexcept;
// Looks up `count` methods of `type` into `out`. False when one is missing (the exception cleared, its name logged).
struct JniMethod {
    const char* name;
    const char* signature;
    bool is_static;
};
bool jni_methods(JNIEnv* env, jclass type, const JniMethod* methods, u32 count, jmethodID* out) noexcept;

// The function of a JNINativeMethod: `{"onBack", "(IF)V", jni_native<on_back>()}`. Java calls it
// outside the loop's turn, so the loop wakes after it to take what it changed. Every table names its
// functions so (tools/check_jni_natives.py), or through jni_native_quiet.
template <auto F, class R, class... A> R jni_native_call(A... arguments) {
    struct Wake {
        ~Wake() { loop_wake(); }
    } wake;
    return F(arguments...);
}
template <auto F, class R, class... A> void* jni_native_entry(R (*)(A...)) noexcept {
    return reinterpret_cast<void*>(&jni_native_call<F, R, A...>);
}
template <auto F> void* jni_native() noexcept { return jni_native_entry<F>(F); }
// The function of a native that wakes the loop itself (loop_wake) when it changes something, and not when it only
// reads: the input method's calls, many for each key, of which a read or a refused key leaves a turn nothing to do.
template <auto F> void* jni_native_quiet() noexcept { return reinterpret_cast<void*>(F); }

} // namespace maicord
