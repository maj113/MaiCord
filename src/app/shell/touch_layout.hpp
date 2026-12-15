#pragma once
#if defined(MAICORD_TOUCH_SHELL)
#include "state.hpp"
#include "touch_shell.hpp"
#include "../account/account_presentation.hpp"

namespace maicord::app_detail {

// Whether the touch layout shows (the touch shell narrower than the desktop shell): the surfaces over the shell take
// their touch presentation (a sheet, a page) then.
inline bool application_touch_layout() noexcept {
    return (g_app.shell_scene.layout_flags & ui_shell_layout_touch) != 0;
}

// What the touch layout keeps its pages and sheets clear of: the system bars and the keyboard (Android, the touch
// shell's safe area); none elsewhere.
inline UiInsets application_touch_insets() noexcept {
    if constexpr (kUiTouchShell)
        return application_touch_shell_safe_area();
    else return {};
}

// The viewport a touch page of its own lies in: the window clear of those insets while the touch layout shows, else
// application_viewport_dips.
inline UiRect application_touch_page_dips() noexcept {
    const UiRect viewport = application_viewport_dips();
    if (!application_touch_layout()) return viewport;
    const UiInsets in = application_touch_insets();
    return {viewport.left + in.left, viewport.top + in.top, viewport.right - in.right, viewport.bottom - in.bottom};
}

// The window clear of those insets at every width: where the composer's popups lie (its suggestions, the command
// picker, the game search), above the keyboard the composer rides on and below the status bar.
inline UiRect application_touch_safe_dips() noexcept {
    const UiRect viewport = application_viewport_dips();
    const UiInsets in = application_touch_insets();
    return {viewport.left + in.left, viewport.top + in.top, viewport.right - in.right, viewport.bottom - in.bottom};
}

// The reactions viewer shows as Discord's sheet, clear of the system bars, while the touch layout shows. Set at each
// layout and before it opens: a first open materializes the viewer, which clears it.
inline void application_reaction_viewer_touch() noexcept {
    g_app.reaction_viewer.touch = application_touch_layout();
    g_app.reaction_viewer.touch_insets = g_app.reaction_viewer.touch ? application_touch_insets() : UiInsets{};
}

}
#endif
