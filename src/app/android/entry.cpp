// The entry of libmaicord.so and the activity's lifecycle. NativeActivity calls ANativeActivity_onCreate on the main
// thread inside Activity.onCreate, before the activity has a window: the whole start (data paths, the startup shell,
// the GPU device, the account prestart, the window and the UI) runs there, and the first frame is drawn and swapped
// before onNativeWindowRedrawNeeded returns, which is when the system takes the splash away.
//
// The application's loop (shell/main.cpp) runs a turn at a time on the main thread's looper, which must return to the
// framework between turns: each turn ends with the next wait, whose waitables (and the loop's own wake, which input,
// posts and the window's callbacks set) are watched as looper descriptors, its timeout as a timer descriptor.
//
// The client outlives its activity: a destroyed activity leaves it running without a window (on_destroy), and the next
// activity of the process takes it over instead of starting it again. Stay connected's service can start it without an
// activity too (on_start_client: the process ended while the service ran), and the first activity then takes it over.
#include "../settings/settings.hpp"
#include "../shell/application_startup_shell.hpp"
#include "../shell/run.hpp"
#include "../shell/shutdown_metrics.hpp"
#include "../shell/state.hpp"
#include "../shell/window.hpp"
#include "../update/android/install.hpp"
#include "../update/updates.hpp"
#include "android.hpp"
#include "call.hpp"
#include "stay_connected.hpp"
#include "media_sheet.hpp"
#include "maicord/app/shell/processor_check.hpp"
#include "maicord/core/android/jni.hpp"
#include "maicord/core/data_path.hpp"
#include "maicord/core/heap.hpp"
#include "maicord/core/log.hpp"
#include "maicord/core/log_event.hpp"
#include "maicord/core/time.hpp"
#include "maicord/gpu/api.hpp"
#include "maicord/gpu/gles/backend.hpp"
#include "maicord/platform/capture/screen_capture.hpp"
#include "maicord/platform/desktop/file_picker.hpp"
#include "maicord/platform/desktop/shell_open.hpp"
#include "maicord/platform/window/android.hpp"
#include "maicord/render/d3d11/renderer.hpp"
#include "maicord/sys/android/log.hpp"
#include "maicord/sys/android/window.hpp"
#include "maicord/sys/linux/calls.hpp"

