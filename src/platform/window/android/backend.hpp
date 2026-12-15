#pragma once

// The Android window backend's state and the calls between its files: window.cpp (the window service and the
// activity's window), input.cpp (the input queue, keys and touches), pump.cpp (the event ring,
// window_wait and window_pump) and frame.cpp (Choreographer and the frame rate). Everything runs on the main thread
// but window_post and window_wake.

#include "maicord/platform/window/android.hpp"
#include "maicord/platform/window/wayland.hpp"
#include "maicord/platform/window/wayland/post_queue.hpp"
#include "maicord/sys/android/window.hpp"

namespace maicord::android_window {

inline constexpr u32 kRingCapacity = 512;

struct State {
    ANativeActivity* activity;
    AAssetManager* assets; // the configuration's: the activity's, or the application's without one
    ANativeWindow* native;
    AInputQueue* queue;
    AConfiguration* configuration;
    WindowSink sink;
    WindowMetrics metrics;
    bool created, visible, focused, quit, dark;
    bool captured;  // the client holds the pointer capture (window_capture_pointer until window_release_capture)
    bool animations_off;      // the device removed its animations (window_android_set_animations)
    ExploreListener explore;  // touch exploration's hover events go here while set
    u32 window_flags;  // the window flags the client set (keep-screen-on, secure)
    WindowEvent ring[kRingCapacity];
    u32 head, tail;
    wayland::PostQueue post;
    u32 post_ready;    // atomic
    u32 wake_pending;  // atomic: window_wake was called since the last pump
    u8 modifiers;
    FrameListener frame_listener;
    bool frame_posted;  // a Choreographer callback is outstanding
    i64 frame_ns;       // the time of the last vsync callback's frame
    // The idle watch (window_wayland_watch_idle): its timeout (0: none), a count of the stops and starts, and when the
    // activity stopped (monotonic milliseconds).
    u32 idle_timeout_ms, idle_changes;
    u64 hidden_ms;
};
extern State g;

// The milliseconds of the monotonic clock, as event times carry them.
u32 now_ms32() noexcept;
// A new event at the ring's tail (the overflow slot when the ring is full).
WindowEvent& ring_add(EventType type, u32 time_ms) noexcept;
// An event to the sink now, with the default of an unhandled one (pump.cpp).
void dispatch(const WindowEvent& event) noexcept;
// Reads the configuration of `assets` again: density and night mode (window.cpp).
void read_configuration(AAssetManager* assets) noexcept;
// A new window starts at the system's refresh rate (frame.cpp).
void frame_window_changed() noexcept;

} // namespace maicord::android_window
