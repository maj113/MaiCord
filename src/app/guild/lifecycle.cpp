#include "lifecycle.hpp"
#include "control_rows.hpp"
#include "../shell/toast.hpp"
#include "channel_overview.hpp"
#include "../chat/composer/text_input.hpp"
#include "../shell/content_input.hpp"
#include "folders.hpp"
#include "invite.hpp"
#include "settings/settings.hpp"
#include "../chat/messages/history.hpp"
#include "../settings/settings.hpp"
#include "../settings/layer.hpp"
#include "../settings/modal.hpp"
#include "../shell/state.hpp"
#include "../chat/composer/text_form.hpp"
#include "../settings/user_settings.hpp"
#include "../settings/streamer_mode.hpp"
#include "maicord/core/deadline.hpp"
#include "maicord/core/log.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/name_list.hpp"
#include "maicord/core/text_bank.hpp"
#include "maicord/core/time.hpp"
#include "maicord/model/guild/settings_model.hpp"
#include "maicord/platform/desktop/file_picker.hpp"
#include "maicord/protocol/encoding/json_ids.hpp"
#include "maicord/protocol/guild/assets.hpp"
#include "maicord/protocol/guild/folders.hpp"
#include "maicord/protocol/guild/invite.hpp"
#include "maicord/model/chat/bounded_edit.hpp"
#include "maicord/ui/guild/context_policy.hpp"
#include "maicord/ui/chat/messages/markdown.hpp"
#include "../account/account_access.hpp"
#include "../plugins/pipeline_host.hpp"

#if defined(MAICORD_TOUCH_SHELL)
#include "invite_page.hpp"
#include "../account/account_ui_runtime.hpp"
#include "../account/friends.hpp"
#include "maicord/app/chat/private_conversation.hpp"
#include "maicord/protocol/user/private_conversation.hpp"
#include "maicord/app/shell/quick_switcher_controller.hpp"
#if defined(__ANDROID__)
#include "../android/android.hpp"
#endif
#endif
#include "maicord/core/virtual_memory.hpp"

