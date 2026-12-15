#pragma once
#include "maicord/core/base.hpp"

namespace maicord {

// Touch gestures of the touch shell, with Android's constants (ViewConfiguration) and velocity method
// (VelocityTracker's default for X and Y: a quadratic least-squares fit over the last 100 ms). The window layer feeds
// one UiTouch per contact and sample, oldest first; a gesture runs from the first contact down to the last one up and
// is one of: a tap (count 2 for a double tap), a long press, a pan locked to one axis, or a pinch. Points are DIPs.

inline constexpr float kUiTouchSlop = 8, kUiPagingTouchSlop = 16, kUiDoubleTapSlop = 100;
// Discord's navigator panels (chat and channel list) take a horizontal swipe from 12 DIPs (PhoenixRE.md §6.2).
inline constexpr float kUiPanelTouchSlop = 12;
inline constexpr u32 kUiTapTimeoutUs = 100'000, kUiLongPressTimeoutUs = 400'000, kUiDoubleTapTimeoutUs = 300'000,
    kUiDoubleTapMinimumUs = 40'000;
inline constexpr float kUiMinimumFlingVelocity = 50, kUiMaximumFlingVelocity = 8000;  // DIP/s
inline constexpr u32 kUiGesturePointers = 10;

enum class UiTouchPhase : u8 { down, move, up, cancel };
// One contact's sample: id is the same from its down to its up or cancel; time is the sample's, in microseconds.
struct UiTouch {
    float x, y;
    u64 time_us;
    u32 id;
    UiTouchPhase phase;
};

enum class UiGestureKind : u8 {
    none,
    press,        // still for the tap timeout: show the pressed state
    tap,          // up within the slop before the long press; count 2 is a double tap
    long_press,   // still for the long-press timeout; a later move pans (a drag), an up releases
    release,      // the last contact went up and no other event ends the gesture
    pan_start,    // moved past the slop: axis says which way it locked
    pan,
    pan_end,      // velocity is the release velocity, clamped to the maximum fling velocity
    pinch_start,  // two contacts down before a pan locked; scale and translation of their centroid follow
    pinch,
    pinch_end,
    cancel,       // the system took the contacts, or ui_gesture_cancel
};
enum class UiGestureAxis : u8 { none, horizontal, vertical };

struct UiGestureEvent {
    UiGestureKind kind;
    UiGestureAxis axis;
    u8 count;      // tap: 1, or 2 and up for each tap that followed within the double-tap timeout and slop
    float x, y;    // the point: the centroid of the contacts down
    float dx, dy;  // pan, pinch: the movement since the previous event (pan_start: the movement past the slop)
    float scale;   // pinch: the change of the contacts' span since the previous event (1 for one contact)
    float vx, vy;  // pan_end, pinch_end: DIP/s
};

// The recognizer's state; zero-initialised it is idle.
struct UiGesture {
    struct Pointer {
        float x, y;
        u32 id;
    } pointers[kUiGesturePointers];
    struct Sample {
        float x, y;
        u64 time_us;
    } samples[20];  // the centroid's path over the last 100 ms for the velocity, a ring
    float start_x, start_y, start_span, x, y, span, tap_x, tap_y;
    u64 down_us, tap_up_us;
    u8 count, sample_head, sample_count, state, tap_count;
    UiGestureAxis axis;
    bool pressed;
    // Set by the host at each first contact for what lies under it: a horizontal pan locks past this (0: the paging
    // slop, a pager's).
    float horizontal_slop;
};

// Feeds one sample; returns what it completed (kind none for nothing).
UiGestureEvent ui_gesture_touch(UiGesture*, const UiTouch&) noexcept;
// When the press or long-press timeout falls due (0 for none): the caller's nonvisual deadline, never a frame.
u64 ui_gesture_deadline_us(const UiGesture&) noexcept;
// Fires the timeout due at now_us.
UiGestureEvent ui_gesture_tick(UiGesture*, u64 now_us) noexcept;
// Abandons the gesture (focus loss, a system gesture); kind cancel when one was under way.
UiGestureEvent ui_gesture_cancel(UiGesture*) noexcept;

} // namespace maicord
