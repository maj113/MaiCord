#pragma once

// The window the application's handlers see in tests, without a desktop: the headless backend
// (tests/support/window_null.hpp) behind the window service, plus builders for the events a handler
// takes. Link maicord_window_null before maicord_platform.
//
// The null window keeps what the system keeps (capture, focus, the cursor shape, key state, the pointer) and
// reports a lost capture to the sink from inside the call that lost it, as Windows does; the sink here counts them.
#include "maicord/platform/window/event.hpp"
#include "maicord/platform/window/key.hpp"
#include "window_null.hpp"
#include "maicord/platform/window/window.hpp"

namespace maicord::window_test {

// What the fixture's sink saw.
struct Observed {
    u32 events;
    u32 capture_lost;  // events of type capture_lost (a release or a take-over)
    u32 capture_lost_self;  // of those, naming the window itself as the new owner
    EventType last;
};
inline Observed g_observed{};
inline Window g_window{};

inline void sink(const WindowEvent& event, WindowEventResult*) noexcept {
    ++g_observed.events;
    g_observed.last = event.type;
    if (event.type == EventType::capture_lost) {
        ++g_observed.capture_lost;
        if (event.focus.other == g_window) ++g_observed.capture_lost_self;
    }
}

// Opens the headless window: key, pointer and capture state start empty. The handlers under test see it through
// g_app.window (assign it) and the service. `routing` replaces the counting sink for tests that route events the
// way the client's window procedure does.
inline Window open(WindowSink routing = sink) noexcept {
    null_window_reset();
    g_observed = {};
    g_window = {};
    window_create({}, routing, &g_window);
    return g_window;
}

inline void close() noexcept {
    if (g_window) window_destroy(g_window);
    g_window = {};
}

// Holds a modifier key (the generic code and its left variant, as a keyboard reports it) in the key table.
inline void hold(Key key_code) noexcept {
    null_window_set_key(key_code, true);
    if (key_code == key::ctrl) null_window_set_key(key::left_ctrl, true);
    else if (key_code == key::shift) null_window_set_key(key::left_shift, true);
    else if (key_code == key::alt) null_window_set_key(key::left_alt, true);
}

constexpr u8 button_bit(PointerButton button) noexcept {
    return static_cast<u8>(1u << static_cast<u8>(button));
}

// Pointer events. Positions are content pixels, as handlers receive them; `buttons` are the held ones.
inline WindowEvent pointer_move(float x, float y, u8 buttons = 0, u8 modifiers = 0) noexcept {
    WindowEvent event{};
    event.type = EventType::pointer_move;
    event.pointer = {x, y, buttons};
    event.modifiers = modifiers;
    return event;
}

inline WindowEvent pointer_down(float x, float y, PointerButton button = PointerButton::left, u8 flags = 0,
                                u8 modifiers = 0) noexcept {
    WindowEvent event{};
    event.type = EventType::pointer_down;
    event.button = static_cast<u8>(button);
    event.flags = flags;
    event.modifiers = modifiers;
    event.pointer = {x, y, button_bit(button)};
    return event;
}

inline WindowEvent pointer_up(float x, float y, PointerButton button = PointerButton::left, u8 modifiers = 0) noexcept {
    WindowEvent event{};
    event.type = EventType::pointer_up;
    event.button = static_cast<u8>(button);
    event.modifiers = modifiers;
    event.pointer = {x, y, 0};
    return event;
}

// Keys: `flags` is ev_repeat and/or ev_system; modifiers are what the key event carried.
inline WindowEvent key_down(u32 key_code, u8 flags = 0, u8 modifiers = 0) noexcept {
    WindowEvent event{};
    event.type = EventType::key_down;
    event.key.key = key_code;
    event.flags = flags;
    event.modifiers = modifiers;
    return event;
}

inline WindowEvent key_up(u32 key_code, u8 flags = 0, u8 modifiers = 0) noexcept {
    WindowEvent event{};
    event.type = EventType::key_up;
    event.key.key = key_code;
    event.flags = flags;
    event.modifiers = modifiers;
    return event;
}

inline WindowEvent resize(u32 width_px, u32 height_px, u32 scale_120 = 120) noexcept {
    WindowEvent event{};
    event.type = EventType::resize;
    event.resize = {width_px, height_px, scale_120};
    return event;
}

inline WindowEvent plain(EventType type) noexcept {
    WindowEvent event{};
    event.type = type;
    return event;
}

} // namespace maicord::window_test