namespace maicord::app_detail {
namespace {
constexpr u64 kPageOwner = 0x4D4149474C494645ull;
constexpr UiPageKey kPage{kPageOwner, 1};
#if defined(MAICORD_TOUCH_SHELL)
// The touch invite page: its share, search and age rows and a row for each person it lists.
constexpr u32 kControlCapacity = 12 + kInvitePageRows;
#else
constexpr u32 kControlCapacity = 12;
#endif
constexpr u32 kMenuChoiceBase = 2'000;
constexpr u64 kCopiedMs = 2'000;
constexpr u32 kServerNameCodepoints = kGuildCreateNameMaximum;
constexpr u32 kFolderNameCodepoints = 32;
constexpr u32 kNameBytes = kServerNameCodepoints * 4;
static_assert(kFolderNameCodepoints * 4 <= kGuildFolderNameBytes);

enum class Mode : u8 { none, invite, create, folder, privacy };
enum class Op : u8 { none, invite, create };
enum class Menu : u8 { none, expiry, uses };
enum : u64 {
    control_link = 1,
    control_expiry,
    control_uses,
    control_temporary,
    control_icon,
    control_icon_remove,
    control_name,
    control_join_category,
    control_join,
    control_color,
    // Privacy settings, in the official client's order.
    control_privacy_dms,
    control_privacy_requests,
    control_privacy_activity,
    control_privacy_joining,
};

// Invite options as the official client offers them.
#if defined(MAICORD_TOUCH_SHELL)
// The phone's Expire After list is the mobile app's, longest first.
constexpr u32 kGuildInviteExpiryCount = 10;
constexpr u32 kGuildInviteExpirySeconds[kGuildInviteExpiryCount]{
    0, 5'184'000, 2'592'000, 1'209'600, 604'800, 86'400, 43'200, 21'600, 3'600, 1'800};
constexpr u32 kGuildInviteDefaultExpiry = 4; // 7 days
#else
constexpr u32 kGuildInviteExpiryCount = 7;
constexpr u32 kGuildInviteExpirySeconds[kGuildInviteExpiryCount]{1'800, 3'600, 21'600, 43'200, 86'400, 604'800, 0};
constexpr u32 kGuildInviteDefaultExpiry = 5; // 7 days
#endif
constexpr u32 kGuildInviteUsesCount = 7;
constexpr u32 kGuildInviteUses[kGuildInviteUsesCount]{0, 1, 5, 10, 25, 50, 100};

#if defined(MAICORD_TOUCH_SHELL)
constexpr char kExpiryLabels[] = "Never\0" "60 days\0" "30 days\0" "14 days\0" "7 days\0" "1 day\0" "12 hours\0"
                                 "6 hours\0" "1 hour\0" "30 minutes\0";
#else
constexpr char kExpiryLabels[] = "30 minutes\0" "1 hour\0" "6 hours\0" "12 hours\0" "1 day\0" "7 days\0" "Never\0";
#endif
static_assert(name_list_count(kExpiryLabels) == kGuildInviteExpiryCount);
constexpr char kUsesLabels[] = "No limit\0" "1 use\0" "5 uses\0" "10 uses\0" "25 uses\0" "50 uses\0" "100 uses\0";
static_assert(name_list_count(kUsesLabels) == kGuildInviteUsesCount);
// The labels the projection hands the scene; the menus list the same ones.
Utf8View expiry_views[kGuildInviteExpiryCount], uses_views[kGuildInviteUsesCount];

// A picked server icon held until creation: the file bytes (prepared again by
// the account module at submit) and what preparation reported.
struct Picked {
    u8* data;
    u32 bytes;
    GuildImageInfo info;
};

struct Owner : SettingsDialog {
    UiSettingsControl controls[kControlCapacity];
    UiSettingsControlPresentation presentation[kControlCapacity];
    UiSettingsAvatarMedia avatar_media[kControlCapacity];
    u32 control_count;
    UiSettingsEditor editor;
    UiSettingsFooter footer;
    MessageComposer model;
    BoundedEdit binding;
    char name[kNameBytes];
    PopupItem popup_items[kGuildInviteExpiryCount];
    Utf8View color_labels[1 + kGuildRoleColorCount];
    u64 palette_revision;
    char title[192];
    Mode mode;
    Menu menu;
    u64 lifetime, account_scope, profile_id;
    u64 guild_id, channel_id, folder_id;
    u16 guild_generation;
    u8 expiry, uses;
    bool temporary;
    GuildAdminInvite invite;
    bool invite_valid;
    u8 link_expiry, link_uses;
    bool link_temporary;
#if defined(MAICORD_TOUCH_SHELL)
    bool link_page;
#endif
    u64 copied_until;
    Picked icon;
    NativeFilePicker picker;
    bool picker_consumed;
    u64 created_guild_id, created_at;
    u32 color_index;
    // Privacy settings: the synced settings revision last projected.
    u64 settings_revision;
    Op op;
    bool queued, failed;
    u64 request_id, retry_at;
    Utf8View status;
    // Backs `status` while it says a picked icon is over its size limit.
    char size_error[192];
    char banks[2][1024];
    u32 bank_index;
};
Owner* owner;
u64 lifetime_serial;

struct Background {
    u64 account_scope;
    u64 leave_guild, leave_request, leave_retry;
    u64 leave_revision;
    char leave_title[192], leave_context[512];
    u16 leave_title_bytes, leave_context_bytes;
    Utf8View leave_status;
    bool leave_queued, leave_owner, leave_dialog, leave_done;
    u64 reorder_guild, reorder_request, reorder_retry;
    u32 position_count;
    bool reorder_queued;
#if defined(MAICORD_TOUCH_SHELL)
    u64 adopt_guild, adopt_request, adopt_retry;
    bool adopt_queued;
#endif
    char join_code[kGuildInviteCodeMaximumBytes];
    u8 join_code_bytes;
    bool join_pending, join_dialog;
    u64 join_revision;
    Utf8View join_status;
    // Read only below position_count: a reset clears the members above and leaves these 12 KiB unwritten.
    GuildAdminPosition positions[kGuildAdminMaximumPositions];
};
Background g_background{};
inline void reset_background() noexcept {
    clear_bytes(&g_background, static_cast<u32>(offsetof(Background, positions)));
}

ChatStateStore& state() noexcept { return g_app.account_ui->chat_state; }
bool background_scope() noexcept {
    if (!g_app.account_ui) return false;
    if (g_background.account_scope != g_app.plugin_account_scope_serial) {
        reset_background();
        g_background.account_scope = g_app.plugin_account_scope_serial;
    }
    return true;
}
bool lane_free() noexcept { return g_app.details_request_owner == MessageHistoryRequestOwner::none; }
inline void claim_lane(u64 id) noexcept {
    g_app.details_request_owner = MessageHistoryRequestOwner::channel_overview;
    g_app.details_request_id = id;
}
bool scope_current() noexcept {
    if (!owner || !application_account_available() || owner->account_scope != g_app.plugin_account_scope_serial ||
        owner->profile_id != g_app.account.status.profile_id)
        return false;
    if (owner->mode == Mode::invite || owner->mode == Mode::privacy) {
        const auto* guild = chat_state_store_find_guild(state(), owner->guild_id);
        return guild && guild->generation == owner->guild_generation && !guild->unavailable;
    }
    if (owner->mode == Mode::folder) {
        ApplicationGuildFolder folder{};
        return application_guild_folders_folder(owner->folder_id, &folder);
    }
    return true;
}
bool busy() noexcept { return owner && (owner->queued || owner->request_id); }
bool editable() noexcept { return owner && owner->scene.active && !busy() && !owner->created_guild_id; }

using Bank = TextBank;

using Editors = SettingsEditors<&owner, editable>;
void load_editor(const Utf8View& text, u32 limit) noexcept {
    application_composer_text_input_suspend();
    const u32 bytes = minimum<u32>(text.bytes, kNameBytes);
    copy_bytes(owner->name, text.data, bytes);
    message_composer_refresh_borrowed(&owner->model, bytes);
    message_composer_set_selection(&owner->model, bytes, bytes);
    bounded_edit_bind(&owner->binding, &owner->model, limit, false, owner->lifetime, Editors::ready, &owner->model);
}
Utf8View editor_text() noexcept { return message_composer_text(owner->model); }

Utf8View invite_link(Bank& bank) noexcept {
    const u32 start = bank.used;
    bank.add("https://discord.gg/");
    bank.add({owner->invite.code, owner->invite.code_bytes});
    return bank.since(start);
}
bool options_changed() noexcept {
    return !owner->invite_valid || owner->expiry != owner->link_expiry || owner->uses != owner->link_uses ||
           owner->temporary != owner->link_temporary;
}
Utf8View expiry_sentence(Bank& bank) noexcept {
    const u32 start = bank.used;
    const u32 seconds = kGuildInviteExpirySeconds[owner->link_expiry];
    if (!seconds) bank.add("This invite link does not expire.");
    else {
        bank.add("This invite link expires in ");
        bank.add(name_list_at(kExpiryLabels, owner->link_expiry));
        bank.add(".");
    }
    const u32 uses = kGuildInviteUses[owner->link_uses];
    if (uses == 1) bank.add(" It works once.");
    else if (uses) {
        bank.add(" It works ");
        bank.number(uses);
        bank.add(" times.");
    }
    return bank.since(start);
}
void queue(Op op) noexcept {
    owner->op = op;
    owner->queued = true;
    owner->failed = false;
    reset_value(&owner->status);
    owner->retry_at = 0;
    pump_message_history();
}

void release_icon() noexcept {
    if (owner->icon.data) pages_release(owner->icon.data);
    reset_value(&owner->icon);
}
bool read_icon(ConstSlice<wchar_t> path, Utf8View* error) noexcept {
    u8* data = nullptr;
    u32 total = 0;
#if defined(__ANDROID__)
    // An Android choice has no path (`path` is empty): the picker gives its contents as an upload source, and its
    // display name stands in where the error names the file.
    path = native_file_picker_filename(&owner->picker, 0);
    if (!application_image_source_read(native_file_picker_source(&owner->picker, 0), path, &data, &total, error,
                                       {owner->size_error, sizeof(owner->size_error)}))
        return false;
#else
    if (!application_image_file_read(path, &data, &total, error, {owner->size_error, sizeof(owner->size_error)}))
        return false;
#endif
    // The module prepares (crops/resizes) the image the same way at submit.
    Picked picked{data, total, {}};
    if (!application_guild_image_probe(GuildImageProfile::icon, {data, total}, &picked.info)) {
        *error = application_guild_image_error_text(GuildImageProfile::icon, picked.info.error, path, total,
                                                    {owner->size_error, sizeof(owner->size_error)});
        pages_release(data);
        return false;
    }
    release_icon();
    owner->icon = picked;
    return true;
}
// The one caller (application_guild_lifecycle_synchronize) calls it for an active owner with a running picker.
void poll_picker() noexcept {
    const auto status = native_file_picker_status(&owner->picker);
    if (status.phase != NativeFilePickerPhase::complete) return;
    if (!owner->picker_consumed) {
        owner->picker_consumed = true;
        Utf8View error{};
        if (status.ok() && status.count == 1 && owner->scene.active && owner->mode == Mode::create) {
            if (read_icon(native_file_picker_path(&owner->picker, 0), &error)) {
                owner->failed = false;
                reset_value(&owner->status);
            } else {
                owner->failed = true;
                owner->status = error;
            }
        } else if (!status.ok() && status.error != NativeFilePickerError::cancelled && owner->scene.active) {
            owner->failed = true;
            owner->status = utf8_literal("Couldn't open that file.");
        }
    }
    native_file_picker_release(&owner->picker, 0);
}
inline void default_server_name(Bank& bank) noexcept {
    const auto& ui = *g_app.account_ui;
    const auto* self = user_store_find(ui.user_store, ui.chat_state.self_user_id);
    const Utf8View name = self ? user_store_name(ui.user_store, *self) : Utf8View{};
    // The official client suggests "<name>'s server" within the 100 code point limit.
    u32 bytes = 0, codepoints = 0;
    while (bytes < name.bytes && codepoints < kServerNameCodepoints - 9) {
        const auto scalar = utf8_decode_one(name.data + bytes, name.bytes - bytes);
        if (!scalar.valid) break;
        bytes += scalar.width;
        ++codepoints;
    }
    if (bytes) {
        bank.add({name.data, bytes});
        bank.add("\xE2\x80\x99s server");
    } else bank.add("My server");
}

UiSettingsControl& add_control(u64 id, const Utf8View& label, const Utf8View& description, UiSettingsControlKind kind,
                               bool enabled, bool checked = false,
                               UiSettingsControlPresentation presentation = {UiSettingsVariant::standard, 0,
                                                                             kUiSettingsNoDefault}) noexcept {
    return control_row_add({owner->controls, owner->presentation, owner->avatar_media, &owner->control_count,
                            kControlCapacity},
                           id, label, description, kind, enabled, checked, presentation);
}
bool resolve_color(void*, u64 id, u32 choice, BackgroundTheme* theme) noexcept {
    if (id != control_color || choice > kGuildRoleColorCount) return false;
    const u32 color = choice ? kGuildRoleColors[choice - 1] : kGuildFolderDefaultColor;
    reset_value(theme);
    theme->colors[0] = color;
    theme->color_count = 1;
    return true;
}
Utf8View footer_status(Bank& bank) noexcept {
    if (owner->failed && owner->status.bytes) return owner->status;
    if (!application_account_connected()) return utf8_literal("Available when MaiCord is connected.");
    switch (owner->mode) {
    case Mode::invite:
        if (owner->request_id || owner->queued)
            return utf8_literal("Generating an invite link\xE2\x80\xA6");
        return options_changed() ? utf8_literal("Generate a new link to use these settings.") : expiry_sentence(bank);
    case Mode::create:
        if (owner->created_guild_id) return utf8_literal("Server created. Opening it\xE2\x80\xA6");
        if (owner->request_id || owner->queued) return utf8_literal("Creating your server\xE2\x80\xA6");
        return utf8_literal("By creating a server, you agree to Discord\xE2\x80\x99s Community Guidelines.");
    case Mode::folder:
        return owner->status.bytes ? owner->status : utf8_literal("Only you can see folders.");
    default: return {};
    }
}
#if !defined(MAICORD_TOUCH_SHELL)
void project_invite(Bank& bank) noexcept {
    auto& p = *owner;
    const bool edit = editable();
    // Streamer Mode's "Hide invite links": the link still copies.
    const Utf8View link = !p.invite_valid                    ? utf8_literal("Generating a link\xE2\x80\xA6")
                          : application_streamer_hide_invites() ? utf8_literal("Hidden; Use copy button")
                                                                : invite_link(bank);
    const bool copied = p.copied_until && clock_monotonic_milliseconds() < p.copied_until;
    const Utf8View sentence = p.invite_valid ? expiry_sentence(bank) : Utf8View{};
    add_control(control_link, link, sentence, UiSettingsControlKind::action, p.invite_valid, false,
                {copied ? UiSettingsVariant::positive : UiSettingsVariant::primary, 0, kUiSettingsNoDefault})
        .action_label = copied ? utf8_literal("Copied") : utf8_literal("Copy");
    name_list_views(expiry_views, kExpiryLabels, kGuildInviteExpiryCount);
    name_list_views(uses_views, kUsesLabels, kGuildInviteUsesCount);
    auto& expiry = add_control(control_expiry, utf8_literal("Expire after"), {}, UiSettingsControlKind::choice, edit);
    expiry.choices = {expiry_views, kGuildInviteExpiryCount};
    expiry.selected_choice = p.expiry;
    auto& uses = add_control(control_uses, utf8_literal("Max number of uses"), {}, UiSettingsControlKind::choice, edit);
    uses.choices = {uses_views, kGuildInviteUsesCount};
    uses.selected_choice = p.uses;
    add_control(control_temporary, utf8_literal("Grant temporary membership"),
                utf8_literal("Temporary members leave when they go offline unless they get a role."),
                UiSettingsControlKind::toggle, edit, p.temporary);
    p.footer = {footer_status(bank), utf8_literal("Generate a new link"), utf8_literal("Close"), true,
                application_account_connected() && !busy() && options_changed(), busy(), p.failed};
    const auto* channel = chat_state_store_find_channel(state(), p.channel_id);
    const auto* guild = chat_state_store_find_guild(state(), p.guild_id);
    const u32 start = bank.used;
    if (channel && guild) {
        bank.add("Share this link to invite people to ");
        bank.add(chat_state_store_guild_name(state(), *guild));
        bank.add(". They join in #");
        bank.add(chat_state_store_channel_name(state(), *channel));
        bank.add(".");
    }
    p.content.description = bank.since(start);
}
#endif
void project_create(Bank& bank) noexcept {
    auto& p = *owner;
    const bool edit = editable();
    const u32 start = bank.used;
    if (p.icon.data) {
        bank.number(p.icon.info.width);
        bank.add("\xC3\x97");
        bank.number(p.icon.info.height);
        bank.add(p.icon.info.resized ? utf8_literal(" image, resized for upload.") : utf8_literal(" image."));
    }
    const Utf8View icon_text = p.icon.data ? bank.since(start)
                                           : utf8_literal("Optional. PNG, GIF, JPEG or WebP; square works best.");
    add_control(control_icon, utf8_literal("Server icon"), icon_text, UiSettingsControlKind::action,
                edit && application_account_connected() && !p.picker.runtime)
        .action_label = p.icon.data ? utf8_literal("Change") : utf8_literal("Upload");
    if (p.icon.data)
        add_control(control_icon_remove, utf8_literal("Remove icon"), {}, UiSettingsControlKind::action, edit, false,
                    {UiSettingsVariant::standard, ui_settings_presentation_compact, kUiSettingsNoDefault})
            .action_label = utf8_literal("Remove");
    p.editor = settings_layer_editor_view(&p.layer, control_name, p.model, utf8_literal("Server name"), edit);
    add_control(control_name, utf8_literal("Server name"), {}, UiSettingsControlKind::edit, edit).editor = &p.editor;
    add_control(control_join_category, utf8_literal("Got an invite?"), {}, UiSettingsControlKind::category,
                true);
    add_control(control_join, utf8_literal("Join a server"),
                utf8_literal("Enter an invite link to join a server you were invited to."),
                UiSettingsControlKind::action, edit)
        .action_label = utf8_literal("Join a server");
    const auto name = editor_text();
    const auto valid = utf8_validate(name);
    bool visible = false;
    for (u32 i = 0; i < name.bytes; ++i) visible = visible || name.data[i] != ' ';
    const bool ready = valid.valid && valid.codepoints >= kGuildCreateNameMinimum && visible;
    p.footer = {footer_status(bank), utf8_literal("Create"), utf8_literal("Cancel"), true,
                ready && application_account_connected() && !busy() && !p.created_guild_id,
                busy() || p.created_guild_id, p.failed};
    p.content.description =
        utf8_literal("Give your new server a personality with a name and an icon. You can always change it later.");
}
void project_folder(Bank& bank) noexcept {
    auto& p = *owner;
    ApplicationGuildFolder folder{};
    const bool known = application_guild_folders_folder(p.folder_id, &folder);
    p.editor = settings_layer_editor_view(&p.layer, control_name, p.model,
                                          known ? bank.add({folder.placeholder, folder.placeholder_bytes})
                                                : utf8_literal("Folder name"),
                                          known);
    add_control(control_name, utf8_literal("Folder name"), {}, UiSettingsControlKind::edit, known).editor = &p.editor;
    p.color_labels[0] = utf8_literal("Default");
    for (u32 i = 0; i < kGuildRoleColorCount; ++i) p.color_labels[i + 1] = utf8_literal("Colour");
    auto& colors = add_control(control_color, utf8_literal("Folder colour"), {}, UiSettingsControlKind::swatches, known);
    colors.choices = {p.color_labels, kGuildRoleColorCount + 1};
    colors.selected_choice = p.color_index;
    p.footer = {footer_status(bank), utf8_literal("Done"), utf8_literal("Cancel"), true,
                known && application_account_connected(), false, p.failed};
    reset_value(&p.content.description);
}
// Privacy settings: the official client's per-server modal. Each switch edits one
// privacy.*_guild_ids list of the synced settings at once (batched into the
// settings-proto PATCH); USER_SETTINGS_PROTO_UPDATE repaints it live.
GuildPrivacyList privacy_list(u64 control) noexcept {
    return control == control_privacy_dms        ? GuildPrivacyList::direct_messages
           : control == control_privacy_requests ? GuildPrivacyList::message_requests
           : control == control_privacy_activity ? GuildPrivacyList::activity_status
                                                 : GuildPrivacyList::activity_joining;
}
bool privacy_allowed(u64 control) noexcept {
    return !application_user_settings_guild_restricted(privacy_list(control), owner->guild_id);
}
void project_privacy(Bank& bank) noexcept {
    auto& p = *owner;
    p.settings_revision = application_user_settings_revision();
    const bool connected = application_account_connected();
    const bool ready = application_user_settings_ready() && connected;
    const bool dms = privacy_allowed(control_privacy_dms);
    add_control(control_privacy_dms, utf8_literal("Direct messages"),
                utf8_literal("Members of this server can send me direct messages."),
                UiSettingsControlKind::toggle, ready, dms);
    add_control(control_privacy_requests, utf8_literal("Message requests"),
                utf8_literal("If direct messages are enabled, filter messages from server members you may not know."),
                UiSettingsControlKind::toggle, ready && dms, dms && privacy_allowed(control_privacy_requests));
    add_control(control_privacy_activity, utf8_literal("Activity status"),
                utf8_literal("Show my activity in this server."), UiSettingsControlKind::toggle, ready,
                privacy_allowed(control_privacy_activity));
    add_control(control_privacy_joining, utf8_literal("Activity joining"),
                utf8_literal("Members can join my activity in this server."), UiSettingsControlKind::toggle,
                ready, privacy_allowed(control_privacy_joining));
    const Utf8View failure = application_user_settings_failure();
    const Utf8View status = p.failed && p.status.bytes ? p.status
                            : failure.bytes            ? failure
                            : !connected               ? utf8_literal("Available when MaiCord is connected.")
                            : !ready                   ? utf8_literal("Loading your Discord settings\xE2\x80\xA6")
                                                       : Utf8View{};
    p.footer = {status, utf8_literal("Done"), utf8_literal("Global settings"), true, true, false,
                p.failed || failure.bytes != 0};
    const auto* guild = chat_state_store_find_guild(state(), p.guild_id);
    p.content.description = guild ? bank.add(chat_state_store_guild_name(state(), *guild)) : Utf8View{};
}
#if defined(MAICORD_TOUCH_SHELL)
// The touch invite page's people (Discord's suggestions): the conversations (DMs and group DMs) the search matches, then
// the friends without one, and each invite sent from the page: to a conversation, or to a friend whose DM opens first.
struct InviteSend {
    u64 id;      // the row's: the conversation, or the friend
    u64 channel; // the conversation the invite goes to (a friend's DM once it opened)
    u64 nonce;   // the outbox's message
    bool user;
    InvitePageSend send;
};
struct InvitePeople {
    QuickSwitcherController conversations, friends;
    InvitePageRow rows[kInvitePageRows];
    UiSettingsAvatarMedia avatars[kInvitePageRows];
    u64 peers[kInvitePageRows]; // a one-to-one DM's other user; zero for a group DM
    bool users[kInvitePageRows];
    InviteSend sends[kInvitePageRows];
    u32 count, send_count;
};
InvitePeople* g_people;

QuickSwitcherScope people_scope() noexcept {
    return {g_app.plugin_account_scope_serial, g_app.account.status.profile_id, state().self_user_id};
}
QuickSwitcherSources people_sources() noexcept {
    return {&state(), &g_app.account_ui->user_store, application_friends_relationships()};
}
// Matches the people to the search; true when the lists changed.
bool match_people() noexcept {
    if (!g_people && !(g_people = owner_allocate<InvitePeople>())) return false;
    const Utf8View query = editor_text();
    char conversations[kQuickSwitcherQueryMaximumBytes];
    const u32 bytes = minimum<u32>(query.bytes, sizeof(conversations) - 1);
    // "@" lists the DMs and group DMs alone.
    conversations[0] = '@';
    copy_bytes(conversations + 1, query.data, bytes);
    const bool listed = quick_switcher_synchronize(&g_people->conversations, people_scope(), people_sources(),
                                                   {conversations, bytes + 1}, QuickSwitcherMode::forwarding);
    return quick_switcher_synchronize(&g_people->friends, people_scope(), people_sources(), {query.data, bytes},
                                      QuickSwitcherMode::friends) ||
           listed;
}
InviteSend* find_send(u64 id, u64 peer, bool user) noexcept {
    for (u32 i = 0; i < g_people->send_count; ++i) {
        InviteSend& s = g_people->sends[i];
        if ((s.user == user && s.id == id) || (!user && s.channel == id) || (peer && s.user && s.id == peer))
            return &s;
    }
    return nullptr;
}
void list_people() noexcept {
    auto& people = *g_people;
    people.count = 0;
    const auto add = [&](u64 id, const char* label, u16 label_bytes, u64 peer, bool user, Utf8View hash) noexcept {
        if (people.count >= kInvitePageRows) return;
        const InviteSend* sent = find_send(id, peer, user);
        const u32 i = people.count++;
        people.rows[i] = {id, {label, label_bytes}, sent ? sent->send : InvitePageSend::idle};
        people.peers[i] = peer;
        people.users[i] = user;
        people.avatars[i] = peer ? application_listed_user_avatar_media(peer, hash, 0) : UiSettingsAvatarMedia{};
    };
    for (u32 i = 0; i < people.conversations.count; ++i) {
        const QuickSwitcherRow& row = people.conversations.rows[i];
        if (row.target.kind == QuickSwitcherKind::private_channel || row.target.kind == QuickSwitcherKind::group_private)
            add(row.target.channel_id, row.label, row.label_bytes,
                row.target.kind == QuickSwitcherKind::private_channel ? row.target.user_id : 0, false,
                {row.avatar_hash, row.avatar_hash_bytes});
    }
    const u32 conversations = people.count;
    for (u32 i = 0; i < people.friends.count; ++i) {
        const QuickSwitcherRow& row = people.friends.rows[i];
        bool listed = false;
        for (u32 j = 0; j < conversations && !listed; ++j) listed = people.peers[j] == row.target.user_id;
        if (!listed)
            add(row.target.user_id, row.label, row.label_bytes, row.target.user_id, true,
                {row.avatar_hash, row.avatar_hash_bytes});
    }
}
ControlRows invite_rows() noexcept {
    return {owner->controls, owner->presentation, owner->avatar_media, &owner->control_count, kControlCapacity};
}
// Discord's "Invite a friend": the share buttons, the search, the link's age and the people; or its Link Settings.
void project_invite_touch(Bank& bank) noexcept {
    auto& p = *owner;
    p.content.description = {};
    if (p.link_page) {
        name_list_views(expiry_views, kExpiryLabels, kGuildInviteExpiryCount);
        name_list_views(uses_views, kUsesLabels, kGuildInviteUsesCount);
        invite_link_page_project({{expiry_views, kGuildInviteExpiryCount}, {uses_views, kGuildInviteUsesCount}, p.expiry,
                                  p.uses, p.temporary, editable()},
                                 invite_rows());
        p.content.title = kInviteLinkPageTitle;
        p.footer = {{}, utf8_literal("Save"), {}, true,
                    application_account_connected() && !busy() && options_changed(), busy(), p.failed};
        return;
    }
    p.content.title = kInvitePageTitle;
    p.footer = {};
    match_people();
    if (g_people) list_people();
    const auto* guild = chat_state_store_find_guild(state(), p.guild_id);
    const u32 start = bank.used;
    bank.add("Invite friends to ");
    if (guild) bank.add(chat_state_store_guild_name(state(), *guild));
    const Utf8View placeholder = bank.since(start);
    const Utf8View sentence = p.failed && p.status.bytes ? p.status : p.invite_valid ? expiry_sentence(bank) : Utf8View{};
    p.editor = settings_layer_editor_view(&p.layer, invite_page_search, p.model, placeholder, true);
    invite_page_project({placeholder, sentence, p.invite_valid, &p.editor,
                         {g_people ? g_people->rows : nullptr, g_people ? g_people->count : 0},
                         g_people ? g_people->avatars : nullptr},
                        invite_rows());
}
#endif
bool project() noexcept {
    if (!owner || !owner->scene.active) return true;
    auto& p = *owner;
    p.bank_index ^= 1;
    Bank bank{p.banks[p.bank_index], sizeof(p.banks[0]), 0};
    p.control_count = 0;
    if (p.mode == Mode::invite)
#if defined(MAICORD_TOUCH_SHELL)
        project_invite_touch(bank);
#else
        project_invite(bank);
#endif
    else if (p.mode == Mode::create) project_create(bank);
    else if (p.mode == Mode::privacy) project_privacy(bank);
    else project_folder(bank);
    p.content.controls = {p.controls, p.control_count};
    p.content.presentation = p.presentation;
    p.content.avatar_media = p.avatar_media;
    p.content.footer = &p.footer;
    ++p.content.revision;
    return settings_modal_update(p);
}
bool repaint() noexcept { return settings_modal_present(project()); }

void open_menu(Menu menu, const UiRect& anchor) noexcept {
    auto& p = *owner;
    const bool expiry = menu == Menu::expiry;
    const u32 count = expiry ? kGuildInviteExpiryCount : kGuildInviteUsesCount;
    const u32 selected = expiry ? p.expiry : p.uses;
    for (u32 i = 0; i < count; ++i)
        popup_item_set(&p.popup_items[i], (expiry ? expiry_views : uses_views)[i], kMenuChoiceBase + i,
                       static_cast<u16>(popup_item_enabled | (i == selected ? popup_item_checked : 0)));
    p.menu = menu;
    settings_layer_open_choice(&p.layer, p.guild_id, {p.popup_items, count}, anchor, 200);
}
void copy_link() noexcept {
    auto& p = *owner;
    if (!p.invite_valid) return;
    char text[64];
    Bank bank{text, sizeof(text), 0};
    const auto link = invite_link(bank);
    if (application_copy_text(link, kToastInviteCopied, kToastLinkCopyFailed))
        p.copied_until = deadline_after(clock_monotonic_milliseconds(), kCopiedMs);
}
void start_pick() noexcept {
    auto& p = *owner;
    if (p.picker.runtime || !application_account_connected() || !editable()) return;
    p.picker_consumed = false;
    if (native_file_picker_start(&p.picker, g_app.window, 1, utf8_literal("Choose a server icon")) !=
        NativeFilePickerError::none) {
        p.failed = true;
        p.status = utf8_literal("Couldn't open the file picker.");
    }
}
void save_folder() noexcept {
    auto& p = *owner;
    const u32 color = p.color_index && p.color_index <= kGuildRoleColorCount ? kGuildRoleColors[p.color_index - 1]
                                                                            : kGuildFolderDefaultColor;
    const auto result = application_guild_folders_edit(p.folder_id, editor_text(), color, p.color_index != 0);
    if (result == GuildFolderEditError::none || result == GuildFolderEditError::unchanged) {
        application_guild_lifecycle_close();
        return;
    }
    p.failed = true;
    p.status = utf8_literal("This folder couldn't be saved.");
}
#if defined(MAICORD_TOUCH_SHELL)
// Sends the invite's URL to the send's conversation (invite_page_send): Sent once the outbox delivered it.
void send_invite(InviteSend& s) noexcept {
    auto& ui = *g_app.account_ui;
    const auto queued = invite_page_send(&ui.message_composer_controller, s.channel,
                                         {owner->invite.code, owner->invite.code_bytes}, state().self_user_id,
                                         clock_unix_milliseconds(), clock_monotonic_milliseconds());
    s.nonce = queued.ok() ? queued.nonce : 0;
    s.send = queued.ok() ? InvitePageSend::sending : InvitePageSend::failed;
    if (queued.ok()) pump_message_history();
}
void invite_row(u32 index) noexcept {
    auto& people = *g_people;
    if (!owner->invite_valid || index >= people.count) return;
    const InvitePageRow& row = people.rows[index];
    const bool user = people.users[index];
    InviteSend* s = find_send(row.id, people.peers[index], user);
    if (!s) {
        if (people.send_count >= kInvitePageRows) return;
        s = &people.sends[people.send_count++];
        *s = {row.id, user ? 0 : row.id, 0, user, InvitePageSend::idle};
    }
    if (s->send == InvitePageSend::sending || s->send == InvitePageSend::sent) return;
    auto& ui = *g_app.account_ui;
    // A failed message leaves the outbox before its retry.
    if (s->nonce)
        (void)message_composer_controller_discard_failed(&ui.message_composer_controller, s->nonce);
    s->nonce = 0;
    if (!s->channel) s->channel = private_conversation_cached(state(), row.id);
    if (s->channel) {
        send_invite(*s);
        return;
    }
    // The DM opens as any does, except that it does not take the user there: its navigation intent is already old.
    auto& request = ui.private_conversation;
    if (!private_conversation_begin(&request, state(), PrivateConversationOperation::open, row.id)) {
        s->send = InvitePageSend::failed;
        return;
    }
    request.intent_revision = state().navigation_intent_revision - 1;
    s->send = InvitePageSend::sending;
    pump_message_history();
}
// Follows the invites on their way: a friend's DM that opened takes its invite, a message the outbox delivered (or
// dropped once done) is Sent, a failed one Retry. True when a row's state changed.
bool follow_sends() noexcept {
    if (!g_people) return false;
    auto& ui = *g_app.account_ui;
    bool changed = false;
    for (u32 i = 0; i < g_people->send_count; ++i) {
        InviteSend& s = g_people->sends[i];
        if (s.send != InvitePageSend::sending) continue;
        const InvitePageSend before = s.send;
        if (!s.nonce) {
            const auto& request = ui.private_conversation;
            if (request.target_id == s.id && request.phase == PrivateConversationPhase::failed)
                s.send = InvitePageSend::failed;
            else if ((s.channel = private_conversation_cached(state(), s.id)) != 0) send_invite(s);
        } else {
            const MessageComposerRequest* sent = nullptr;
            for (const auto& r : ui.message_composer_controller.requests)
                if (r.occupied && r.nonce == s.nonce) sent = &r;
            if (!sent || sent->phase == MessageComposerRequestPhase::confirmed)
                s.send = InvitePageSend::sent;
            else if (sent->phase == MessageComposerRequestPhase::failed) s.send = InvitePageSend::failed;
        }
        changed = changed || s.send != before;
    }
    return changed;
}
// The touch invite page's own rows (true when it took the activation): Share Invite and Copy Link, the search field,
// Edit invite link, a person's Invite, and Link Settings' rows.
bool activate_invite_touch(const SettingsLayerActivation& activation) noexcept {
    auto& p = *owner;
    const auto target = activation.value.target;
    const u64 id = target.control_id;
    if (id == invite_page_share) {
#if defined(__ANDROID__)
        if (activation.value.selected_choice == 0 && p.invite_valid) {
            char text[64];
            Bank bank{text, sizeof(text), 0};
            application_android_share_text(invite_link(bank));
            return true;
        }
#endif
        copy_link();
    } else if (id == invite_page_search) {
        settings_layer_focus(&p.layer, target);
        return true;
    } else if (id == invite_page_age) {
        p.link_page = true;
    } else if (const u32 index = invite_page_row_index(id); index != ~0u) {
        if (g_people) invite_row(index);
    } else if (id == invite_link_expiry || id == invite_link_uses) {
        if (editable()) open_menu(id == invite_link_expiry ? Menu::expiry : Menu::uses, activation.anchor);
        return true;
    } else if (id == invite_link_temporary) {
        if (!editable()) return true;
        p.temporary = activation.value.checked;
        ui_settings_scene_animate_toggle(&p.scene, target, activation.value.checked, clock_monotonic_milliseconds());
    } else {
        return false;
    }
    repaint();
    return true;
}
#endif
void activate(SettingsLayer*, const SettingsLayerActivation& activation) noexcept {
    auto& p = *owner;
    const auto target = activation.value.target;
    switch (target.kind) {
    case UiSettingsTargetKind::reset: {
        // Privacy: the secondary button opens the global DM settings, as
        // the official client's modal links to them.
        const bool privacy = p.mode == Mode::privacy;
        application_guild_lifecycle_close();
        if (privacy) application_settings_open_key(utf8_literal("content.dms"));
        return;
    }
    case UiSettingsTargetKind::close:
        application_guild_lifecycle_close();
        return;
    case UiSettingsTargetKind::save:
#if defined(MAICORD_TOUCH_SHELL)
        if (p.mode == Mode::invite && p.link_page) {
            if (options_changed() && !busy()) queue(Op::invite);
            p.link_page = false;
        } else
#endif
        if (p.mode == Mode::invite && options_changed() && !busy()) queue(Op::invite);
        else if (p.mode == Mode::create && p.footer.can_save) queue(Op::create);
        else if (p.mode == Mode::folder) save_folder();
        repaint();
        return;
    case UiSettingsTargetKind::control: break;
    default: return;
    }
#if defined(MAICORD_TOUCH_SHELL)
    if (p.mode == Mode::invite && activate_invite_touch(activation)) return;
#endif
    const u64 id = target.control_id;
    if (id == control_name) {
        settings_layer_focus(&p.layer, target);
        return;
    }
    if (id == control_link) {
        copy_link();
    } else if (!editable()) {
        return;
    } else if (id == control_expiry) {
        open_menu(Menu::expiry, activation.anchor);
        return;
    } else if (id == control_uses) {
        open_menu(Menu::uses, activation.anchor);
        return;
    } else if (id == control_temporary) {
        p.temporary = activation.value.checked;
        ui_settings_scene_animate_toggle(&p.scene, target, activation.value.checked, clock_monotonic_milliseconds());
    } else if (id == control_icon) {
        start_pick();
    } else if (id == control_icon_remove) {
        release_icon();
    } else if (id == control_join) {
        application_guild_lifecycle_close();
        application_guild_lifecycle_open_join();
        return;
    } else if (id == control_color) {
        p.color_index = activation.value.selected_choice <= kGuildRoleColorCount ? activation.value.selected_choice : 0;
    } else if (p.mode == Mode::privacy && id >= control_privacy_dms && id <= control_privacy_joining) {
        // A switch on allows the server: its ID leaves the restricted list.
        const bool allowed = activation.value.checked;
        if (!application_user_settings_set_guild_restricted(privacy_list(id), p.guild_id, !allowed)) {
            p.failed = true;
            p.status = utf8_literal("This setting couldn\xE2\x80\x99t be changed right now.");
            repaint();
            return;
        }
        ui_settings_scene_animate_toggle(&p.scene, target, allowed, clock_monotonic_milliseconds());
    } else {
        return;
    }
    p.failed = false;
    repaint();
}
void choose(SettingsLayer*, u32 action) noexcept {
    auto& p = *owner;
    const Menu menu = p.menu;
    p.menu = Menu::none;
    if (!editable() || action < kMenuChoiceBase) return;
    const u32 index = action - kMenuChoiceBase;
    if (menu == Menu::expiry && index < kGuildInviteExpiryCount) p.expiry = static_cast<u8>(index);
    else if (menu == Menu::uses && index < kGuildInviteUsesCount) p.uses = static_cast<u8>(index);
    else return;
    repaint();
}
bool edited(SettingsLayer*, u64 control) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    if (control == invite_page_search) return true;
#endif
    if (control != control_name) return false;
    owner->failed = false;
    return true;
}
SettingsLayerEditor editor_hook(SettingsLayer*, u64 control) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    if (control == invite_page_search && owner->mode == Mode::invite)
        return {&owner->model, &owner->binding, false};
#endif
    return control != control_name || owner->mode == Mode::invite
               ? SettingsLayerEditor{}
               : SettingsLayerEditor{&owner->model, &owner->binding, false};
}
constexpr SettingsLayerHooks kHooks{editor_hook, edited, activate, choose,
                                    [](SettingsLayer*) noexcept { application_guild_lifecycle_close(); },
                                    [](SettingsLayer*) noexcept { return repaint(); }, nullptr,
                                    [](SettingsLayer*) noexcept { return editable(); }};

