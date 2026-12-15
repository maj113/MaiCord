#pragma once
#include "maicord/ui/core/widget_manager.hpp"

namespace maicord::app_detail {
// On a touch sheet (popup_scene_sheet) the menu is the "Account" sheet: Online Status, the custom status and Switch
// Accounts with its Manage link (ui_account_menu_build's sheet rows).
bool application_account_menu_open(UiWidgetHandle source, UiRect anchor) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// The You page's status: the same sheet as "Set Status" (Online Status and the custom status only).
bool application_account_status_open(UiWidgetHandle source, UiRect anchor) noexcept;
#endif
bool application_account_menu_action(u32 action) noexcept;
bool application_account_menu_key(u32 key) noexcept;
bool application_account_menu_synchronize() noexcept;
void application_account_menu_clear() noexcept;
void application_account_menu_release() noexcept;
}
