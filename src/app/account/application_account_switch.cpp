#include "maicord/core/win32_process.hpp"
#include "application_account_switch.hpp"
#include "application_account_logout.hpp"
#include "application_account_module.hpp"
#include "login/captcha_auth.hpp"
#include "login/ui.hpp"
#include "login/auth.hpp"
#include "../shell/state.hpp"
#include "../chat/composer/text_form.hpp"
#include "../shell/ui_runtime.hpp"
#include "maicord/app/account/login/account_credential_forget.hpp"
#include "maicord/app/account/account_inventory.hpp"
#include "maicord/app/account/account_logout_stop.hpp"
#include "maicord/app/account/account_switch.hpp"
#include "maicord/app/net/signed_out_session.hpp"
#include "maicord/model/chat/asset_hash.hpp"
#include "maicord/ui/account/login_view.hpp"
#include "maicord/core/log.hpp"
#include "maicord/core/time.hpp"
#include "maicord/core/win32_error.hpp"

#include "maicord/core/memory.hpp"
#include "account_ui_runtime.hpp"
#include "maicord/os/file.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "../shell/toast.hpp"
#endif
#if defined(__ANDROID__)
#include "../notifications/notifications.hpp"
#endif

namespace maicord::app_detail {
namespace {

inline constexpr u32 kConfirmTitleBytes = 200;
inline constexpr u32 kConfirmContextBytes = 240;

struct SwitchOwner {
    AccountInventory inventory;
    AccountSwitch machine;
    AccountLogoutStopOwner stop;
    AccountHost stop_host;
    u8 panel_slots[kUiAccountSwitcherAccounts];
    u32 panel_count;
    u64 observed_user;
    u32 observed_slot;
    u32 observed_revision;
    u32 inventory_revision;
    u32 return_revision, return_slot;
    LoginStatus return_status;
    u64 confirm_serial;
    u64 confirm_user;
    u64 confirm_revision;
    u32 confirm_slot;
    char confirm_title[kConfirmTitleBytes];
    char confirm_context[kConfirmContextBytes];
    bool confirm_failed;
    bool initialized, host_transferred, nothing_to_stop, publishing_login, add_mode, return_known;
#if defined(MAICORD_TOUCH_SHELL)
    // A switch ended on its account: its "Switched to" toast waits until the session names the user.
    bool announce;
#endif
};
SwitchOwner g_switch{};

u32 selected() noexcept { return account_paths_selected_slot(); }

bool busy() noexcept { return account_switch_busy(g_switch.machine); }

void save_inventory() noexcept {
    ++g_switch.inventory_revision;
    AccountPaths root;
    wchar_t path[kAccountProfileMaximumPathCharacters];
    if (!account_paths_resolve_slot(0, &root).ok() || !account_paths_ensure_directories(root).ok() ||
        !account_inventory_path(root, path, kAccountProfileMaximumPathCharacters) ||
        !account_inventory_save(path, g_switch.inventory).ok())
        log_write(LogLevel::warning, "account", "inventory_save_failed");
}

bool profile_present(const AccountPaths& paths) noexcept {
    FileKind profile{};
    return file_path_kind(paths.profile, &profile) && profile != FileKind::directory;
}

bool slot_profile_present(u32 slot) noexcept {
    AccountPaths paths;
    return account_paths_resolve_slot(slot, &paths).ok() && profile_present(paths);
}

// Logout contract on a slot without a worker: marker, delete, confirm. The
// drafts of an unused slot go too, so a new account never inherits them.
bool forget_slot(u32 slot, bool drafts) noexcept {
    AccountPaths paths;
    if (!account_paths_resolve_slot(slot, &paths).ok()) return false;
    if (!file_path_kind(paths.account_directory, nullptr))
        return win32_error_is_missing_file(thread_last_error());
    const auto forgotten = account_credential_forget_complete_after_join(paths);
    if (!forgotten.ok()) {
        log_u64(LogLevel::warning, "account", "saved_account_forget_error", static_cast<u64>(forgotten.error));
        return false;
    }
    if (drafts && !file_remove(paths.drafts) && !win32_error_is_missing_file(thread_last_error()))
        log_write(LogLevel::warning, "account", "saved_account_drafts_remove_failed");
    return true;
}

AccountInventoryEntry* entry_for(u32 slot) noexcept {
    return const_cast<AccountInventoryEntry*>(account_inventory_find_slot(g_switch.inventory, slot));
}

// Most recently used saved account other than `excluded` that can restore.
bool most_recent_saved(u32 excluded, u32* slot) noexcept {
    u8 order[kAccountInventoryMaximumAccounts];
    const u32 count = account_inventory_order(g_switch.inventory, order);
    for (u32 i = 0; i < count; ++i) {
        const auto& entry = g_switch.inventory.entries[order[i]];
        if (entry.slot != excluded && !(entry.flags & account_inventory_needs_login) &&
            slot_profile_present(entry.slot)) {
            *slot = entry.slot;
            return true;
        }
    }
    return false;
}

// Records the signed-in account in its slot. The same account saved in another
// slot is an older sign-in: that copy is forgotten.
bool record_account(u32 slot, u64 user) noexcept {
    if (!user) return false;
    auto& inventory = g_switch.inventory;
    for (u32 i = 0; i < inventory.count;) {
        const auto& other = inventory.entries[i];
        if (other.user_id == user && other.slot != slot) {
            const u32 stale = other.slot;
            if (!forget_slot(stale, true)) return false;
            account_inventory_remove_slot(&inventory, stale);
            continue;
        }
        ++i;
    }
    const auto* existing = account_inventory_find_slot(inventory, slot);
    AccountInventoryEntry entry = existing && existing->user_id == user ? *existing : AccountInventoryEntry{};
    entry.user_id = user;
    entry.slot = static_cast<u8>(slot);
    entry.flags = static_cast<u8>(entry.flags & ~account_inventory_needs_login);
    return account_inventory_upsert(&inventory, entry) == AccountInventoryError::none;
}

void clear_login_hints() noexcept {
    auto& scene = g_app.login_scene;
    scene.add_account = scene.account_return = scene.switching_accounts = false;
    g_switch.add_mode = false;
    signed_out_set_add_account(false);
    g_switch.return_known = false;
}

bool attach_selected() noexcept {
    AccountHost& host = g_app.account;
    if (host.instance) return false;
    if (host.login_instance) {
        application_login_retain_auth_retry();
        account_host_login_stop(&host, kAccountStopTimeoutMs);
        application_login_retain_auth_retry();
        if (host.login_instance) return false;
    }
    application_account_module_release();
    if (host.module) return false;
    ++g_app.login.application_auth_epoch;
    g_app.login.webauthn_post_epoch = 0;
    g_app.login.browser_launch_epoch = 0;
    application_captcha_auth_reset();
    secure_edit_clear(&g_app.login.login);
    secure_edit_clear(&g_app.login.password);
    secure_edit_clear(&g_app.login.mfa);
    application_login_reset_remote_session();
    g_app.login.reset_mode = false;
    g_app.login.mfa_capabilities = 0;
    clear_login_hints();
    g_app.login_scene.switching_accounts = true;
    application_account_attach_if_present();
    if (host.instance) return true;
    g_app.login_scene.switching_accounts = false;
    return false;
}

bool show_login() noexcept {
    g_switch.publishing_login = true;
    const bool shown = application_account_publish_logged_out(false);
    g_switch.publishing_login = false;
    return shown;
}

void restore_transferred_host(const AccountHostStopResult& result) noexcept {
    if (!g_switch.host_transferred) return;
    if (!result.ok()) account_host_move(&g_app.account, &g_switch.stop_host);
    else clear_bytes(&g_switch.stop_host, sizeof(g_switch.stop_host));
    g_switch.host_transferred = false;
}

void after_machine() noexcept {
    auto& machine = g_switch.machine;
    if (machine.phase != AccountSwitchPhase::idle || machine.outcome == AccountSwitchOutcome::none) return;
    const auto outcome = machine.outcome;
    machine.outcome = AccountSwitchOutcome::none;
    log_u64(LogLevel::info, "account", "switch_outcome", static_cast<u64>(outcome));
    if (outcome == AccountSwitchOutcome::failed) {
        clear_login_hints();
        if (g_app.account.instance) application_account_return_to_login(false);
        else if (!g_app.account.login_instance && !show_login())
            log_write(LogLevel::error, "account", "switch_login_unavailable");
    }
#if defined(MAICORD_TOUCH_SHELL)
    // Discord's mobile toasts: "Switched to {username}" once the account's session is up, or the failure's.
    g_switch.announce = outcome == AccountSwitchOutcome::switched;
    if (outcome == AccountSwitchOutcome::failed || outcome == AccountSwitchOutcome::reverted)
        application_toast_show(UiToastKind::failure, utf8_literal("Could not switch accounts."));
#endif
    application_request_frame();
}

bool begin(AccountSwitchKind kind, u32 target) noexcept {
    if (!account_switch_begin(&g_switch.machine, kind, selected(), target)) return false;
    // A host-less stop completes at once; a worker stop wakes the loop by handle.
    application_account_switch_pump();
    return true;
}

bool begin_add(u32 slot) noexcept {
    if (!application_account_switch_available()) return false;
    const auto* existing = account_inventory_find_slot(g_switch.inventory, slot);
    if (!existing && g_switch.inventory.count >= kAccountInventoryMaximumAccounts) return false;
    return forget_slot(slot, !existing) && begin(AccountSwitchKind::add_account, slot);
}

bool begin_switch(u32 slot) noexcept {
    if (!application_account_switch_available()) return false;
    AccountPaths target;
    if (!account_paths_resolve_slot(slot, &target).ok()) return false;
    const auto probe = account_credential_forget_probe(target);
    if (!probe.ok() || probe.pending || !profile_present(target)) {
        if (auto* entry = entry_for(slot)) {
            entry->flags |= account_inventory_needs_login;
            save_inventory();
        }
        return begin_add(slot);
    }
    return begin(AccountSwitchKind::switch_account, slot);
}

// Logging out of a saved account that is not active.
TextFormOwnerKey confirm_key() noexcept {
    return {g_switch.confirm_serial, g_switch.confirm_slot, g_switch.confirm_user};
}

bool confirm_valid(TextFormOwnerKey key) noexcept {
    if (!key.scope || key.scope != g_switch.confirm_serial || key.collection == selected() || busy() ||
        application_account_logout_blocked())
        return false;
    const auto* entry = account_inventory_find_slot(g_switch.inventory, static_cast<u32>(key.collection));
    return entry && entry->user_id == key.item;
}

bool confirm_save(TextFormOwnerKey key, Utf8View) noexcept {
    if (!confirm_valid(key)) return false;
    const u32 slot = static_cast<u32>(key.collection);
    if (!forget_slot(slot, false)) {
        g_switch.confirm_failed = true;
        ++g_switch.confirm_revision;
        return false;
    }
    account_inventory_remove_slot(&g_switch.inventory, slot);
    save_inventory();
    log_write(LogLevel::info, "account", "saved_account_logged_out");
    return true;
}

ApplicationTextFormProgress confirm_progress(TextFormOwnerKey key) noexcept {
    if (key.scope != g_switch.confirm_serial) return {{}, {}, 0, false, false, true, true, true};
    return {g_switch.confirm_failed ? utf8_literal("Couldn't log out. Try again.") : Utf8View{},
            utf8_literal("Log out"),
            g_switch.confirm_revision,
            false,
            true,
            false,
            true,
            true};
}

constexpr Utf8View kTitleLead = utf8_literal("Log out of ");
constexpr Utf8View kContextLead = utf8_literal("You'll have to log in to ");
constexpr Utf8View kContextTail = utf8_literal(" again later.");
static_assert(kAccountInventoryUsernameBytes <= kAccountInventoryDisplayNameBytes);
static_assert(kTitleLead.bytes + kAccountInventoryDisplayNameBytes + 1 <= kConfirmTitleBytes);
static_assert(kContextLead.bytes + kAccountInventoryDisplayNameBytes + kContextTail.bytes <= kConfirmContextBytes);

// Writes text at output + used and returns the new length. The asserts above make every text fit.
u32 append(char* output, u32 used, const Utf8View& text) noexcept {
    copy_bytes(output + used, text.data, text.bytes);
    return used + text.bytes;
}

bool open_forget_confirmation(const AccountInventoryEntry& entry) noexcept {
    ++g_switch.confirm_serial;
    if (!g_switch.confirm_serial) ++g_switch.confirm_serial;
    g_switch.confirm_slot = entry.slot;
    g_switch.confirm_user = entry.user_id;
    g_switch.confirm_failed = false;
    g_switch.confirm_revision = 1;
    const Utf8View display = account_inventory_display_name(entry);
    const Utf8View username = account_inventory_username(entry);
    const Utf8View name = display.bytes ? display : username.bytes ? username : utf8_literal("this account");
    u32 title = append(g_switch.confirm_title, 0, kTitleLead);
    title = append(g_switch.confirm_title, title, name);
    title = append(g_switch.confirm_title, title, utf8_literal("?"));
    u32 context = append(g_switch.confirm_context, 0, kContextLead);
    context = append(g_switch.confirm_context, context, username.bytes ? username : name);
    context = append(g_switch.confirm_context, context, kContextTail);
    ApplicationTextFormRequest request{};
    request.title = {g_switch.confirm_title, title};
    request.context = {g_switch.confirm_context, context};
    request.accept = utf8_literal("Log out");
    request.owner = confirm_key();
    request.valid = confirm_valid;
    request.save = confirm_save;
    request.confirmation_only = true;
    request.progress = confirm_progress;
    request.danger = true;
    return application_text_form_open(request);
}

// Keeps the active slot's public identity current once READY names the user.
void observe_running() noexcept {
    if (!g_app.account.instance || !g_app.account_ui || g_app.account.stop_failed) return;
    const u64 self = g_app.account_ui->chat_state.self_user_id;
    if (!self || self != g_app.account.status.profile_id) return;
    const auto& users = g_app.account_ui->user_store;
    const auto* user = user_store_find(users, self);
#if defined(MAICORD_TOUCH_SHELL)
    if (user && g_switch.announce) {
        g_switch.announce = false;
        constexpr Utf8View kLead = utf8_literal("Switched to ");
        const Utf8View username = user_store_username(users, *user);
        char text[kLead.bytes + kAccountInventoryUsernameBytes];
        copy_bytes(text, kLead.data, kLead.bytes);
        const u32 bytes = minimum<u32>(username.bytes, kAccountInventoryUsernameBytes);
        copy_bytes(text + kLead.bytes, username.data, bytes);
        application_toast_show(UiToastKind::message, {text, kLead.bytes + bytes});
    }
#endif
    const u32 slot = selected();
    if (!user || (g_switch.observed_user == self && g_switch.observed_slot == slot &&
                  g_switch.observed_revision == user->revision))
        return;
    g_switch.observed_user = self;
    g_switch.observed_slot = slot;
    g_switch.observed_revision = user->revision;
    bool changed = false;
    const auto* existing = account_inventory_find_slot(g_switch.inventory, slot);
    if (!existing || existing->user_id != self || (existing->flags & account_inventory_needs_login)) {
        if (!record_account(slot, self)) return;
        if (!existing) account_inventory_touch(&g_switch.inventory, slot, clock_unix_milliseconds());
        changed = true;
    }
    auto* entry = entry_for(slot);
    if (!entry) return;
    changed = account_inventory_set_identity(entry, user_store_name(users, *user), user_store_username(users, *user),
                                             user_store_avatar_hash(*user)) ||
              changed;
    if (g_switch.inventory.active_slot != slot) {
        g_switch.inventory.active_slot = slot;
        changed = true;
    }
    if (changed) save_inventory();
}

bool login_escape_reserved() noexcept {
    const auto& login = g_app.login;
    return login.reset_mode || login_requires_back(login.status, login.remote_status) ||
           login_phone_mode(login.status) || login_recovery_mode(login.status) ||
           login.status == LoginStatus::restoring_session ||
           login.status == LoginStatus::cancelling ||
           (login.webauthn_attempted && login.status == LoginStatus::submitting);
}

// A rejected token marks its entry; an idle sign-in screen offers Esc back
// to another saved account.
void observe_signed_out() noexcept {
    if (g_app.account.instance || !g_app.login.visible || application_account_logout_locked()) {
        g_switch.return_known = false;
        return;
    }
    const u32 slot = selected();
    // The profile files and the offer change only with the slot, the status or a saved inventory (a session in
    // between observes again): the files are read once for each of them, not on each loop turn.
    if (g_switch.return_known && g_switch.return_revision == g_switch.inventory_revision &&
        g_switch.return_status == g_app.login.status && g_switch.return_slot == slot)
        return;
    if (g_app.login.status == LoginStatus::session_expired) {
        auto* entry = entry_for(slot);
        if (entry && !(entry->flags & account_inventory_needs_login) && !slot_profile_present(slot)) {
            entry->flags |= account_inventory_needs_login;
            save_inventory();
        }
    }
    g_switch.return_known = true;
    g_switch.return_revision = g_switch.inventory_revision;
    g_switch.return_status = g_app.login.status;
    g_switch.return_slot = slot;
    u32 other = 0;
    const bool offer = !g_switch.add_mode && !login_escape_reserved() && most_recent_saved(slot, &other);
    if (g_app.login_scene.account_return != offer) {
        g_app.login_scene.account_return = offer;
        application_refresh_login_view();
    }
}

void ensure_user_media(const AccountInventoryEntry& entry) noexcept {
    if (!g_app.account_ui) return;
    auto& users = g_app.account_ui->user_store;
    const Utf8View display = account_inventory_display_name(entry);
    const Utf8View username = account_inventory_username(entry);
    if (user_store_find(users, entry.user_id) || (!display.bytes && !username.bytes)) return;
    if (user_store_upsert(&users, entry.user_id, display.bytes ? display : username, username).ok() &&
        entry.avatar_hash_bytes)
        user_store_set_avatar(&users, entry.user_id, account_inventory_avatar_hash(entry));
}

}

void application_account_switch_initialize() noexcept {
    if (g_switch.initialized) return;
    g_switch.initialized = true;
    AccountPaths root;
    if (!account_paths_resolve_slot(0, &root).ok()) return;
    const auto opened = account_inventory_open(root, &g_switch.inventory);
    if (!opened.ok()) {
        log_u64(LogLevel::warning, "account", "inventory_error", static_cast<u64>(opened.error));
        reset_value(&g_switch.inventory);
    }
    u32 slot = 0;
    if (account_inventory_find_slot(g_switch.inventory, g_switch.inventory.active_slot)) {
        slot = g_switch.inventory.active_slot;
    } else if (g_switch.inventory.count) {
        u8 order[kAccountInventoryMaximumAccounts];
        account_inventory_order(g_switch.inventory, order);
        slot = g_switch.inventory.entries[order[0]].slot;
    }
    account_paths_select_slot(slot);
    log_u64(LogLevel::info, "account", "saved_accounts", g_switch.inventory.count);
}

bool application_account_switch_busy() noexcept { return busy(); }

bool application_account_switch_available() noexcept {
    return g_switch.initialized && !busy() && !application_account_logout_locked() && g_app.account.instance &&
           !g_app.account.stop_failed && g_app.account_ui && g_app.account_ui->chat_state.self_user_id &&
           !g_app.login.visible;
}

bool application_account_switch_panel(UiAccountSwitcherModel* model, u64 owner_id,
                                      UiAccountSwitcherPanel panel) noexcept {
    observe_running();
    UiAccountSwitcherAccount accounts[kUiAccountSwitcherAccounts];
    u8 order[kAccountInventoryMaximumAccounts];
    const u32 count = account_inventory_order(g_switch.inventory, order);
    const u32 active = selected();
    for (u32 i = 0; i < count; ++i) {
        const auto& entry = g_switch.inventory.entries[order[i]];
        const Utf8View hash = account_inventory_avatar_hash(entry);
        ensure_user_media(entry);
        accounts[i] = {entry.user_id,
                       account_inventory_display_name(entry),
                       account_inventory_username(entry),
                       user_avatar_variant(hash),
                       asset_hash_animated(hash),
                       entry.slot == active,
                       (entry.flags & account_inventory_needs_login) != 0};
        g_switch.panel_slots[i] = entry.slot;
    }
    g_switch.panel_count = count;
    return ui_account_switcher_build(model, owner_id, panel, {accounts, count},
                                     count < kAccountInventoryMaximumAccounts);
}

bool application_account_switch_action(UiAccountSwitcherPanel panel, u32 action) noexcept {
    if (action == static_cast<u32>(UiAccountSwitcherAction::add_account)) {
        u32 slot = 0;
        return account_inventory_free_slot(g_switch.inventory, &slot) && begin_add(slot);
    }
    const u32 index = ui_account_switcher_account_index(action);
    if (index >= g_switch.panel_count) return false;
    const u32 slot = g_switch.panel_slots[index];
    const auto* entry = account_inventory_find_slot(g_switch.inventory, slot);
    if (!entry) return false;
    if (panel == UiAccountSwitcherPanel::manage_accounts)
        return slot == selected() ? application_account_logout_open() : open_forget_confirmation(*entry);
    if (slot == selected()) return true;
    if (entry->flags & account_inventory_needs_login) return begin_add(slot);
    return begin_switch(slot);
}

#if defined(MAICORD_TOUCH_SHELL)
AccountSwitchEntry application_account_switch_to_user(u64 user_id) noexcept {
    const auto* entry = user_id ? account_inventory_find_user(g_switch.inventory, user_id) : nullptr;
    if (!entry || (entry->flags & account_inventory_needs_login)) return AccountSwitchEntry::unknown;
    if (entry->slot == selected() && g_app.account.instance && !busy()) return AccountSwitchEntry::current;
    if (!application_account_switch_available()) return AccountSwitchEntry::waiting;
    return begin_switch(entry->slot) ? AccountSwitchEntry::started : AccountSwitchEntry::waiting;
}
#endif

HANDLE application_account_switch_notification() noexcept {
    return account_logout_stop_owned(g_switch.stop) ? account_logout_stop_notification(g_switch.stop) : nullptr;
}

void application_account_switch_pump() noexcept {
    if (!g_switch.initialized) return;
    auto& machine = g_switch.machine;
    if (machine.phase == AccountSwitchPhase::stopping) {
        if (account_switch_pump(&machine)) after_machine();
    } else if (machine.phase == AccountSwitchPhase::login && g_app.account.instance) {
        account_switch_login_finished(&machine, true);
        after_machine();
    }
    if (!busy()) {
        observe_running();
        observe_signed_out();
    }
    if (!g_app.login.visible &&
        (g_app.login_scene.switching_accounts || g_app.login_scene.add_account || g_app.login_scene.account_return))
        clear_login_hints();
}

#if defined(MAICORD_TOUCH_SHELL)
// Whether application_account_switch_login_escape would act, without acting.
bool application_account_switch_login_escape_available() noexcept {
    if (!g_switch.initialized || !g_app.login.visible || application_account_logout_locked() ||
        login_escape_reserved())
        return false;
    if (g_switch.machine.phase == AccountSwitchPhase::login) return true;
    u32 slot = 0;
    return !busy() && g_app.login_scene.account_return && !g_app.account.instance &&
           most_recent_saved(selected(), &slot);
}
#endif

bool application_account_switch_login_escape() noexcept {
    if (!g_switch.initialized || !g_app.login.visible || application_account_logout_locked() ||
        login_escape_reserved())
        return false;
    auto& machine = g_switch.machine;
    if (machine.phase == AccountSwitchPhase::login) {
        account_switch_login_finished(&machine, false);
        after_machine();
        return true;
    }
    if (busy() || !g_app.login_scene.account_return || g_app.account.instance) return false;
    const u32 current = selected();
    u32 slot = 0;
    if (!most_recent_saved(current, &slot)) return false;
    account_paths_select_slot(slot);
    if (attach_selected()) {
        account_inventory_touch(&g_switch.inventory, slot, clock_unix_milliseconds());
        save_inventory();
        return true;
    }
    account_paths_select_slot(current);
    if (!g_app.account.login_instance && !show_login())
        log_write(LogLevel::error, "account", "switch_login_unavailable");
    return true;
}

bool application_account_switch_after_logout() noexcept {
    if (!g_switch.initialized || g_switch.publishing_login || busy()) return false;
    const u32 slot = selected();
    if (slot_profile_present(slot)) return false;
    if (account_inventory_remove_slot(&g_switch.inventory, slot)) save_inventory();
    u32 next = 0;
    if (!most_recent_saved(slot, &next)) return false;
    log_write(LogLevel::info, "account", "logout_continues_with_saved_account");
    account_paths_select_slot(next);
    account_switch_reset();
    if (attach_selected()) {
        account_inventory_touch(&g_switch.inventory, next, clock_unix_milliseconds());
        save_inventory();
        return true;
    }
    account_paths_select_slot(slot);
    clear_login_hints();
    return false;
}

bool application_account_switch_shutdown() noexcept {
    if (!account_logout_stop_owned(g_switch.stop)) return true;
    AccountHostStopResult result{};
    if (!account_logout_stop_join_for_shutdown(&g_switch.stop, kAccountStopTimeoutMs, &result))
        return false;
    restore_transferred_host(result);
    application_account_stop_observed(result, true);
    reset_value(&g_switch.machine);
    return true;
}

}