bool ensure_owner() noexcept {
    if (owner) return true;
    owner = settings_modal_allocate<Owner>(kHooks);
    if (!owner) return false;
    message_composer_initialize(&owner->model, {owner->name, kNameBytes});
    return true;
}
bool can_open() noexcept {
    return application_account_available() && g_app.renderer_ready && !g_app.text_form && !application_channel_overview_active() &&
           ensure_owner() && !busy();
}
// Callers check can_open() and fill their mode's fields first.
bool open_modal(Mode mode, Utf8View title, u64 focus) noexcept {
    settings_modal_yield();
    auto& p = *owner;
    const u32 title_bytes = minimum<u32>(title.bytes, sizeof(p.title));
    if (title.data != p.title) copy_bytes(p.title, title.data, title_bytes);
    // A previous modal's create request may still be outstanding; its
    // response is matched by ID and dropped.
    p.lifetime = ++lifetime_serial;
    p.mode = mode;
    p.menu = Menu::none;
    p.account_scope = g_app.plugin_account_scope_serial;
    p.profile_id = g_app.account.status.profile_id;
    p.queued = p.failed = false;
    p.op = Op::none;
    reset_value(&p.status);
    p.copied_until = 0;
    if (!settings_dialog_begin(p, kPage, {p.title, title_bytes})) return false;
    ui_settings_scene_bind_palette(&p.scene, {owner, resolve_color, ++p.palette_revision});
    if (settings_dialog_show(p, kPage, focus, true, project) && repaint()) return true;
    application_guild_lifecycle_close(false);
    return false;
}

