#pragma once

#include "maicord/ui/account/switcher.hpp"

#include "maicord/core/win32_types.hpp"

namespace maicord::app_detail {

// Saved accounts ("Switch accounts", up to five). Loads the inventory once,
// adopting the single-profile layout in place, and selects the active slot
// before any account path is resolved.
void application_account_switch_initialize() noexcept;
// The account menu offers Switch accounts (a running, idle account).
bool application_account_switch_available() noexcept;
// A switch owns the host (stopping, attaching or showing its sign-in).
bool application_account_switch_busy() noexcept;
bool application_account_switch_panel(UiAccountSwitcherModel* model, u64 owner_id,
                                      UiAccountSwitcherPanel panel) noexcept;
// Account rows and Add an account of a panel (the menu has closed).
bool application_account_switch_action(UiAccountSwitcherPanel panel, u32 action) noexcept;
HANDLE application_account_switch_notification() noexcept;
void application_account_switch_pump() noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// What a tap on another account's notification or a direct share to its conversation does to the saved accounts, as
// Discord's mobile app does it (no confirmation): `current` is the active account already; `started` began the switch;
// `waiting` is a saved account that cannot be switched to now (another switch, a sign-in screen, a start not ready):
// ask again later; `unknown` is no account saved here, or one that has to sign in again (Discord does not switch to
// an account without its token).
enum class AccountSwitchEntry : u8 { current, started, waiting, unknown };
AccountSwitchEntry application_account_switch_to_user(u64 user_id) noexcept;
// Whether Esc on the login screen would leave add mode or return to a saved account (Android back registers then).
bool application_account_switch_login_escape_available() noexcept;
#endif
// Esc on the login screen: leave add mode, or return to a saved account.
bool application_account_switch_login_escape() noexcept;
// Active logout finished: forget the slot's inventory entry and continue with
// the most recently used saved account. False shows the login screen.
bool application_account_switch_after_logout() noexcept;
// Joins a pending switch stop before the final account stop.
bool application_account_switch_shutdown() noexcept;

}