namespace maicord {
using namespace app_detail;

bool account_switch_stop_begin() noexcept {
    AccountHost& host = g_app.account;
    if (!host.module && !host.instance && !host.login_instance) {
        g_switch.nothing_to_stop = true;
        return true;
    }
    // Quiesce owners while the host still exists; drafts are persisted here.
#if defined(__ANDROID__)
    application_notifications_keep_shown(&g_app);
#endif
    application_prepare_account_stop();
#if defined(MAICORD_ACCOUNT_IMAGE)
    // The Gateway closes resumably (4000): switching back within the image's window resumes this session.
    if (host.instance) account_module_gateway_park(host.instance);
#endif
    account_host_move(&g_switch.stop_host, &host);
    g_switch.host_transferred = true;
    const auto started = account_logout_stop_start(&g_switch.stop, &g_switch.stop_host, kAccountStopTimeoutMs);
    if (started.ok()) return true;
    account_host_move(&host, &g_switch.stop_host);
    g_switch.host_transferred = false;
    log_u64(LogLevel::warning, "account", "switch_stop_start_error", static_cast<u64>(started.error));
    return false;
}

AccountSwitchStop account_switch_stop_poll() noexcept {
    if (g_switch.nothing_to_stop) {
        g_switch.nothing_to_stop = false;
        return AccountSwitchStop::stopped;
    }
    AccountHostStopResult result{};
    if (!account_logout_stop_take(&g_switch.stop, &result)) return AccountSwitchStop::pending;
    restore_transferred_host(result);
    application_account_stop_observed(result, true);
    return result.ok() ? AccountSwitchStop::stopped : AccountSwitchStop::failed;
}

void account_switch_reset() noexcept {
    application_release_account_ui(g_app);
    if (!application_hide_account_scenes())
        log_write(LogLevel::error, "account", "switch_message_view_failed");
    clear_login_hints();
    g_app.login_scene.switching_accounts = true;
    g_app.login.visible = true;
    g_app.login.status = LoginStatus::restoring_session;
    g_app.login.focus = LoginControl::none;
    g_app.login.remote_restart_at_ms = 0;
    if (!application_refresh_login_view()) log_write(LogLevel::warning, "ui", "switch_view_refresh_failed");
    application_request_frame();
}

void account_switch_select(u32 slot) noexcept { account_paths_select_slot(slot); }

bool account_switch_attach() noexcept { return attach_selected(); }

bool account_switch_open_login() noexcept {
    // Set before the sign-in starts, so that its first request already comes from the add-account page.
    signed_out_set_add_account(true);
    if (!show_login()) {
        signed_out_set_add_account(false);
        return false;
    }
    g_switch.add_mode = true;
    g_app.login_scene.switching_accounts = false;
    g_app.login_scene.account_return = false;
    g_app.login_scene.add_account = true;
    g_app.login.status = LoginStatus::idle;
    g_app.login.focus = LoginControl::login;
    if (!application_refresh_login_view())
        log_write(LogLevel::warning, "ui", "add_account_view_refresh_failed");
    return true;
}

void account_switch_commit(u32 slot) noexcept {
    const auto* entry = account_inventory_find_slot(g_switch.inventory, slot);
    if (!entry || entry->user_id != g_app.account.status.profile_id)
        record_account(slot, g_app.account.status.profile_id);
    account_inventory_touch(&g_switch.inventory, slot, clock_unix_milliseconds());
    save_inventory();
    g_switch.add_mode = false;
    g_app.login_scene.add_account = false;
    signed_out_set_add_account(false);
}

}
