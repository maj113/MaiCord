#pragma once
#include "maicord/app/media/account_gif_favorites.hpp"
#include "envelope.hpp"
#include "frecency_settings.hpp"
#include "../account/account_ui_runtime.hpp"
#include "../shell/state.hpp"

namespace maicord::app_detail {

// Signed in, connected, with a profile and a self user and nothing required of the user: when an account setting may
// be asked for or written. User settings, emoji preferences and GIF favorites all wait for it.
__declspec(noinline) inline bool account_online() noexcept {
    return g_app.account.instance && g_app.account_ui && g_app.account.status.profile_id &&
           g_app.account_ui->chat_state.self_user_id && g_app.account.status.running &&
           !g_app.account.status.failed && g_app.account.status.required_action == AccountRequirement::none;
}

// The account an owner of account settings (emoji preferences, GIF favorites) belongs to, the revision of the
// settings-proto/2 copy (frecency_settings.hpp) it read last, whether that copy is current for it, and whether it
// wants one.
struct AccountBroker {
    u64 profile_id, self_user_id, settings_revision;
    bool authoritative, fetch_wanted;
};

// The broker was bound to the open account.
__declspec(noinline) inline bool broker_scope(const AccountBroker& p) noexcept {
    return g_app.account.instance && g_app.account_ui && p.profile_id && p.self_user_id &&
           p.profile_id == g_app.account.status.profile_id &&
           p.self_user_id == g_app.account_ui->chat_state.self_user_id;
}
// Binds to the open account.
__declspec(noinline) inline void broker_bind(AccountBroker& p) noexcept {
    p.profile_id = g_app.account.status.profile_id;
    p.self_user_id = g_app.account_ui->chat_state.self_user_id;
}

} // namespace maicord::app_detail
