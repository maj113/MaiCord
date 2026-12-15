#pragma once
#include "maicord/ui/settings/theme_editor.hpp"
#include "maicord/ui/core/input_router.hpp"
#include "maicord/ui/layout/scroll_host.hpp"

#include "maicord/platform/window/event.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "catalog.hpp"
#include "maicord/ui/settings/scene.hpp"
#endif
namespace maicord::app_detail {
bool application_theme_editor_open() noexcept;
void application_theme_editor_close(bool commit = true) noexcept;
void application_theme_editor_release() noexcept;
bool application_theme_editor_active() noexcept;
bool application_theme_editor_synchronize() noexcept;
UiScrollBinding application_theme_editor_scroll_binding() noexcept;
// Called once by frame preparation after input has published its latest draft.
bool application_theme_editor_publish_foreground() noexcept;
bool application_theme_editor_input(UiInputKind, u32 code, bool repeated) noexcept;
bool application_theme_editor_window_event(const WindowEvent&) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// The touch Customize Theme page (catalog.cpp kTouchCustomizeTheme): the editor's draft on a page of Settings, where a
// touch screen edits the theme instead of in the desktop's editor. Open starts the draft from the theme in use and
// shows the page. Each row's change applies at once (an installed theme forks on its first edit, as in the editor);
// `save` saves it (a slider saves at its release). A tap on a colour opens the colour picker on it.
bool application_theme_page_open() noexcept;
bool application_theme_page_project(SettingBinding, UiSettingsControl*) noexcept;
bool application_theme_page_activate(SettingBinding, u32 choice, bool save) noexcept;
// The colours row's swatch `choice`, and the revision the draft changes with.
bool application_theme_page_color(u32 choice, BackgroundTheme* output) noexcept;
u64 application_theme_page_revision() noexcept;
#endif
}