bool leave_valid(TextFormOwnerKey key) noexcept {
    return background_scope() && key.scope == g_background.account_scope && g_background.leave_dialog &&
           key.item == g_background.leave_guild;
}
bool leave_save(TextFormOwnerKey key, Utf8View) noexcept {
    if (!leave_valid(key)) return true;
    auto& b = g_background;
    if (b.leave_owner || b.leave_done) return true;
    if (b.leave_queued || b.leave_request) return false;
    b.leave_queued = true;
    b.leave_status = utf8_literal("Leaving\xE2\x80\xA6");
    ++b.leave_revision;
    pump_message_history();
    return false;
}
ApplicationTextFormProgress leave_progress(TextFormOwnerKey) noexcept {
    auto& b = g_background;
    ApplicationTextFormProgress progress{};
    progress.status = b.leave_status;
    progress.revision = b.leave_revision;
    progress.editable = false;
    progress.accept = b.leave_owner ? utf8_literal("Got it") : utf8_literal("Leave server");
    progress.can_accept = b.leave_owner || (!b.leave_queued && !b.leave_request);
    progress.can_cancel = !b.leave_owner;
    progress.complete = b.leave_done || !chat_state_store_find_guild(state(), b.leave_guild);
    return progress;
}
void leave_closed(TextFormOwnerKey) noexcept {
    g_background.leave_dialog = false;
    // An unsent leave is dropped with its dialog; one in flight finishes.
    g_background.leave_queued = false;
}

