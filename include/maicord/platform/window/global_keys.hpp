#pragma once

#include "maicord/platform/window/window.hpp"

// Key state read without a message queue: push-to-talk on the capture thread and the chords that fire while the
// window is in the background. Windows polls GetAsyncKeyState. Wayland has nothing like it: the Linux backend keeps
// the keys the window itself sees go down and up while it has keyboard focus (cleared when focus leaves), so
// push-to-talk works while the window is focused; the GlobalShortcuts portal widens that later.
//
// Any thread. `key` is a Key as in key.hpp, a mouse button code excluded.
namespace maicord {

bool global_key_down(Key key) noexcept;

// While `watch` is set, a change of a keyboard key's global_key_down state wakes the window's loop. Windows: the
// window gets raw keyboard input also in the background, and the system posts it after it changes the key state
// that GetAsyncKeyState reads. Linux: the keys and the portal's shortcut are told to the loop itself, so nothing is
// needed. UI thread. False when the system refused the registration.
#if defined(_WIN32)
bool global_keys_watch(Window window, bool watch) noexcept;
#else
inline bool global_keys_watch(Window, bool) noexcept { return true; }
#endif

// The middle and side mouse buttons (key::mbutton, key::xbutton1, key::xbutton2) for the background keybinds.
// global_button_down reads one of them as down, focus or not, while global_buttons_watch is set, and false otherwise;
// any thread. While `watch` is set, a press or release of one of them wakes the window's loop; UI thread, false when
// the system refused. Windows: a thread of its own takes the mouse's raw input in the background, so a move wakes that
// thread and never the window's loop; the state is the raw input's, which arrives before GetAsyncKeyState changes.
// Linux: nothing. A Wayland window sees the pointer's buttons only while the pointer is over it, and the
// GlobalShortcuts portal's triggers are keyboard shortcuts, so a mouse keybind acts only in the focused window there.
#if defined(_WIN32)
bool global_button_down(Key key) noexcept;
bool global_buttons_watch(Window window, bool watch) noexcept;
#else
inline bool global_button_down(Key) noexcept { return false; }
inline bool global_buttons_watch(Window, bool) noexcept { return true; }
#endif

} // namespace maicord
