#pragma once

#include "maicord/ui/text/presentation.hpp"

// The touch shell's in-app notification (Discord's mobile InAppNotification): a message that notifies while MaiCord is
// in front on another conversation shows as a card at the top of the window instead of the system's notification. One
// card shows at a time and at most two wait behind it (a third evicts the oldest). It scales and fades in, counts down
// five seconds on a bar along its foot and goes; a finger drags it upward only and a release past 25 DIPs or faster
// than 100 DIP/s throws it off, else it springs back; a drag stops the countdown, which resumes from where it was. A
// tap opens the message. The host feeds the frame time and the touches; the card never takes a timer of its own.
//
// Geometry and motion are Discord's (PhoenixRE): 8 DIPs under the safe area, 16 from the sides, at most 480 wide and
// 96 high, radius 16, 12 padding, a 40 DIP avatar 8 before the text, the author over at most two lines of the
// message, the 4 DIP brand bar; 220 ms in on cubic-bezier(.16, 1, .3, 1); a throw of 200 ms to -100 DIPs, over which
// the scale runs 1 -> .3 and the opacity 1 -> 0; the spring back is damping 10, stiffness 100 (mass 1).

namespace maicord {

struct PaintStream;
struct UiTextMeasureCache;

inline constexpr u32 kUiInAppNoticeQueueCapacity = 2, kUiInAppNoticeHoldMs = 5'000, kUiInAppNoticeEnterMs = 220,
                     kUiInAppNoticeThrowMs = 200;
inline constexpr float kUiInAppNoticeMargin = 16, kUiInAppNoticeTop = 8, kUiInAppNoticeMaximumWidth = 480,
                       kUiInAppNoticeMaximumHeight = 96, kUiInAppNoticeRadius = 16, kUiInAppNoticePadding = 12,
                       kUiInAppNoticeAvatar = 40, kUiInAppNoticeGap = 8, kUiInAppNoticeBar = 4,
                       kUiInAppNoticeLine = 20;
// The upward drag that throws the card off, its velocity (DIP/s), and the travel over which it fades out.
inline constexpr float kUiInAppNoticeThrowDistance = 25, kUiInAppNoticeThrowVelocity = 100,
                       kUiInAppNoticeTravel = 100;

struct UiInAppNoticeEntry {
    u64 profile_id, channel_id, message_id;
    u64 author_id; // the avatar's user
    char author[96], location[128], preview[256];
    u8 author_bytes, location_bytes;
    u16 preview_bytes;
};

enum class UiInAppNoticePhase : u8 {
    idle,
    entering, // scale and opacity 0 -> 1, the countdown running
    shown,
    dragging, // a finger holds it; the countdown stops
    settling, // springs back to its place after a short drag
    throwing, // leaves upward after a long or fast drag
};

// Zero-initialized storage is an empty scene.
struct UiInAppNoticeScene {
    UiInAppNoticeEntry current, waiting[kUiInAppNoticeQueueCapacity];
    u8 waiting_count;
    UiInAppNoticePhase phase;
    bool pressed;
    u64 phase_started_ms, countdown_started_ms; // countdown_started_ms 0: stopped
    u32 countdown_spent_ms;                      // counted before the last stop
    float offset, velocity, throw_from;          // the vertical offset (<= 0) and its spring's velocity, DIP/s
    u64 offset_time_ms;
    // The pose for the frame: the card's opacity and scale (about its centre) and its vertical shift; the countdown
    // left (1 -> 0).
    float opacity, scale, shift, countdown;
    UiWidgetReference text_owner;
    UiRect viewport, card, avatar, author, separator, location, preview, bar;
    float author_width, separator_width;
    // The preview's lines (at most two) and the height of one as drawn: Discord's 20, or the font's line if taller.
    u32 preview_lines;
    float preview_line;
    u32 serial;          // bumps when a card becomes current
    u32 measured_serial; // the card the geometry was measured for
    u32 revision;        // geometry or content changed
};

struct UiInAppNoticeEnvironment {
    const Theme* theme;
    UiTextMeasureCache* measure; // null measures by estimate
    UiRect viewport;
    UiInsets safe; // the system bars and the cutout
    bool animate;  // false settles every motion at once (reduced motion)
};

// Queues a card; true when the scene changed (the host then asks for a frame).
bool ui_in_app_notice_push(UiInAppNoticeScene*, const UiInAppNoticeEntry&) noexcept;
// Drops the shown card and the waiting ones of `channel` (its chat opened, or it was read): true when one went.
bool ui_in_app_notice_drop_channel(UiInAppNoticeScene*, u64 channel_id) noexcept;
bool ui_in_app_notice_bind_text_owner(UiInAppNoticeScene*, UiWidgetReference) noexcept;
// Advances the motion and the countdown to now and lays the card out. True when the paint output changed.
bool ui_in_app_notice_update(UiInAppNoticeScene*, u64 now_ms, const UiInAppNoticeEnvironment&) noexcept;
// When the next update is due: now while it moves, the countdown's end while it holds, zero while empty.
u64 ui_in_app_notice_next_wake(const UiInAppNoticeScene&, u64 now_ms) noexcept;
bool ui_in_app_notice_visible(const UiInAppNoticeScene&) noexcept;
// Whether a touch at (x, y) DIPs lands on the card.
bool ui_in_app_notice_hit(const UiInAppNoticeScene&, float x, float y) noexcept;
// A finger on the card (pressed shows it at .95), lifted, or a vertical drag by dy (upward only) and its release at
// velocity vy (DIP/s, negative upward).
void ui_in_app_notice_press(UiInAppNoticeScene*, bool pressed) noexcept;
void ui_in_app_notice_drag(UiInAppNoticeScene*, float dy, u64 now_ms) noexcept;
void ui_in_app_notice_release(UiInAppNoticeScene*, float vy, u64 now_ms) noexcept;
// A tap: the shown card's entry (its message opens) and the card goes. False without one.
bool ui_in_app_notice_take(UiInAppNoticeScene*, UiInAppNoticeEntry* entry) noexcept;
// Pushes the viewport's clip, then the countdown bar's (the clip after the first it pushes), which a host may narrow
// in the built stream as the countdown runs.
bool ui_in_app_notice_paint(const UiInAppNoticeScene&, const Theme&, PaintStream*) noexcept;
bool ui_in_app_notice_text_output(const UiInAppNoticeScene&, const Theme&, UiTextOutput*) noexcept;
void ui_in_app_notice_clear(UiInAppNoticeScene*) noexcept;

} // namespace maicord