bool join_valid(TextFormOwnerKey key) noexcept {
    return background_scope() && key.scope == g_background.account_scope && g_background.join_dialog;
}
// An invite link (with or without its scheme) or a bare invite code.
inline bool parse_invite(Utf8View text, char* code, u8* bytes) noexcept {
    while (text.bytes && (text.data[0] == ' ' || text.data[0] == '\t')) {
        ++text.data;
        --text.bytes;
    }
    while (text.bytes && (text.data[text.bytes - 1] == ' ' || text.data[text.bytes - 1] == '\t'))
        --text.bytes;
    if (guild_invite_code_valid(text.data, text.bytes) && text.bytes <= kGuildInviteCodeMaximumBytes) {
        copy_bytes(code, text.data, text.bytes);
        *bytes = static_cast<u8>(text.bytes);
        return true;
    }
    char url[300];
    u32 used = 0;
    bool scheme = false;
    for (u32 i = 0; i + 2 < text.bytes && !scheme; ++i)
        scheme = text.data[i] == ':' && text.data[i + 1] == '/' && text.data[i + 2] == '/';
    if (!scheme) {
        copy_bytes(url, "https://", 8);
        used = 8;
    }
    if (text.bytes > sizeof(url) - used) return false;
    copy_bytes(url + used, text.data, text.bytes);
    used += text.bytes;
    InviteLink link{};
    if (!message_markdown_invite_link({url, used}, &link) || invite_link_event(link) ||
        link.code_bytes > kGuildInviteCodeMaximumBytes)
        return false;
    copy_bytes(code, link.code, link.code_bytes);
    *bytes = link.code_bytes;
    return true;
}
bool join_save(TextFormOwnerKey key, Utf8View text) noexcept {
    if (!join_valid(key)) return true;
    auto& b = g_background;
    if (!parse_invite(text, b.join_code, &b.join_code_bytes)) {
        b.join_status = utf8_literal("Enter a valid invite link or code, like https://discord.gg/abc123.");
        ++b.join_revision;
        return false;
    }
    b.join_pending = true;
    return true;
}
ApplicationTextFormProgress join_progress(TextFormOwnerKey) noexcept {
    ApplicationTextFormProgress progress{};
    progress.status = g_background.join_status;
    progress.revision = g_background.join_revision;
    progress.accept = utf8_literal("Join server");
    return progress;
}
void join_closed(TextFormOwnerKey) noexcept { g_background.join_dialog = false; }

