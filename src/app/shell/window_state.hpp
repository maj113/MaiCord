#pragma once

#include "maicord/core/base.hpp"
#include "maicord/platform/desktop/integration.hpp"
#include "maicord/platform/window/window.hpp"

namespace maicord::app_detail {

// The main window's show state, activation, keyboard focus, DPI and client
// size, kept by the sink from the events that change them (state_changed,
// activation_changed, focus_changed, scale_changed) so decisions read a flag
// instead of querying the window system.
struct ApplicationWindowState {
    bool minimized;
    bool visible;
    bool foreground;
    bool keyboard_focus;
    // Zero until first queried; then the value of the last scale_changed.
    u32 dpi;
    i32 client_width;
    i32 client_height;
    // clock_monotonic_milliseconds() when the window last lost the activation.
    u64 deactivated_ms;
};
inline ApplicationWindowState g_window_state{};

// Reads the show state `state` (StateFlag bits, as window_state or a state_changed event reports them) a position
// change (show, hide, minimize, restore, move, resize) left, and the client size when `state` has state_geometry.
inline void application_window_observe_position(Window window, u32 state) noexcept {
    g_window_state.minimized = (state & state_minimized) != 0;
    g_window_state.visible = (state & state_visible) != 0;
    if (!(state & state_geometry))
        return;
    const WindowMetrics client = window_metrics(window);
    g_window_state.client_width = static_cast<i32>(client.width_px);
    g_window_state.client_height = static_cast<i32>(client.height_px);
}

// Reads the activation an activation_changed event reports, at `now_ms`.
inline void application_window_observe_activation(bool gained, u64 now_ms) noexcept {
    g_window_state.foreground = gained;
    if (!gained)
        g_window_state.deactivated_ms = now_ms;
}

inline bool application_window_minimized() noexcept {
    return g_window_state.minimized;
}
inline bool application_window_visible() noexcept {
    return g_window_state.visible;
}
// Visible and not minimized: the window can show a frame.
inline bool application_window_shown() noexcept {
    return g_window_state.visible && !g_window_state.minimized;
}
// The window is the foreground window.
inline bool application_window_foreground() noexcept {
    return g_window_state.foreground;
}
// The window holds the keyboard focus.
inline bool application_window_keyboard_focus() noexcept {
    return g_window_state.keyboard_focus;
}
// Window focus as the official client sees it (its WINDOW_FOCUS state): a
// background, minimized or tray-hidden window is unfocused.
inline bool application_window_focused() noexcept {
    return g_window_state.foreground && application_window_shown();
}
// What a click on the notification-area icon at `now_ms` does to this window (desktop_tray_click).
inline DesktopTrayClick application_window_tray_click(bool tray_visible, u64 now_ms) noexcept {
    return desktop_tray_click(tray_visible, g_window_state.visible, g_window_state.minimized, g_window_state.foreground,
                              now_ms - g_window_state.deactivated_ms);
}
// The window's DPI; zero while the system cannot tell.
inline u32 application_window_dpi(Window window) noexcept {
    if (!g_window_state.dpi && window)
        g_window_state.dpi = window_metrics(window).dpi;
    return g_window_state.dpi;
}


} // namespace maicord::app_detail
