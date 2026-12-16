#pragma once

#include "maicord/core/base.hpp"
#include "maicord/platform/window/window.hpp"
#include "maicord/os/wait.hpp"

namespace maicord::app_detail {

// The smallest client (the caption bar's rows included) the window may be sized to, in pixels at its DPI.
void application_minimum_client_size(u32* width, u32* height) noexcept;
// Tells the window system the minimum again (window_set_min_size) once the layout that sets it changed: the sign-in
// form and the main layout, the panes and the caption bar each need a different one. Wayland has no query like
// WM_GETMINMAXINFO: the compositor knows only what xdg_toplevel.set_min_size last said, so the shell calls this
// every turn (the window dedups). Windows asks on demand and has nothing to do.
#if defined(_WIN32)
inline void application_window_refresh_minimum_size() noexcept {}
#else
void application_window_refresh_minimum_size() noexcept;
#endif
// Keeps the screen saver and the idle lock off while the call view is open (a video call or a stream; Wayland's idle
// inhibitor, which the compositor drops with the window). Every turn too: it only acts when the answer changed. Windows
// has no such request here.
#if defined(_WIN32)
inline void application_window_refresh_idle_inhibit() noexcept {}
#else
void application_window_refresh_idle_inhibit() noexcept;
#endif
// Creates the main window; its events reach application_window_event (window_runtime.hpp).
bool application_create_main_window() noexcept;
// Before the renderer starts: what the window system must have ready for the GPU device (the Wayland connection the
// device is made on). Nothing on Windows.
void application_platform_window_prepare() noexcept;
// How the platform makes the window and its frame: the Windows build's frame glue and hooks
// (src/app/windows/platform_window.cpp). On failure `*failure` names the step for the log.
bool application_platform_window_create(Window* out, const char** failure) noexcept;
// Shows the main window the first time (the probe builds show it without taking the focus).
void application_platform_window_show(ShowMode mode) noexcept;
// The main window's placement from the last run (window.bin), for application_platform_window_create. Null on the
// first start or when the file is damaged. Read once, before the window is made.
const WindowPlacement* application_window_saved_placement() noexcept;
// Writes the window's placement to window.bin when it changed since the last read or write: on every close (also to
// the tray) and when the Windows session ends. Never on a resize.
void application_window_save_placement() noexcept;
// The platform's request to quit that does not come as a window event: on Linux SIGTERM, SIGINT and SIGHUP (read from a
// descriptor the main loop waits on; src/app/linux/shutdown_signal.cpp). `application_platform_quit_signal` is the
// waitable (null when there is none) and `application_platform_quit_requested`, called once that is ready, consumes
// what arrived. Windows has none: a closing session reaches the window as messages.
#if defined(_WIN32)
inline Waitable application_platform_quit_signal() noexcept { return nullptr; }
inline bool application_platform_quit_requested() noexcept { return false; }
#else
Waitable application_platform_quit_signal() noexcept;
bool application_platform_quit_requested() noexcept;
#endif
// The desktop's own interface and monospace fonts (the settings portal, read when the window was created) to the text
// system, before the first text resolves the default families. Nothing on Windows.
#if defined(_WIN32)
inline void application_platform_desktop_fonts() noexcept {}
#else
void application_platform_desktop_fonts() noexcept;
#endif
#if !defined(_WIN32) && !defined(__ANDROID__)
// The display's side of the [media] video_pacing line on Linux: the compositor's frame callbacks since the start, and
// the refresh rate of the outputs the window is on in millihertz (the highest; 0 while unknown).
u32 application_platform_frame_callbacks() noexcept;
u32 application_platform_refresh_millihertz() noexcept;
#endif
// Borderless main window covering its monitor; off restores the saved
// placement and style. Returns false when the state did not change.
bool application_window_set_fullscreen(bool on) noexcept;
bool application_window_fullscreen() noexcept;

}