struct IdParse {
    u64 id;
    bool seen;
};
bool visit_id(void* opaque, JsonString name, JsonValue value) noexcept {
    auto& p = *static_cast<IdParse*>(opaque);
    if (!json_string_equals_ascii(name, utf8_literal("id"))) return true;
    p.seen = !p.seen && json_value_to_snowflake(value, &p.id);
    return p.seen;
}
inline u64 created_id(Utf8View body, Slice<u32> scratch) noexcept {
    const auto scanned = json_scan_structurals_avx1(body, scratch);
    if (!scanned.ok()) return 0;
    IdParse p{};
    return json_visit_root_object(body, {scratch.data, scanned.count}, 32, visit_id, &p).ok() && p.seen ? p.id : 0;
}
Utf8View failure(const RestClientResponse& response) noexcept {
    if (!response.transport_ok()) return utf8_literal("Couldn't reach Discord. Try again.");
    if (response.status_code == 429) return utf8_literal("Slow down. Try again in a moment.");
    if (response.status_code == 403) return utf8_literal("You are not allowed to do this.");
    return {};
}
}

bool application_guild_lifecycle_open_invite(u64 guild_id, u64 channel_id) noexcept {
    if (!application_account_available()) return false;
    const auto& s = state();
    const auto* guild = chat_state_store_find_guild(s, guild_id);
    const u64 selected = channel_id                                                     ? channel_id
                         : !s.home_selected && s.selected_guild_id == guild_id ? s.selected_channel_id
                                                                                : 0;
    const u64 channel = guild_context_invite_channel(s, guild_id, selected);
    if (!guild || !channel || !can_open()) return false;
    Bank bank{owner->title, sizeof(owner->title), 0};
    bank.add("Invite friends to ");
    bank.add(chat_state_store_guild_name(s, *guild));
    owner->guild_id = guild_id;
    owner->guild_generation = guild->generation;
    owner->channel_id = channel;
    owner->expiry = owner->link_expiry = kGuildInviteDefaultExpiry;
    owner->uses = owner->link_uses = 0;
    owner->temporary = owner->link_temporary = false;
    owner->invite_valid = false;
    reset_value(&owner->invite);
#if defined(MAICORD_TOUCH_SHELL)
    // Discord's "Invite a friend": its title alone in the header, the search field empty, no invite sent yet.
    owner->link_page = false;
    if (g_people) g_people->send_count = 0;
    if (!open_modal(Mode::invite, kInvitePageTitle, 0)) return false;
    load_editor({}, kQuickSwitcherQueryMaximumBytes - 1);
#else
    if (!open_modal(Mode::invite, {owner->title, bank.used}, control_link)) return false;
#endif
    // The official client makes the default link at once (7 days, no limit).
    queue(Op::invite);
    return repaint();
}

bool application_guild_lifecycle_open_create() noexcept {
    if (!can_open()) return false;
    release_icon();
    owner->created_guild_id = 0;
    if (!open_modal(Mode::create, utf8_literal("Create a server"), control_name)) return false;
    char name[kNameBytes];
    Bank bank{name, sizeof(name), 0};
    default_server_name(bank);
    load_editor(bank.since(0), kServerNameCodepoints);
    return repaint();
}

bool application_guild_lifecycle_open_folder(u64 folder_id) noexcept {
    ApplicationGuildFolder folder{};
    if (!folder_id || !application_guild_folders_folder(folder_id, &folder) || !can_open()) return false;
    owner->folder_id = folder_id;
    owner->color_index = 0;
    for (u32 i = 0; folder.has_color && i < kGuildRoleColorCount; ++i)
        if (kGuildRoleColors[i] == folder.color) owner->color_index = i + 1;
    if (!open_modal(Mode::folder, utf8_literal("Folder settings"), control_name)) return false;
    // A longer name set elsewhere stays editable; new text keeps the limit.
    const u32 existing = utf8_validate({folder.name, folder.name_bytes}).codepoints;
    load_editor({folder.name, folder.name_bytes}, maximum(kFolderNameCodepoints, existing));
    return repaint();
}

