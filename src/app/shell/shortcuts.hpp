#pragma once
#include "maicord/app/shell/shortcut_registry.hpp"
#include "maicord/ui/core/input_router.hpp"

#include "maicord/platform/window/event.hpp"

namespace maicord::app_detail {
ShortcutContext application_shortcut_context() noexcept;
// First registry action for a key-down in the current context.
ShortcutAction application_shortcut_action(u32 key) noexcept;
// The registry's candidates in precedence order. Repeats move navigation and
// are swallowed by one-shot actions. True when handled.
bool handle_shortcut_key(u32 key, bool repeated) noexcept;
// Custom (voice) keybinds apply everywhere in the window, ahead of modal
// surfaces; they never share a built-in, text-editing or system chord.
bool application_custom_keybind_input(UiInputKind kind, u32 code, bool repeated) noexcept;
// The same for a press of the middle or a side mouse button bound to a custom keybind, and for that button's release.
bool application_custom_keybind_button(const WindowEvent& event) noexcept;

// Background voice keybinds: samples the custom chords (the push-to-talk
// mechanism) while a call is active and another window has focus. The main
// loop calls the pump on each turn; while the conditions hold, each change of
// a key wakes the loop (global_keys_watch). True when a chord ran its action:
// that turn runs the account pump. A turn with no action does not.
bool application_shortcuts_pump() noexcept;

bool application_shortcuts_overlay_active() noexcept;
bool application_shortcuts_overlay_input(UiInputKind kind, u32 code, bool repeated) noexcept;
bool application_shortcuts_overlay_window_event(const WindowEvent& event) noexcept;
void application_shortcuts_overlay_synchronize() noexcept;
void application_shortcuts_overlay_release() noexcept;
}
