#pragma once

#include "maicord/platform/window/window.hpp"
#include "maicord/sys/android/native_activity.hpp"

// The Android window backend (src/platform/window/android) as the activity glue (src/app/android) drives it:
// NativeActivity's window, input queue, visibility and configuration callbacks arrive on the main thread and are handed
// here. The window service itself is window.hpp; the services wayland.hpp names that have an Android meaning
// (window_frame_callback_request, window_set_frame_listener, the text input calls, ...) are implemented too.

namespace maicord {

// MaiCord's DPI for Android's densityDpi, so that one DIP (px * 96 / dpi) is one dp (px * 160 / densityDpi): dpi =
// densityDpi * 96 / 160, rounded. It is exact for every densityDpi that is a multiple of 5 (120, 160, 240, 320, 360,
// 400, 420, 440, 450, 480, 560, 640, ...); for others a DIP and a dp differ by under 0.2%.
constexpr u32 android_dpi(i32 density_dpi) noexcept { return static_cast<u32>((density_dpi * 3 + 2) / 5); }

// Before window_create: the activity, its configuration (density, night mode) and the window size it will have. After
// it: a new activity of the running client (a changed density or night mode comes as events, and its window gets the
// window flags the client set), or null when the activity is destroyed.
void window_android_start(ANativeActivity* activity, u32 width_px, u32 height_px) noexcept;
// Before window_create, in a process started without an activity (Stay connected's service): the configuration of the
// application's assets and the display's size. The first activity comes through window_android_start.
void window_android_start_without_activity(AAssetManager* assets, u32 width_px, u32 height_px) noexcept;
// The activity's window was made, resized or (null) destroyed. Events for the new size go to the sink.
void window_android_set_native_window(ANativeWindow* window) noexcept;
// The activity's input queue was made: it is attached to the main thread's looper in place of the last one.
void window_android_set_input_queue(AInputQueue* queue) noexcept;
// An activity's input queue goes: detached when it is the one attached.
void window_android_input_queue_destroyed(AInputQueue* queue) noexcept;
// onStart (true) and onStop (false): a stopped activity shows nothing and takes no frames.
void window_android_set_visible(bool visible) noexcept;
// onWindowFocusChanged.
void window_android_set_focus(bool focused) noexcept;
// onConfigurationChanged: a new density becomes scale_changed, a new night mode settings_changed. Both are read from
// the activity's current resources.
void window_android_configuration_changed() noexcept;
// The device's animations turned off (Remove animations) or on: PlatformSettings::client_area_animation follows, and a
// change comes as settings_changed (settings_motion).
void window_android_set_animations(bool on) noexcept;
// Touch exploration (TalkBack): the system turns a finger on the screen into hover events, which go to the listener
// (window pixels; `exit` when the finger leaves) while one is set. Null drops them again.
using ExploreListener = void (*)(float x, float y, bool exit) noexcept;
void window_android_set_explore_listener(ExploreListener listener) noexcept;
// When the frame of the last vsync callback is shown (Choreographer's frame time, CLOCK_MONOTONIC nanoseconds): the
// time the touch shell's motion is posed for.
i64 window_android_frame_ns() noexcept;
// The next vsync callback, unless one is outstanding: the frame listener takes it, and the loop wakes
// after it. A present asks for one itself (window_frame_callback_request); a loop that waits for a frame
// asks here.
void window_android_request_vsync() noexcept;

} // namespace maicord