bool application_guild_lifecycle_open_privacy(u64 guild_id) noexcept {
    const auto* guild = application_account_available() ? chat_state_store_find_guild(state(), guild_id) : nullptr;
    if (!guild || guild->unavailable || !can_open()) return false;
    owner->guild_id = guild_id;
    owner->guild_generation = guild->generation;
    owner->settings_revision = 0;
    return open_modal(Mode::privacy, utf8_literal("Privacy settings"), control_privacy_dms) && repaint();
}

void application_guild_lifecycle_open_join() noexcept {
    if (!application_account_available() || !background_scope() || g_app.text_form || application_channel_overview_active())
        return;
    auto& b = g_background;
    reset_value(&b.join_status);
    ++b.join_revision;
    ApplicationTextFormRequest request{utf8_literal("Join a server"),
                                       utf8_literal("Paste an invite to join a server."),
                                       utf8_literal("Invite link"),
                                       utf8_literal("Join server"),
                                       {},
                                       {b.account_scope, 0x4A4F494E, 1},
                                       join_valid,
                                       join_save,
                                       200,
                                       false};
    request.single_line = true;
    request.progress = join_progress;
    request.closed = join_closed;
    b.join_dialog = true;
    if (!application_text_form_open(request)) b.join_dialog = false;
}

bool application_guild_lifecycle_leave(u64 guild_id) noexcept {
    if (!application_account_available() || !background_scope() || g_app.text_form) return false;
    const auto& s = state();
    const auto* guild = chat_state_store_find_guild(s, guild_id);
    if (!guild || guild->unavailable) return false;
    auto& b = g_background;
    if (b.leave_request) return false;
    b.leave_guild = guild_id;
    b.leave_owner = guild_context_owner(s, guild_id);
    b.leave_done = b.leave_queued = false;
    reset_value(&b.leave_status);
    ++b.leave_revision;
    const Utf8View name = chat_state_store_guild_name(s, *guild);
    Bank title{b.leave_title, sizeof(b.leave_title), 0};
    Bank context{b.leave_context, sizeof(b.leave_context), 0};
    if (b.leave_owner) {
        title.add("You own this server");
        context.add("Transfer ownership of ");
        context.add(name);
        context.add(" to someone else in Server settings, or delete the server, before you leave.");
    } else {
        title.add("Leave \xE2\x80\x98");
        title.add(name);
        title.add("\xE2\x80\x99");
        context.add("Leave ");
        context.add(name);
        context.add("? To come back you need a new invite.");
    }
    b.leave_title_bytes = static_cast<u16>(title.used);
    b.leave_context_bytes = static_cast<u16>(context.used);
    ApplicationTextFormRequest request{{b.leave_title, b.leave_title_bytes},
                                       {b.leave_context, b.leave_context_bytes},
                                       {},
                                       b.leave_owner ? utf8_literal("Got it") : utf8_literal("Leave server"),
                                       {},
                                       {b.account_scope, 0x4C45415645, guild_id},
                                       leave_valid,
                                       leave_save,
                                       0,
                                       true};
    request.progress = leave_progress;
    request.closed = leave_closed;
    request.danger = !b.leave_owner;
    b.leave_dialog = true;
    if (!application_text_form_open(request)) {
        b.leave_dialog = false;
        return false;
    }
    return true;
}

bool application_guild_lifecycle_reorder_channels(u64 guild_id, ConstSlice<GuildAdminPosition> positions) noexcept {
    if (!application_account_available() || !background_scope() || !guild_id) return false;
    auto& b = g_background;
    if (b.reorder_queued || b.reorder_request) return false;
    copy_bytes(b.positions, positions.data, positions.count * static_cast<u32>(sizeof(GuildAdminPosition)));
    b.position_count = positions.count;
    b.reorder_guild = guild_id;
    b.reorder_queued = true;
    b.reorder_retry = 0;
    pump_message_history();
    return true;
}

#if defined(MAICORD_TOUCH_SHELL)
bool application_guild_lifecycle_adopt_tag(u64 guild_id) noexcept {
    if (!application_account_available() || !background_scope() || !guild_id) return false;
    auto& b = g_background;
    if (b.adopt_queued || b.adopt_request) return false;
    b.adopt_guild = guild_id;
    b.adopt_queued = true;
    b.adopt_retry = 0;
    pump_message_history();
    return true;
}

bool application_guild_lifecycle_adopting(u64 guild_id) noexcept {
    const auto& b = g_background;
    return guild_id && b.adopt_guild == guild_id && (b.adopt_queued || b.adopt_request);
}
#endif

void application_guild_lifecycle_frame() noexcept {
    if (!g_app.account_ui) return;
    if (background_scope()) {
        auto& b = g_background;
        if (b.join_pending && !g_app.text_form && !application_channel_overview_active()) {
            b.join_pending = false;
            application_guild_invite_open({b.join_code, b.join_code_bytes});
        }
    }
    if (owner && owner->created_guild_id) {
        const u64 id = owner->created_guild_id;
        if (chat_state_store_find_guild(state(), id)) {
            owner->created_guild_id = 0;
            application_guild_lifecycle_close();
            select_content_guild(id);
        } else if (clock_monotonic_milliseconds() - owner->created_at > 15'000) {
            // The server exists; GUILD_CREATE is late. Close and let it appear.
            owner->created_guild_id = 0;
            application_guild_lifecycle_close();
        }
    }
}

bool application_guild_lifecycle_active() noexcept { return owner && owner->scene.active; }

void application_guild_lifecycle_close(bool restore_focus) noexcept {
    if (!owner || !owner->scene.active) return;
    settings_modal_suspend(*owner);
    if (owner->picker.runtime) {
        native_file_picker_cancel(&owner->picker);
        native_file_picker_release(&owner->picker, 0);
    }
    // A queued request is dropped; one in flight finishes and is discarded.
    owner->queued = false;
    owner->menu = Menu::none;
    settings_modal_close(*owner, restore_focus && application_account_available());
}