namespace maicord {
namespace {

using namespace app_detail;

// The descriptors on the looper: the loop's wake, the timeout's timer and the turn's waitables.
constexpr u32 kWatchCapacity = kWaitMaximumCount + 2;
int g_watched[kWatchCapacity];
u32 g_watched_count;
// waitable_closes() at the last watch: a close since then renews every registration.
u32 g_closes;
Waitable g_timer;
// The armed timer's deadline in the loop's tick (clock_monotonic_milliseconds); 0 when disarmed.
u64 g_timer_due_ms;
bool g_started, g_turning;
// The activity whose callbacks drive the client: the newest. A start that clears the task (FLAG_ACTIVITY_CLEAR_TASK)
// creates the next activity before the last one stops and is destroyed; the last one's stop, focus and window
// callbacks then must not hide, unfocus or take the window of the client the next one shows.
ANativeActivity* g_activity;
// The longest onStop waits for the writes it starts.
constexpr u32 kStopWriteWaitMs = 100;

void run_turn() noexcept;

int on_ready(int fd, int, void*) noexcept {
    if (fd == waitable_descriptor(g_timer)) {
        wait_one(g_timer, 0);
        g_timer_due_ms = 0;
    }
    run_turn();
    return 1;
}

bool contains(const int* list, u32 count, int fd) noexcept {
    for (u32 i = 0; i < count; ++i)
        if (list[i] == fd) return true;
    return false;
}

void watch(const ApplicationWait& wait) noexcept {
    int wanted[kWatchCapacity];
    u32 count = 0;
    wanted[count++] = waitable_descriptor(loop_wake_waitable());
    wanted[count++] = waitable_descriptor(g_timer);
    // The frame clock is not watched: its permit is a flag that the vsync callback sets on this thread, and the callback
    // wakes the loop (window/android/frame.cpp). A wait for the clock has a vsync callback coming: only a callback grants
    // the permit, and a turn that took it without a present asked for none.
    const Waitable clock =
        g_app.renderer_ready ? gpu_frame_clock_waitable(&g_app.renderer.graphics.surface) : nullptr;
    bool clock_wanted = false;
    for (u32 i = 0; i < wait.count; ++i) {
        if (clock && wait.handles[i] == clock) {
            clock_wanted = true;
            continue;
        }
        const int fd = waitable_descriptor(wait.handles[i]);
        if (fd >= 0 && !contains(wanted, count, fd)) wanted[count++] = fd;
    }
    if (clock_wanted) window_android_request_vsync();
    ALooper* looper = ALooper_forThread();
    for (u32 i = 0; i < g_watched_count; ++i)
        if (!contains(wanted, count, g_watched[i])) ALooper_removeFd(looper, g_watched[i]);
    // A waitable closed since the last turn (a Gateway worker that restarts closes its event and makes a new one) can
    // leave its number to a new descriptor that the looper does not watch: the registration went with the closed one.
    // After a close every descriptor is added again, which the looper takes as a new registration of a known number.
    const u32 closes = waitable_closes();
    const bool renew = closes != g_closes;
    g_closes = closes;
    for (u32 i = 0; i < count; ++i)
        if (renew || !contains(g_watched, g_watched_count, wanted[i]))
            ALooper_addFd(looper, wanted[i], kLooperPollCallback, kLooperEventInput, on_ready, nullptr);
    for (u32 i = 0; i < count; ++i) g_watched[i] = wanted[i];
    g_watched_count = count;
    // The loop's timeout, or sooner the gesture recognizer's (a long press fires without a new touch) or a deferred
    // accessibility snapshot's.
    u32 timeout_ms = minimum(wait.timeout_ms, application_android_accessibility_wait_ms());
    if (const u64 deadline = application_android_gesture_deadline_us()) {
        const u64 now = static_cast<u64>(clock_now()) / 1000;
        const u64 gesture_ms = deadline > now ? (deadline - now + 999) / 1000 : 0;
        timeout_ms = gesture_ms < timeout_ms ? static_cast<u32>(gesture_ms) : timeout_ms;
    }
    const u64 due_ms = timeout_ms == 0xFFFFFFFFu ? 0 : clock_monotonic_milliseconds() + timeout_ms;
    if (due_ms == g_timer_due_ms) return;
    g_timer_due_ms = due_ms;
    if (due_ms == 0) timer_cancel(g_timer);
    else timer_arm(g_timer, timeout_ms, 0);
}

[[noreturn]] void stop(int exit_code) noexcept {
    if (g_started) exit_code = application_stop();
    sys_exit_group(exit_code);
}

// The GPU device's worker, which application_start's renderer waits for: started before the rest of the start
// (start_process starts it on the other systems), so the driver loads while the JNI reads and the account start run.
// The library's load starts it (JNI_OnLoad, from MainActivity's class initializer or StayService), before the
// activity's onCreate; a start of the client starts it when that load did not, or when a start without the client
// released it.
bool g_prestarted;

void prestart_renderer() noexcept {
    if (g_prestarted) return;
    g_prestarted = true;
    application_platform_window_prepare();
    renderer_prestart();
}

void run_turn() noexcept {
    if (!g_started || g_turning) return;
    g_turning = true;
    const u64 now = static_cast<u64>(clock_now()) / 1000;
    const u64 deadline = application_android_gesture_deadline_us();
    if (deadline && now >= deadline) application_android_gesture_tick(deadline);
    application_android_system_settings_turn();
    if (!application_turn()) stop(0);
    application_android_adapter_turn();
    application_android_autofill_turn();
    application_android_share_turn();
    application_android_touch_text_turn(now);
    application_media_sheet_turn();
    application_android_accessibility_turn();
    application_android_stay_turn();
    watch(application_wait());
    g_turning = false;
}

// In front again: a Gateway socket the system cut while the app was stopped (or frozen) reconnects at once, and the
// animation scales changed in the meantime apply.
void on_start(ANativeActivity* activity) {
    if (activity != g_activity) return;
    window_android_set_visible(true);
    application_android_system_settings_motion();
    if (g_started && g_app.account.instance) account_module_gateway_connect_now(g_app.account.instance);
}

// After onStop returns the process may end at any time without a desktop exit (on Android 14 it is frozen 10 s after it
// becomes cached): what must survive is saved now, and the client keeps running. The startup shell and the account
// image are captured first, then the drafts commit and the preferences writer's last write is waited for. Together
// they wait at most kStopWriteWaitMs.
void on_stop(ANativeActivity* activity) {
    if (activity != g_activity) return;
    if (g_started) {
        const u64 deadline = clock_monotonic_milliseconds() + kStopWriteWaitMs;
        const auto left = [deadline]() noexcept {
            const u64 now = clock_monotonic_milliseconds();
            return now < deadline ? static_cast<u32>(deadline - now) : 0u;
        };
        application_startup_shell_flush(left());
        application_persist_drafts_on_exit();
        if (!application_preferences_flush(left()))
            log_write(LogLevel::warning, "android", "stop_preferences_write_pending");
    }
    window_android_set_visible(false);
    application_android_stay_hidden();
}

// The activity goes (finished, or its task swiped out of the recent apps): the client runs on without a window. Stay
// connected's service holds its session, or else the process stays cached until the system needs the memory, and the
// next activity takes the client over (ANativeActivity_onCreate). A desktop exit's saving runs only when the loop ends.
// An activity the next one replaced takes only its own accessibility listeners with it.
void on_destroy(ANativeActivity* activity) {
    application_android_accessibility_stop(activity->clazz);
    if (activity != g_activity) {
        log_write(LogLevel::info, "android", "replaced_activity_destroyed");
        return;
    }
    g_activity = nullptr;
    window_android_start(nullptr, 0, 0);
    log_write(LogLevel::info, "android", "activity_destroyed");
}

// The adapter sees the window go before the window backend does: a field keeps its focus, and its keyboard if it was up.
void on_focus(ANativeActivity* activity, int focused) {
    if (activity != g_activity) return;
    application_android_window_focus(focused != 0);
    window_android_set_focus(focused != 0);
}

void on_window_created(ANativeActivity* activity, ANativeWindow* window) {
    if (activity != g_activity) return;
    window_android_set_native_window(window);
    if (!g_app.renderer_ready) return;
    // A device recovery makes its surface on the renderer's window: the current one, not the window it started on.
    g_app.renderer.window = window;
    if (!gpu_ok(gpu_surface_set_window(&g_app.renderer.graphics.surface, window)))
        log_write(LogLevel::error, "android", "window_surface_failed");
}

void on_window_resized(ANativeActivity* activity, ANativeWindow* window) {
    if (activity == g_activity) window_android_set_native_window(window);
}

// The system shows the window once this returns: the frame of its current state is swapped first. A permit is
// granted, as a resize paints at once: the vsync callback that would grant it cannot run while this waits.
void on_redraw_needed(ANativeActivity* activity, ANativeWindow* window) {
    if (activity != g_activity) return;
    window_android_set_native_window(window);
    if (!g_app.renderer_ready) return;
    application_repaint();
    gpu_surface_frame_callback(&g_app.renderer.graphics.surface);
    const u32 presents = application_android_presents();
    u32 turn = 0;
    while (turn < 16 && application_android_presents() == presents) {
        run_turn();
        ++turn;
    }
    LogEvent("redraw").field("turns", turn).field("swapped", application_android_presents() - presents)
        .write(LogLevel::info, "android");
}

// Only the window the client draws on: the last activity's window can go after the next one's came, and the client's
// surface is on the new one then.
void on_window_destroyed(ANativeActivity*, ANativeWindow* window) {
    if (window != window_surface_native(g_app.window)) return;
    if (g_app.renderer_ready) {
        g_app.renderer.window = nullptr;
        gpu_surface_set_window(&g_app.renderer.graphics.surface, nullptr);
    }
    window_android_set_native_window(nullptr);
}

void on_input_queue_created(ANativeActivity* activity, AInputQueue* queue) {
    if (activity == g_activity) window_android_set_input_queue(queue);
}

// Any activity's queue, as the queue's release follows: the one on the looper is detached (a replaced activity's was
// detached when the next one's came).
void on_input_queue_destroyed(ANativeActivity*, AInputQueue* queue) {
    window_android_input_queue_destroyed(queue);
}

void on_configuration_changed(ANativeActivity* activity) {
    if (activity != g_activity) return;
    window_android_configuration_changed();
    application_android_system_settings_configuration();
}

void on_low_memory(ANativeActivity*) {
    log_write(LogLevel::warning, "android", "low_memory");
    heap_trim();
}

// MainActivity.onActivityResult: the answer of an activity started for a result, by its request code.
void on_result(JNIEnv*, jclass, jint request, jint result, jobject data) {
    switch (request) {
    case kCaptureConsentRequest:
        capture_android_result(result, data);
        break;
    case kNativeFilePickerRequest:
        native_file_picker_android_result(result, data);
        break;
    case kMediaSheetRequest:
        application_media_sheet_captured(result);
        break;
    case kUpdateInstallPermissionRequest:
        application_updates_install_permission();
        break;
    }
}

// What the activity's Java side knows and the NDK does not: the cache directory and the window's size, and the
// adapter's natives (adapter.cpp, onResult here, onOpen's route in share.cpp). A string path is copied by
// data_path_set_roots.
void read_activity(ANativeActivity* activity, u32* width, u32* height) noexcept {
    JniScope jni; // its frame frees the local references below
    JNIEnv* env = activity->env;
    jclass type = env->GetObjectClass(activity->clazz);
    application_android_adapter_start(env, type);
    application_android_autofill_start(env, type);
    application_android_call_natives(env, type);
    application_android_accessibility_start(env, type);
    application_android_system_settings_start(env, type);
    // A screen share runs under the call's foreground service (with the mediaProjection type).
    capture_android_set_foreground(application_android_call_share);
    const JNINativeMethod natives[] = {
        {"onResult", "(IILandroid/content/Intent;)V", jni_native<on_result>()}};
    if (env->RegisterNatives(type, natives, 1) != kJniOk) jni_exception_clear(env);
    application_android_share_start();
    jstring path = jni.call<jstring>(jni.call<jobject>(activity->clazz, "android/content/Context", "getCacheDir",
                                                       "()Ljava/io/File;"),
                                     "java/io/File", "getAbsolutePath", "()Ljava/lang/String;");
    const char* text = path ? env->GetStringUTFChars(path, nullptr) : nullptr;
    data_path_set_roots(activity->internalDataPath, text);
    if (text) env->ReleaseStringUTFChars(path, text);
    // WindowManager.getCurrentWindowMetrics().getBounds(): the size the window will have.
    jobject manager = jni.call<jobject>(activity->clazz, "android/app/Activity", "getWindowManager",
                                        "()Landroid/view/WindowManager;");
    jobject metrics = jni.call<jobject>(manager, "android/view/WindowManager", "getCurrentWindowMetrics",
                                        "()Landroid/view/WindowMetrics;");
    jobject bounds = jni.call<jobject>(metrics, "android/view/WindowMetrics", "getBounds", "()Landroid/graphics/Rect;");
    *width = static_cast<u32>(jni.call<jint>(bounds, "android/graphics/Rect", "width", "()I"));
    *height = static_cast<u32>(jni.call<jint>(bounds, "android/graphics/Rect", "height", "()I"));
}

// The process's data paths, the display's size and the configuration of the application's assets, read from a
// Context: what read_activity reads from an activity, for a start without one.
bool read_context(JNIEnv* env, jobject context) noexcept {
    static jobject assets;
    JniScope jni;
    const char* kContext = "android/content/Context";
    jstring paths[2] = {};
    const char* getters[2] = {"getFilesDir", "getCacheDir"};
    for (u32 i = 0; i < 2; ++i)
        paths[i] = jni.call<jstring>(jni.call<jobject>(context, kContext, getters[i], "()Ljava/io/File;"),
                                     "java/io/File", "getAbsolutePath", "()Ljava/lang/String;");
    jobject metrics = jni.call<jobject>(jni.call_static("android/content/res/Resources", "getSystem",
                                                        "()Landroid/content/res/Resources;"),
                                        "android/content/res/Resources", "getDisplayMetrics",
                                        "()Landroid/util/DisplayMetrics;");
    const jclass type = metrics ? jni.type("android/util/DisplayMetrics") : nullptr;
    const jfieldID width = type ? env->GetFieldID(type, "widthPixels", "I") : nullptr;
    const jfieldID height = width ? env->GetFieldID(type, "heightPixels", "I") : nullptr;
    jobject manager = jni.call<jobject>(context, kContext, "getAssets", "()Landroid/content/res/AssetManager;");
    if (!paths[0] || !paths[1] || !height || !manager || !jni.ok()) return false;
    const char* files = env->GetStringUTFChars(paths[0], nullptr);
    const char* cache = env->GetStringUTFChars(paths[1], nullptr);
    if (files && cache) data_path_set_roots(files, cache);
    if (files) env->ReleaseStringUTFChars(paths[0], files);
    if (cache) env->ReleaseStringUTFChars(paths[1], cache);
    if (!assets) assets = env->NewGlobalRef(manager);
    window_android_start_without_activity(AAssetManager_fromJava(env, assets),
                                          static_cast<u32>(env->GetIntField(metrics, width)),
                                          static_cast<u32>(env->GetIntField(metrics, height)));
    return files && cache;
}

// The client's start, after the process's data paths and the window backend are set: the loop's timer, the settings
// the pickers and links read before the account starts (file_picker.hpp: Data Saving Mode and Video Uploads;
// shell_open.hpp: Web Browser), the application and the loop's first wait.
void start_client() noexcept {
    g_timer = timer_create_waitable(false, false);
    native_file_picker_android_preferences(&g_app.preferences.data_saving, &g_app.preferences.video_uploads);
    desktop_open_android_preferences(&g_app.preferences.external_browser);
    if (const int failed = application_start()) {
        log_u64(LogLevel::error, "android", "start_failed", static_cast<u64>(failed));
        stop(failed);
    }
    g_started = true;
    watch(application_wait());
}

// StayService.onStartClient: the service started again without the client's notification (by the system after the
// process ended, at boot or after an update). When Stay connected wants it, the client starts as onCreate starts it,
// without the activity: no window and no surface until an activity comes (as after on_destroy). The service's
// notification comes back.
jobject on_start_client(JNIEnv* env, jclass, jobject context) {
    if (!g_started && !processor_too_old()) {
        jni_initialize_context(env, context);
        if (read_context(env, context) && application_android_stay_restart_begin()) {
            prestart_renderer();
            start_client();
            log_write(LogLevel::info, "android", "started_without_activity");
        }
    }
    if (!g_started && g_prestarted) {
        g_prestarted = false;
        renderer_prestart_cancel();
    }
    return jni_context() ? application_android_stay_restart(env) : nullptr;
}

}
}

