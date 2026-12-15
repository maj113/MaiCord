#pragma once

#include "maicord/core/base.hpp"

namespace maicord {

struct DroppedFiles;

// The platform's own window handle: an HWND, or the wl_surface* of the Wayland backend. What GPU surface creation
// and text services take; everything else goes through Window (window.hpp).
using NativeWindow = void*;

enum class EventType : u8 {
    none,
    // Pointer. Coordinates are client pixels, origin top-left of the client area (caption rows included), and
    // may lie outside the window while a button is held.
    pointer_move,
    pointer_down,
    pointer_up,
    pointer_leave,
    wheel,
    capture_lost,  // WM_CAPTURECHANGED; also synthesised when a Wayland grab ends
    cancel_input,  // WM_CANCELMODE
    cursor_query,  // WM_SETCURSOR over the client area; result.handled = a layer answered
    context_menu,  // pointer or keyboard (ev_keyboard), WM_CONTEXTMENU
    key_down,
    key_up,
    character,  // one UTF-16 code unit
    ime_preedit,
    ime_commit,
    ime_delete_surrounding,  // Linux text-input-v3 only
    focus_changed,       // keyboard focus (WM_SETFOCUS/KILLFOCUS, wl_keyboard enter/leave)
    activation_changed,  // foreground (WM_ACTIVATE, xdg_toplevel activated)
    state_changed,       // StateFlag bits
    resize,              // Windows: only ev_provisional (WM_NCCALCSIZE); state_changed carries the geometry
    resize_begin,
    resize_end,
    scale_changed,
    close_requested,  // result.handled = veto
    destroyed,
    paint,       // Windows WM_PAINT damage; never on Wayland
    frame_done,  // wl_callback.done; never on Windows
    drop_files,
    clipboard_changed,
    settings_changed,
    wake,
    // Synchronous queries; the answer goes in WindowEventResult.
    hit_test,
    size_limits,
    // Touch (Android): one event per contact and sample, with the contact's id. A contact begins with touch_down and
    // ends with touch_up, or with touch_cancel when the system took the gesture over; a move's history (the samples the
    // screen took since the last frame) comes as touch_move events of their own, oldest first. A mouse stays pointer_*.
    touch_down,
    touch_move,
    touch_up,
    touch_cancel,
};

// Whether this system's window sends events of `type`. Android's (src/platform/window/android) has no pointer shape,
// caption, move-size loop or paint message, takes no dropped files, tells of no clipboard change, gives the keyboard's
// text to the text store itself (src/app/android/adapter.cpp) and has no other mode that cancels the input: it sends
// none of those. A handler tests window_event_sent(kind) before the event's type, so the Android image leaves its code
// out; a constant expression, it leaves no test on the other systems.
constexpr bool window_event_sent(EventType type) noexcept {
#if defined(__ANDROID__)
    switch (type) {
    case EventType::cancel_input:
    case EventType::cursor_query:
    case EventType::ime_preedit:
    case EventType::ime_commit:
    case EventType::ime_delete_surrounding:
    case EventType::resize:
    case EventType::resize_begin:
    case EventType::resize_end:
    case EventType::paint:
    case EventType::frame_done:
    case EventType::drop_files:
    case EventType::clipboard_changed:
    case EventType::hit_test:
    case EventType::size_limits: return false;
    default: return true;
    }
#else
    return static_cast<void>(type), true;
#endif
}

enum EventFlag : u8 {
    ev_repeat = 1,        // auto-repeat (WM_KEYDOWN bit 30; Linux: the backend's own repeat)
    ev_double_click = 2,  // a pointer_down that Windows delivers as WM_xBUTTONDBLCLK
    ev_system = 4,        // WM_SYSKEY*/WM_SYSCHAR: Alt-modified (or F10) key
    ev_synthetic = 8,     // injected: accessibility actions, cursor refresh, test fixtures
    ev_keyboard = 16,     // context_menu raised by the keyboard (lparam == -1 today)
    ev_provisional = 32,  // resize computed during WM_NCCALCSIZE, before the window moves
    ev_minimized = 64,    // activation_changed while the window is minimized (WM_ACTIVATE's HIWORD)
    ev_owned_focus = 128, // focus_changed (lost): the window gaining focus is one this window owns (a dialog or menu)
};

enum StateFlag : u32 {
    state_minimized = 1,
    state_visible = 2,
    state_maximized = 4,
    state_fullscreen = 8,
    state_suspended = 16,
    state_tiled = 32,
    state_decorated = 64,
    state_geometry = 128,  // the size or the frame changed (WM_WINDOWPOSCHANGED without SWP_NOSIZE, or SWP_FRAMECHANGED)
};

// settings_changed areas: what to read again from PlatformSettings.
enum SettingsArea : u32 {
    settings_pointer = 1,  // double-click time and rectangle, wheel lines
    settings_caret = 2,    // caret blink time
    settings_motion = 4,   // client-area animation
    settings_scheme = 8,   // dark or light colour scheme
};

enum WakeCause : u32 {
    wake_poke,  // WM_NULL
    wake_begin_webauthn,
    wake_phone_verify,
    wake_notifications,
    wake_accessibility,
    wake_tray,  // Windows
};

// Where a point of the window lies for the frame the app draws; the answer to hit_test.
enum class FrameHit : u8 {
    client,
    caption,
    system_menu,
    minimize,
    maximize,
    close,
    left,
    right,
    top,
    bottom,
    top_left,
    top_right,
    bottom_left,
    bottom_right,
    nowhere,
};

struct WindowEvent {
    EventType type;
    u8 flags;      // EventFlag
    u8 modifiers;  // Modifier; filled for key, pointer-button and wheel events only
    u8 button;     // PointerButton for pointer_down and pointer_up
    u32 time_ms;   // message time (wraps); Windows fills it for pointer_down and pointer_up only (multi-click counting)
    union {
        struct {
            float x, y;
            u8 buttons;
        } pointer;  // pointer_*, cursor_query, context_menu, hit_test
        struct {
            float x, y;
            i32 dx120, dy120;  // 120 = one notch
        } wheel;
        struct {
            u32 key;  // a Key
        } key;
        struct {
            u32 unit;
        } character;
        struct {
            const u16* text;
            u32 count;
            i32 cursor_begin, cursor_end;
            u32 delete_before, delete_after;
        } ime;
        struct {
            bool gained;
            NativeWindow other;  // the window gaining or losing focus or capture
        } focus;
        struct {
            u32 changed, state;  // StateFlag
        } window_state;
        struct {
            u32 width_px, height_px, scale_120;  // scale_120 = 120 * dpi / 96
        } resize;
        struct {
            DroppedFiles* files;
        } drop;
        struct {
            u32 cause;  // WakeCause
            u64 a, b;
        } wake;
        struct {
            u32 areas;  // SettingsArea
        } settings;
        struct {
            float x, y;   // client pixels
            u32 id;       // the contact, the same from its touch_down to its touch_up or touch_cancel
            i64 time_ns;  // when the screen took the sample (CLOCK_MONOTONIC)
        } touch;
    };
    NativeWindow window;  // the platform window the event is for (the HWND on Windows; null where it is not needed)
    const void* native;  // Windows: the MSG being dispatched, for the text-services key filter; null elsewhere
};

// An unhandled event means the backend default: DefWindowProc on Windows, the documented default per event on
// Wayland.
struct WindowEventResult {
    bool handled;
    i32 value;  // FrameHit, consumed-cursor flag, ...
    u32 width_px, height_px;
};

using WindowSink = void (*)(const WindowEvent& event, WindowEventResult* result) noexcept;

} // namespace maicord
