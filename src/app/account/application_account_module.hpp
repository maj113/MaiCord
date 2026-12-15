#pragma once

namespace maicord { struct GatewayClientEvent; struct GatewayClientPopResult; struct GatewayParkedList; }
#include "maicord/core/base.hpp"
#include "maicord/core/slice.hpp"

namespace maicord {

struct AccountModuleStatus;
struct AccountHostStopResult;
struct MemberListScene;

namespace app_detail {

struct AccountUiRuntime;
bool application_account_module_load() noexcept;
void application_account_module_release() noexcept;
bool application_account_return_to_login(bool rejected) noexcept;
// Starts the saved account's worker before any window or UI exists; attach
// publishes it, or takes the full (UI-backed) path when this declined.
void application_account_prestart() noexcept;
// Stops a worker that prestart started but attach never published.
void application_account_prestart_cancel() noexcept;
// A prestarted account waits for attach, which replaces the sign-in form with
// the restoring view (and synchronizes that view itself).
bool application_account_prestart_pending() noexcept;
void application_account_attach_if_present() noexcept;
#if defined(MAICORD_ACCOUNT_IMAGE)
// The shown member list the background parks past its end (member_list_channel_memory_park); none when its end is
// unknown.
void application_member_list_park(GatewayParkedList* parked) noexcept;
#endif
bool synchronize_member_subscription(u64 now_ms) noexcept;
// author_hydration.cpp: the people the view shows. A frame without a running account does nothing.
void synchronize_visible_author_hydration(u64 now_ms) noexcept;
u64 application_author_hydration_next_wake() noexcept;
// Forgets the followed people and the pending member interest (READY, and the account's stop).
void application_author_hydration_reset() noexcept;
void pin_resident_members(AccountUiRuntime& ui, const MemberListScene& scene, u64 guild_id) noexcept;
GatewayClientPopResult application_pop_account_gateway(void* source, GatewayClientEvent* event,
                                                       Slice<u8> payload_output) noexcept;
// Categorical metadata only; does not inspect payload or change model/UI state.
void application_log_gateway_event(const GatewayClientEvent& event) noexcept;
void application_log_account_observations(const AccountModuleStatus& status, u32 observations) noexcept;
bool application_stop_account() noexcept;
// Starts the saved account again under the retained shell after a stop that
// kept its UI. False when another owner holds the host or the start failed.
bool application_account_restart() noexcept;
// Tells the running account whether the main window is focused.
void application_account_report_focus(bool focused) noexcept;
// Main-thread quiescence retains borrowed account UI storage until stop joins.
void application_prepare_account_stop() noexcept;
void application_account_stop_observed(const AccountHostStopResult& result, bool had_account) noexcept;
bool application_account_publish_logged_out(bool unconfirmed) noexcept;
// Closes popups and deactivates the account scenes, then rebuilds the empty message view. False when
// that rebuild fails.
bool application_hide_account_scenes() noexcept;

}
}