extern "C" [[gnu::visibility("default")]] void ANativeActivity_onCreate(ANativeActivity* activity, void*, size_t) {
    using namespace maicord;
    // Before any other code: the adapter shows the reason in a dialog, whose OK ends the activity.
    if (processor_too_old()) {
        __android_log_write(kAndroidLogError, "MaiCord", "MaiCord cannot start: " MAICORD_PROCESSOR_TOO_OLD);
        JNIEnv* env = activity->env;
        const jclass type = env->GetObjectClass(activity->clazz);
        const jstring reason = env->NewStringUTF("MaiCord cannot start: " MAICORD_PROCESSOR_TOO_OLD);
        env->CallVoidMethod(activity->clazz, env->GetMethodID(type, "refuse", "(Ljava/lang/String;)V"), reason);
        return;
    }
    if (!g_started) prestart_renderer();
    jni_initialize(activity);
    g_activity = activity;
    u32 width = 0, height = 0;
    read_activity(activity, &width, &height);
    ANativeActivityCallbacks& callbacks = *activity->callbacks;
    callbacks.onStart = on_start;
    callbacks.onStop = on_stop;
    callbacks.onDestroy = on_destroy;
    callbacks.onWindowFocusChanged = on_focus;
    callbacks.onNativeWindowCreated = on_window_created;
    callbacks.onNativeWindowResized = on_window_resized;
    callbacks.onNativeWindowRedrawNeeded = on_redraw_needed;
    callbacks.onNativeWindowDestroyed = on_window_destroyed;
    callbacks.onInputQueueCreated = on_input_queue_created;
    callbacks.onInputQueueDestroyed = on_input_queue_destroyed;
    callbacks.onConfigurationChanged = on_configuration_changed;
    callbacks.onLowMemory = on_low_memory;
    window_android_start(activity, width, height);
    // A new activity for the running client (the last one was destroyed, or is still going after a start that cleared
    // the task): the looper still watches the client's descriptors, and the window, the input queue and the adapter's
    // state come with this activity.
    if (g_started) {
        log_write(LogLevel::info, "android", "activity_adopted");
        return;
    }
    start_client();
}

// System.loadLibrary from MainActivity's class initializer (before the activity's onCreate: NativeActivity's own load
// then finds the library loaded and calls no JNI_OnLoad) or from StayService (a process started without an activity):
// the GPU device's worker starts, and the service's start of the client is registered.
extern "C" [[gnu::visibility("default")]] jint JNI_OnLoad(JavaVM* vm, void*) {
    using namespace maicord;
    if (!processor_too_old()) prestart_renderer();
    JNIEnv* env = nullptr;
    if (vm->GetEnv(reinterpret_cast<void**>(&env), kJniVersion16) != kJniOk) return kJniError;
    const jclass service = env->FindClass("io/github/maj113/MaiCord/StayService");
    const JNINativeMethod natives[] = {
        {"onStartClient", "(Landroid/content/Context;)Landroid/app/Notification;", jni_native<on_start_client>()}};
    if (!service || env->RegisterNatives(service, natives, 1) != kJniOk) {
        jni_exception_clear(env);
        return kJniError;
    }
    return kJniVersion16;
}
