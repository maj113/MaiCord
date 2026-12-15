// Frames on Android. The frame clock is Choreographer's: every present asks for the next vsync callback (one at a
// time), which reaches the GPU surface's frame permit through the frame listener, so nothing wakes while nothing
// draws. Presents that follow each other closely mean something moves: the window then asks for the display's highest
// refresh rate, and gives the choice back to the system 300 ms after the last of them.
#include "backend.hpp"
#include "maicord/core/android/jni_scope.hpp"
#include "maicord/core/log_event.hpp"
#include "maicord/core/time.hpp"
#include "maicord/os/wait.hpp"

namespace maicord::android_window {
namespace {

// Presents closer than this are motion.
constexpr i64 kMotionGapNs = 100'000'000;
constexpr i64 kReleaseMs = 300;

struct FrameRate {
    float highest;  // the display's highest refresh rate at its resolution; negative once found unknown
    bool raised;
    i64 last_present;
    Waitable release;  // a timer on the main looper
} g_rate;

// The looper runs the callback outside the loop's turn: the loop wakes to take the frame it grants, as the
// compositor's frame event is window input on Wayland.
void frame_done(int64_t frame_ns, void*) {
    g.frame_posted = false;
    g.frame_ns = frame_ns;
    if (g.frame_listener) g.frame_listener(static_cast<u32>(frame_ns / 1'000'000));
    loop_wake();
}

void lower_rate() noexcept {
    if (g_rate.raised && g.native) ANativeWindow_setFrameRate(g.native, 0, kFrameRateCompatibilityDefault);
    g_rate.raised = false;
}

// The timer is set when the rate goes up; presents since then hold the rate for the gap after the last.
int release_due(int, int, void*) noexcept {
    wait_one(g_rate.release, 0);
    const i64 still_ms = (clock_now() - g_rate.last_present) / 1'000'000;
    if (g_rate.raised && still_ms < kReleaseMs)
        timer_arm(g_rate.release, static_cast<u64>(kReleaseMs - still_ms), 0);
    else lower_rate();
    return 1;
}

// Display.getSupportedModes() through JNI: the highest refresh rate of a mode at the current mode's resolution.
float display_highest_rate() noexcept {
    JniScope jni;
    constexpr char kDisplay[] = "android/view/Display", kMode[] = "android/view/Display$Mode";
    jobject display = jni.call<jobject>(jni_activity(), "android/app/Activity", "getDisplay", "()Landroid/view/Display;");
    jobject current = jni.call<jobject>(display, kDisplay, "getMode", "()Landroid/view/Display$Mode;");
    auto* modes = static_cast<jobjectArray>(
        jni.call<jobject>(display, kDisplay, "getSupportedModes", "()[Landroid/view/Display$Mode;"));
    const jmethodID width_of = modes ? jni.method(kMode, "getPhysicalWidth", "()I") : nullptr;
    const jmethodID height_of = width_of ? jni.method(kMode, "getPhysicalHeight", "()I") : nullptr;
    const jmethodID rate_of = height_of ? jni.method(kMode, "getRefreshRate", "()F") : nullptr;
    float highest = -1;
    if (current && rate_of && jni.ok()) {
        const jint width = jni.invoke<jint>(current, width_of), height = jni.invoke<jint>(current, height_of);
        for (jsize index = 0, count = jni.env->GetArrayLength(modes); index < count && jni.ok(); ++index) {
            jobject mode = jni.env->GetObjectArrayElement(modes, index);
            const float rate = jni.invoke<jfloat>(mode, rate_of);
            if (jni.invoke<jint>(mode, width_of) == width && jni.invoke<jint>(mode, height_of) == height &&
                rate > highest)
                highest = rate;
            jni.env->DeleteLocalRef(mode);
        }
    }
    LogEvent("display_rate").field("hz", static_cast<u64>(highest > 0 ? highest : 0)).write(LogLevel::info, "window");
    return highest;
}

// A present after a still screen only records its time: the display's rates are looked up (JNI), and the release
// timer made, when the first present follows another within the motion gap.
void raise_rate(i64 now) noexcept {
    const bool motion = g_rate.last_present != 0 && now - g_rate.last_present < kMotionGapNs;
    g_rate.last_present = now;
    if (!g_rate.raised) {
        if (!motion) return;
        if (!g_rate.release) {
            g_rate.release = timer_create_waitable(false, false);
            g_rate.highest = display_highest_rate();
            if (g_rate.release)
                ALooper_addFd(ALooper_forThread(), waitable_descriptor(g_rate.release), kLooperPollCallback,
                              kLooperEventInput, release_due, nullptr);
        }
        if (!g_rate.release || g_rate.highest <= 0) return;
        g_rate.raised = ANativeWindow_setFrameRate(g.native, g_rate.highest, kFrameRateCompatibilityDefault) == 0;
        if (g_rate.raised) timer_arm(g_rate.release, static_cast<u64>(kReleaseMs), 0);
    }
}

} // namespace

void frame_window_changed() noexcept { g_rate.raised = false; }

} // namespace maicord::android_window

namespace maicord {

using namespace android_window;

// Before each present (gpu_surface_set_frame_request): the next vsync callback, and the refresh rate for motion.
// False while the activity has no window to show it in.
bool window_frame_callback_request(Window) noexcept {
    if (!g.native || !g.visible) return false;
    raise_rate(clock_now());
    window_android_request_vsync();
    return true;
}

void window_android_request_vsync() noexcept {
    if (g.frame_posted) return;
    AChoreographer_postFrameCallback64(AChoreographer_getInstance(), frame_done, nullptr);
    g.frame_posted = true;
}

i64 window_android_frame_ns() noexcept { return g.frame_ns; }

void window_set_frame_listener(Window, FrameListener listener) noexcept { g.frame_listener = listener; }

} // namespace maicord