void application_guild_lifecycle_release() noexcept {
    application_guild_lifecycle_close(false);
    auto& b = g_background;
    application_cancel_request(account_module_guild_admin, b.leave_request);
    application_cancel_request(account_module_guild_admin, b.reorder_request);
#if defined(MAICORD_TOUCH_SHELL)
    application_cancel_request(account_module_guild_admin, b.adopt_request);
#endif
    reset_background();
    if (!owner) return;
    if (owner->op == Op::create) application_cancel_request(account_module_guild_assets, owner->request_id);
    else application_cancel_request(account_module_guild_admin, owner->request_id);
    if (owner->picker.runtime) {
        native_file_picker_cancel(&owner->picker);
        native_file_picker_release(&owner->picker, 5'000);
    }
    release_icon();
    message_composer_release(&owner->model);
#if defined(MAICORD_TOUCH_SHELL)
    if (g_people) owner_release(g_people);
#endif
    settings_modal_free(owner);
}

bool application_guild_lifecycle_synchronize() noexcept {
    if (!owner || !owner->scene.active) return true;
    auto& p = *owner;
    if (!scope_current()) {
        application_guild_lifecycle_close(false);
        return true;
    }
    bool changed = false;
    if (p.picker.runtime) {
        poll_picker();
        changed = !p.picker.runtime;
    }
    if (p.copied_until && clock_monotonic_milliseconds() >= p.copied_until) {
        p.copied_until = 0;
        changed = true;
    }
    if (settings_layer_choice_lapsed(p.layer)) {
        p.menu = Menu::none;
        changed = true;
    }
    // Privacy follows the synced settings: optimistic edits, PATCH results
    // and USER_SETTINGS_PROTO_UPDATE from other sessions.
    if (p.mode == Mode::privacy && p.settings_revision != application_user_settings_revision())
        changed = true;
#if defined(MAICORD_TOUCH_SHELL)
    if (p.mode == Mode::invite && (follow_sends() || (!p.link_page && match_people()))) changed = true;
#endif
    if (changed) return repaint();
    return settings_modal_refresh(p);
}

u64 application_guild_lifecycle_next_wake() noexcept {
    u64 wake = 0;
    const auto earliest = [&](u64 at) noexcept {
        const u64 due = at ? at : 1;
        wake = wake ? minimum(wake, due) : due;
    };
    if (owner && owner->queued && !owner->request_id) earliest(owner->retry_at);
    if (g_background.leave_queued && !g_background.leave_request) earliest(g_background.leave_retry);
    if (g_background.reorder_queued && !g_background.reorder_request) earliest(g_background.reorder_retry);
#if defined(MAICORD_TOUCH_SHELL)
    if (g_background.adopt_queued && !g_background.adopt_request) earliest(g_background.adopt_retry);
#endif
    return wake;
}

// Sends a background admin request. A busy submit leaves it queued to retry shortly; any other
// outcome dequeues it, and a sent one takes the details lane.
static RestClientSubmitResult send_background(const GuildAdminRequest& request, u64 now, bool& queued, u64& retry,
                                              u64& request_id) noexcept {
    const u64 id = application_next_request_id();
    const auto submitted = account_module_guild_admin(g_app.account.instance, &request, id);
    if (submit_busy(submitted, retry, now, 50)) return submitted;
    queued = false;
    if (submitted.ok()) {
        request_id = id;
        claim_lane(id);
    }
    return submitted;
}

bool application_guild_lifecycle_submit(u64 now) noexcept {
    if (!g_app.account_ui || !lane_free() || !g_app.account.instance) return false;
    auto& b = g_background;
    if (b.leave_queued && !b.leave_request && (!b.leave_retry || b.leave_retry <= now) && background_scope()) {
        GuildAdminRequest request{};
        request.operation = GuildAdminOperation::guild_leave;
        request.guild_id = b.leave_guild;
        const auto sent = send_background(request, now, b.leave_queued, b.leave_retry, b.leave_request);
        if (!sent.ok() && sent.error != RestClientSubmitError::busy) {
            b.leave_status = utf8_literal("Couldn't leave this server. Try again.");
            ++b.leave_revision;
        }
        if (sent.ok()) application_plugins_own_removal(PluginOwnRemoval::guild, b.leave_guild);
        return sent.ok();
    }
    if (b.reorder_queued && !b.reorder_request && (!b.reorder_retry || b.reorder_retry <= now)) {
        GuildAdminRequest request{};
        request.operation = GuildAdminOperation::channel_reorder;
        request.guild_id = b.reorder_guild;
        request.positions = {b.positions, b.position_count};
        const auto sent = send_background(request, now, b.reorder_queued, b.reorder_retry, b.reorder_request);
        if (!sent.ok() && sent.error != RestClientSubmitError::busy)
            log_u64(LogLevel::warning, "guild_lifecycle", "reorder_submit_error", static_cast<u64>(sent.error));
        return sent.ok();
    }
#if defined(MAICORD_TOUCH_SHELL)
    if (b.adopt_queued && !b.adopt_request && (!b.adopt_retry || b.adopt_retry <= now) && background_scope()) {
        GuildAdminRequest request{};
        request.operation = GuildAdminOperation::identity_adopt;
        request.guild_id = b.adopt_guild;
        const auto sent = send_background(request, now, b.adopt_queued, b.adopt_retry, b.adopt_request);
        if (!sent.ok() && sent.error != RestClientSubmitError::busy)
            log_u64(LogLevel::warning, "guild_lifecycle", "adopt_submit_error", static_cast<u64>(sent.error));
        return sent.ok();
    }
#endif
    if (!owner || !owner->queued || owner->request_id || (owner->retry_at && owner->retry_at > now))
        return false;
    auto& p = *owner;
    if (!scope_current() || !application_account_connected()) {
        p.queued = false;
        p.failed = true;
        p.status = utf8_literal("Couldn't reach Discord. Try again.");
        repaint();
        return false;
    }
    const u64 id = application_next_request_id();
    RestClientSubmitResult submitted{RestClientSubmitError::invalid_input};
    if (p.op == Op::invite) {
        InviteCreate options{kGuildInviteExpirySeconds[p.expiry], kGuildInviteUses[p.uses], p.temporary, false};
        GuildAdminRequest request{};
        request.operation = GuildAdminOperation::invite_create;
        request.channel_id = p.channel_id;
        request.invite = &options;
        submitted = account_module_guild_admin(g_app.account.instance, &request, id);
    } else if (p.op == Op::create) {
        GuildAssetRequest request{};
        request.operation = GuildAssetOperation::guild_create;
        request.name = editor_text();
        request.image = {p.icon.data, p.icon.bytes};
        submitted = account_module_guild_assets(g_app.account.instance, &request, id);
    }
    if (submit_busy(submitted, p.retry_at, now, 50)) return true;
    p.queued = false;
    if (!submitted.ok()) {
        p.failed = true;
        p.status = p.op == Op::create ? utf8_literal("Your server couldn't be created.")
                                      : utf8_literal("An invite link couldn't be created.");
        repaint();
        return false;
    }
    p.request_id = id;
    claim_lane(id);
    repaint();
    return true;
}

bool application_guild_lifecycle_owns_response(u64 request_id) noexcept {
    return request_id && ((owner && owner->request_id == request_id) || g_background.leave_request == request_id ||
                          g_background.reorder_request == request_id
#if defined(MAICORD_TOUCH_SHELL)
                          || g_background.adopt_request == request_id
#endif
                          );
}

bool application_guild_lifecycle_response(const RestClientResponse& response, Utf8View body) noexcept {
    if (!application_guild_lifecycle_owns_response(response.request_id)) return false;
    const bool ok = response.succeeded();
    auto& b = g_background;
    if (response.request_id == b.leave_request) {
        b.leave_request = 0;
        if (ok) {
            // GUILD_DELETE removes the server; the dialog closes on success.
            b.leave_done = true;
            reset_value(&b.leave_status);
        } else {
            const auto text = failure(response);
            b.leave_status = text.bytes ? text : utf8_literal("Couldn't leave this server. Try again.");
        }
        ++b.leave_revision;
        application_request_frame();
        return true;
    }
    if (response.request_id == b.reorder_request) {
        b.reorder_request = 0;
        // CHANNEL_UPDATE events move the rows; a refusal leaves them in place.
        if (!ok) log_u64(LogLevel::warning, "guild_lifecycle", "reorder_status", response.status_code);
        return true;
    }
#if defined(MAICORD_TOUCH_SHELL)
    if (response.request_id == b.adopt_request) {
        // The account's USER_UPDATE shows the tag it wears; a refusal leaves the Adopt Tag button.
        b.adopt_request = 0;
        if (!ok) log_u64(LogLevel::warning, "guild_lifecycle", "adopt_status", response.status_code);
        application_request_frame();
        return true;
    }
#endif
    auto& p = *owner;
    p.request_id = 0;
    if (!p.scene.active) return true;
    // A reply comes only from the history pump, which has an account UI. Each decode ends before this function
    // returns, so the UI thread's shared JSON scratch serves.
    const Slice<u32> scratch{g_app.account_ui->message_history_page_structurals, 8192};
    if (p.op == Op::invite) {
        // The decoder writes its output only on success.
        if (ok && guild_admin_decode_invite(body, scratch, &p.invite).ok()) {
            p.invite_valid = true;
            p.link_expiry = p.expiry;
            p.link_uses = p.uses;
            p.link_temporary = p.temporary;
            p.failed = false;
            reset_value(&p.status);
        } else {
            const auto text = failure(response);
            p.failed = true;
            p.status = text.bytes ? text : utf8_literal("An invite link couldn't be created.");
        }
        return repaint();
    }
    if (p.op == Op::create) {
        const u64 id = ok ? created_id(body, scratch) : 0;
        if (id) {
            p.created_guild_id = id;
            p.created_at = clock_monotonic_milliseconds();
            return repaint();
        }
        const auto text = failure(response);
        p.failed = true;
        p.status = text.bytes ? text
                   : response.status_code == 400
                       ? utf8_literal("Discord refused this server. You may be in too many servers.")
                       : utf8_literal("Your server couldn't be created.");
        return repaint();
    }
    return true;
}

u64 application_guild_lifecycle_caret_wake() noexcept {
    if (!application_guild_lifecycle_active()) return 0;
    u64 wake = earliest_deadline(settings_layer_next_wake(owner->layer), owner->copied_until);
    if (owner->picker.runtime) {
        const u64 poll = deadline_after(clock_monotonic_milliseconds(), 50);
        wake = wake ? minimum(wake, poll) : poll;
    }
    return wake;
}

SettingsLayer* application_guild_lifecycle_settings_layer() noexcept {
    return owner ? &owner->layer : nullptr;
}

#if defined(MAICORD_TOUCH_SHELL)
bool application_guild_lifecycle_touch_back(bool go) noexcept {
    if (!owner || !owner->scene.active || owner->mode != Mode::invite || !owner->link_page ||
        g_app.renderer.settings_scene != &owner->scene || !owner->scene.stack_width)
        return false;
    if (go) {
        owner->link_page = false;
        repaint();
    }
    return true;
}
#endif
}
