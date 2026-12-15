#include "member_moderation.hpp"
#include "../account/account_presentation.hpp"
#include "../chat/composer/composer.hpp"
#include "settings/settings.hpp"
#include "../chat/messages/interaction.hpp"
#include "../shell/state.hpp"
#include "../account/account_access.hpp"
#include "../chat/composer/text_form.hpp"
#include "../shell/toast.hpp"
#include "maicord/core/text_bank.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/name_list.hpp"
#include "maicord/model/guild/settings_model.hpp"
#include "maicord/protocol/guild/admin.hpp"
#include "maicord/protocol/guild/moderation.hpp"
#include "maicord/ui/account/user_context_menu.hpp"
#include "maicord/ui/guild/member_context_policy.hpp"
#include "../account/account_ui_runtime.hpp"

namespace maicord::app_detail {
namespace {

enum class Kind : u8 { none, nickname, timeout, end_timeout, kick, ban, bulk_ban, disconnect, move };
enum class Step : u8 { idle, choosing, editing, queued, sending, failed, done };

constexpr MemberModerationMenuActions kActions{
    kMemberModerationActionBase + 1, kMemberModerationActionBase + 2, kMemberModerationActionBase + 3,
    kMemberModerationActionBase + 4, kMemberModerationActionBase + 5, kMemberModerationActionBase + 6,
    kMemberModerationActionBase + 7, kMemberModerationActionBase + 0x100};
constexpr u32 kChoiceCount = sizeof(kModerationBanDeleteChoices) / sizeof(u32);
// Move to lists at most as many channels as the user menu's other lists (servers, roles) hold.
constexpr u32 kMoveFirst = kMemberModerationActionBase + 0x200, kMoveCount = kUserContextGuildItems;
constexpr u32 kNicknameCodepoints = kGuildAdminNicknameCodepoints;

struct Actor {
    u64 scope, profile, self;
    const void* instance;
};

struct Moderation {
    Actor actor;
    u64 guild_id, user_id, serial, request_id, retry_at;
    // Disconnect and Move to: the voice channel the member was in.
    u64 channel_id;
    // Move to: the channels offered, and the one chosen.
    u64 move_channels[kMoveCount];
    u64 move_to;
    u32 move_count;
    // Menu target captured when the member context menu was built (the channel for a voice row).
    u64 menu_guild_id, menu_user_id, menu_channel_id;
    u32 choice, revision, text_bytes;
    u16 http_status;
    Kind kind;
    Step step;
    bool self_nickname;
    Utf8View status;
    char text[kRestAuditReasonMaximumBytes];
    u64 users[kGuildBulkBanMaximumUsers];
    u32 user_count;
};

Moderation moderation{};
u64 moderation_serial{};

Actor current_actor() noexcept {
    return {g_app.plugin_account_scope_serial, g_app.account.status.profile_id,
            g_app.account_ui ? g_app.account_ui->chat_state.self_user_id : 0, g_app.account.instance};
}

bool actor_current(const Actor& actor) noexcept {
    const Actor now = current_actor();
    return g_app.account_ui && !g_app.login.visible && actor.self && actor.scope == now.scope &&
           actor.profile == now.profile && actor.self == now.self && actor.instance == now.instance;
}

bool connected() noexcept {
    return application_account_connected() && !g_app.account.stop_failed &&
           g_app.account.status.required_action == AccountRequirement::none;
}

u64 now_seconds() noexcept { return clock_unix_milliseconds() / 1000; }

ModerationCapabilities capabilities(u64 guild_id, u64 user_id) noexcept {
    if (!g_app.account_ui) return {};
    return moderation_capabilities(g_app.account_ui->chat_state, g_app.account_ui->guild_member_store, guild_id,
                                   user_id, now_seconds());
}

u8 kind_bit(Kind kind) noexcept {
    switch (kind) {
    case Kind::nickname: return moderation_action_nickname;
    case Kind::timeout: return moderation_action_timeout;
    case Kind::end_timeout: return moderation_action_end_timeout;
    case Kind::kick: return moderation_action_kick;
    case Kind::ban: return moderation_action_ban;
    default: return 0;
    }
}

// Bulk bans need Manage Server and Ban Members in the guild.
bool bulk_allowed(u64 guild_id) noexcept {
    if (!g_app.account_ui) return false;
    const auto access = guild_settings_access(g_app.account_ui->chat_state, guild_id);
    return guild_settings_can_manage_guild(access) && permission_has(access.permissions, kPermissionBanMembers);
}

bool in_voice(u64 guild_id, u64 channel_id, u64 user_id) noexcept {
    const auto* state = g_app.account_ui && channel_id
                            ? voice_state_store_find(g_app.account_ui->voice_states, guild_id, user_id)
                            : nullptr;
    return state && state->channel_id == channel_id;
}

// Disconnect and Move to act on the voice session: they send at once, and a toast shows a failure.
bool voice_kind(Kind kind) noexcept { return kind == Kind::disconnect || kind == Kind::move; }

bool permitted(Kind kind, u64 guild_id, u64 user_id, u64 channel_id) noexcept {
    if (!voice_kind(kind)) return (capabilities(guild_id, user_id).allowed & kind_bit(kind)) != 0;
    if (!in_voice(guild_id, channel_id, user_id)) return false;
    const auto& state = g_app.account_ui->chat_state;
    u64 first = 0;
    return kind == Kind::disconnect ? moderation_can_disconnect(state, guild_id, channel_id, user_id)
                                    : moderation_move_targets(state, guild_id, channel_id, user_id, {&first, 1}) != 0;
}

bool still_allowed() noexcept {
    if (!actor_current(moderation.actor)) return false;
    if (moderation.kind == Kind::bulk_ban) return bulk_allowed(moderation.guild_id);
    if (moderation.kind == Kind::move)
        return in_voice(moderation.guild_id, moderation.channel_id, moderation.user_id) &&
               moderation_can_move(g_app.account_ui->chat_state, moderation.guild_id, moderation.channel_id,
                                   moderation.move_to, moderation.user_id);
    return permitted(moderation.kind, moderation.guild_id, moderation.user_id, moderation.channel_id);
}

void reset() noexcept {
    const u64 menu_guild = moderation.menu_guild_id, menu_user = moderation.menu_user_id,
              menu_channel = moderation.menu_channel_id;
    reset_value(&moderation);
    moderation.menu_guild_id = menu_guild;
    moderation.menu_user_id = menu_user;
    moderation.menu_channel_id = menu_channel;
}

void changed() noexcept {
    ++moderation.revision;
    application_request_frame();
}

bool reject(Utf8View status) noexcept {
    moderation.status = status;
    moderation.step = Step::failed;
    changed();
    return false;
}

// Disconnect and Move to have no dialog: a toast shows their failure, and the flow ends. The other kinds show it in
// the dialog.
bool fail(Utf8View status) noexcept {
    if (!voice_kind(moderation.kind)) return reject(status);
    application_toast_show(UiToastKind::failure, status);
    reset();
    changed();
    return false;
}

void queue_request() noexcept {
    moderation.step = Step::queued;
    moderation.retry_at = 0;
    reset_value(&moderation.status);
    changed();
}

Utf8View target_name(u64 guild_id, u64 user_id) noexcept {
    const auto& ui = *g_app.account_ui;
    if (const auto* member = guild_member_store_find(ui.guild_member_store, guild_id, user_id)) {
        const auto nickname = guild_member_store_nickname(*member);
        if (nickname.bytes) return nickname;
    }
    if (const auto* user = user_store_find(ui.user_store, user_id)) {
        const auto name = user_store_name(ui.user_store, *user);
        if (name.bytes) return name;
    }
    return utf8_literal("this member");
}

// Short form text built in place; appends truncate at capacity.
struct Text : TextBank {
    char storage[512];
    Text() noexcept : TextBank{storage, sizeof(storage), 0} {}
};

inline Utf8View duration_text(u32 seconds) noexcept {
    switch (seconds) {
    case 60: return utf8_literal("60 seconds");
    case 300: return utf8_literal("5 minutes");
    case 600: return utf8_literal("10 minutes");
    case 3'600: return utf8_literal("1 hour");
    case 86'400: return utf8_literal("1 day");
    default: return utf8_literal("1 week");
    }
}

inline Utf8View failure_text(const RestClientResponse& response) noexcept {
    if (response.error != RestClientError::none)
        return utf8_literal("Couldn't reach the server. Try again.");
    switch (response.status_code) {
    case 403: return utf8_literal("You no longer have permission to do this.");
    case 404: return utf8_literal("This member isn't in the server anymore.");
    case 429: return utf8_literal("Too many requests. Wait a moment and try again.");
    case 400: return utf8_literal("The server rejected this change.");
    default: return utf8_literal("That did not work. Try again.");
    }
}

TextFormOwnerKey form_owner() noexcept {
    return {moderation.serial, moderation.guild_id, moderation.user_id};
}

// The ban dialog's Ban: reason is the typed text when "Other" was typed in,
// else the chosen option's ("other" for Other, "" for none). Single bans
// send whatever was chosen; bulk bans need an option.
bool ban_save(TextFormOwnerKey key, Utf8View text, bool typed, u32 choice, u32 select) noexcept;

bool owner_current(TextFormOwnerKey key) noexcept {
    return moderation.serial && key.scope == moderation.serial && key.collection == moderation.guild_id &&
           key.item == moderation.user_id && moderation.step != Step::idle && actor_current(moderation.actor) &&
           chat_state_store_find_guild(g_app.account_ui->chat_state, moderation.guild_id);
}

bool form_save(TextFormOwnerKey key, Utf8View text) noexcept {
    if (!owner_current(key) || (moderation.step != Step::editing && moderation.step != Step::failed))
        return false;
    const auto validation = utf8_validate(text);
    const bool nickname = moderation.kind == Kind::nickname;
    if (!validation.valid ||
        text.bytes > (nickname ? kNicknameCodepoints * 4 : kRestAuditReasonMaximumBytes) ||
        validation.codepoints > (nickname ? kNicknameCodepoints : kRestAuditReasonMaximumCodepoints))
        return reject(utf8_literal("This text is too long."));
    for (u32 i = 0; i < text.bytes; ++i)
        if (static_cast<u8>(text.data[i]) < 0x20)
            return reject(utf8_literal("Use a single line without control characters."));
    if (!still_allowed()) return reject(utf8_literal("You can't do this to this member anymore."));
    copy_bytes(moderation.text, text.data, text.bytes);
    moderation.text_bytes = text.bytes;
    queue_request();
    return false;
}

ApplicationTextFormProgress form_progress(TextFormOwnerKey key) noexcept {
    ApplicationTextFormProgress view{};
    view.revision = moderation.revision;
    if (!owner_current(key) || moderation.step == Step::done) {
        view.complete = true;
        return view;
    }
    if (moderation.step == Step::queued || moderation.step == Step::sending) {
        view.status = utf8_literal("Sending...");
        view.editable = view.can_accept = view.can_cancel = view.dismissible = false;
        return view;
    }
    view.status = moderation.status;
    if (moderation.step == Step::failed && moderation.http_status) view.accept = utf8_literal("Try again");
    return view;
}

void form_closed(TextFormOwnerKey key) noexcept {
    // The ban dialog closes as it sends, like the official one.
    if (key.scope == moderation.serial && moderation.step != Step::sending && moderation.step != Step::queued)
        reset();
}

bool ban_save(TextFormOwnerKey key, Utf8View text, bool typed, u32 choice, u32 select) noexcept {
    const bool bulk = moderation.kind == Kind::bulk_ban;
    if (!owner_current(key) || (moderation.kind != Kind::ban && !bulk) ||
        (moderation.step != Step::editing && moderation.step != Step::failed) || select >= kChoiceCount)
        return false;
    if (bulk && choice >= kModerationBanReasonCount)
        return reject(utf8_literal("Ban reason must be provided"));
    const Utf8View reason = moderation_ban_reason(choice, typed, text);
    const auto checked = utf8_validate(reason);
    if (!checked.valid || reason.bytes > kRestAuditReasonMaximumBytes ||
        checked.codepoints > kRestAuditReasonMaximumCodepoints)
        return reject(utf8_literal("This text is too long."));
    if (!still_allowed())
        return reject(bulk ? utf8_literal("You can't ban these members anymore.")
                           : utf8_literal("You can't do this to this member anymore."));
    copy_bytes(moderation.text, reason.data, reason.bytes);
    moderation.text_bytes = reason.bytes;
    moderation.choice = kModerationBanDeleteChoices[select];
    queue_request();
    return true;
}

inline bool open_ban_form() noexcept {
    Text title{};
    if (moderation.kind == Kind::bulk_ban) {
        title.add("Ban ");
        title.number(moderation.user_count);
        title.add(moderation.user_count == 1 ? utf8_literal(" member?") : utf8_literal(" members?"));
    } else {
        title.add("Ban @");
        title.add(target_name(moderation.guild_id, moderation.user_id));
        title.add("?");
    }
    moderation.step = Step::editing;
    ApplicationTextFormRequest request{};
    request.title = title.view();
    request.accept = utf8_literal("Ban");
    request.owner = form_owner();
    request.valid = owner_current;
    request.maximum_codepoints = kRestAuditReasonMaximumCodepoints;
    request.maximum_bytes = kRestAuditReasonMaximumBytes;
    request.progress = form_progress;
    request.closed = form_closed;
    request.danger = true;
    // The form copies the labels in application_text_form_open.
    Utf8View reasons[kModerationBanReasonCount], deletes[kChoiceCount];
    name_list_views(reasons, kModerationBanReasons, kModerationBanReasonCount);
    name_list_views(deletes, kModerationBanDeleteLabels, kChoiceCount);
    request.choices_label = utf8_literal("Reason for Ban");
    request.choices = {reasons, kModerationBanReasonCount};
    request.choice_editor = kModerationBanReasonOther + 1;
    request.select_label = utf8_literal("Delete Message History");
    request.select_options = {deletes, kChoiceCount};
    request.select_selected = kModerationBanDeleteDefault;
    request.save_choices = ban_save;
    if (application_text_form_open(request)) return true;
    reset();
    return false;
}

bool open_form() noexcept {
    const auto name = target_name(moderation.guild_id, moderation.user_id);
    Text title{}, context{};
    Utf8View label = utf8_literal("Reason (optional)");
    Utf8View accept{};
    Utf8View initial{};
    u32 maximum = kRestAuditReasonMaximumCodepoints;
    switch (moderation.kind) {
    case Kind::nickname: {
        title.add("Edit nickname");
        context.add(moderation.self_nickname ? utf8_literal("Shown for you in this server.")
                                             : utf8_literal("Shown for "));
        if (!moderation.self_nickname) {
            context.add(name);
            context.add(" in this server.");
        }
        context.add(" Leave it empty to reset.");
        label = utf8_literal("Nickname");
        accept = utf8_literal("Save");
        maximum = kNicknameCodepoints;
        if (const auto* member =
                guild_member_store_find(g_app.account_ui->guild_member_store, moderation.guild_id, moderation.user_id))
            initial = guild_member_store_nickname(*member);
        break;
    }
    case Kind::timeout:
        title.add("Time out ");
        title.add(name);
        context.add("For ");
        context.add(duration_text(moderation.choice));
        context.add(". They can read but can't send messages, react or join voice.");
        accept = utf8_literal("Time out");
        break;
    case Kind::end_timeout:
        title.add("End timeout for ");
        title.add(name);
        context.add("They can take part again right away.");
        accept = utf8_literal("End timeout");
        break;
    case Kind::kick:
        title.add("Remove ");
        title.add(name);
        context.add("They can rejoin with a new invite.");
        accept = utf8_literal("Remove");
        break;
    case Kind::ban:
    case Kind::bulk_ban: return open_ban_form();
    default: return false;
    }
    moderation.step = Step::editing;
    ApplicationTextFormRequest request{};
    request.title = title.view();
    request.context = context.view();
    request.label = label;
    request.accept = accept;
    request.initial = initial;
    request.owner = form_owner();
    request.valid = owner_current;
    request.save = form_save;
    request.maximum_codepoints = maximum;
    request.maximum_bytes = moderation.kind == Kind::nickname ? kNicknameCodepoints * 4 : kRestAuditReasonMaximumBytes;
    request.single_line = true;
    request.progress = form_progress;
    request.closed = form_closed;
    request.danger = moderation.kind == Kind::timeout || moderation.kind == Kind::kick || moderation.kind == Kind::ban;
    // Removing a timeout records no reason, so it asks for none.
    request.confirmation_only = moderation.kind == Kind::end_timeout;
    if (application_text_form_open(request)) return true;
    reset();
    return false;
}

// channel_id is the member's voice channel for a disconnect or a move, else zero.
bool begin(Kind kind, u64 guild_id, u64 user_id, u64 channel_id = 0) noexcept {
    if (moderation.step == Step::queued || moderation.step == Step::sending || g_app.text_form ||
        !permitted(kind, guild_id, user_id, channel_id))
        return false;
    reset();
    moderation.actor = current_actor();
    moderation.guild_id = guild_id;
    moderation.user_id = user_id;
    moderation.channel_id = channel_id;
    moderation.kind = kind;
    moderation.self_nickname = kind == Kind::nickname && capabilities(guild_id, user_id).nickname_self;
    moderation.serial = ++moderation_serial;
    return true;
}

// Replaces the member menu with a list of choices at its place.
bool open_choices(ConstSlice<PopupItem> items) noexcept {
    const UiRect anchor = g_app.popup_scene.anchor;
    if (!items.count || !dismiss_popup()) return false;
    if (!popup_scene_open(&g_app.popup_scene, PopupKind::context_menu, moderation.user_id, items, anchor,
                          application_viewport_dips(), 220.0f)
             .ok()) {
        reset();
        return false;
    }
    moderation.step = Step::choosing;
    set_popup_owner(PopupOwnerKind::member);
    return refresh_popup_text();
}

bool open_timeout_choices() noexcept {
    PopupItem items[kChoiceCount];
    return open_choices({items, member_context_timeout_choices(kActions, {items, kChoiceCount})});
}

// The channels in channel list order, each with its type's icon.
bool open_move_choices() noexcept {
    const auto& state = g_app.account_ui->chat_state;
    moderation.move_count = moderation_move_targets(state, moderation.guild_id, moderation.channel_id,
                                                    moderation.user_id, {moderation.move_channels, kMoveCount});
    PopupItem items[kMoveCount]{};
    for (u32 i = 0; i < moderation.move_count; ++i) {
        const auto* channel = chat_state_store_find_channel(state, moderation.move_channels[i]);
        popup_item_set(&items[i], chat_state_store_channel_name(state, *channel), kMoveFirst + i, popup_item_enabled);
        items[i].presentation = ui_menu_row_presentation(ui_channel_icon(channel->type));
    }
    return open_choices({items, moderation.move_count});
}

GuildAdminRequest build_request(MemberPatch* patch, u64 now_ms) noexcept {
    GuildAdminRequest request{};
    request.guild_id = moderation.guild_id;
    request.target_id = moderation.user_id;
    // As the official dialogs send it: kick, ban and timeout always carry the
    // reason box, empty when untouched ("" sends an empty header or
    // "?reason="); nicknames, ending a timeout, a disconnect and a move send none (null).
    request.reason = moderation.kind == Kind::nickname || moderation.kind == Kind::end_timeout ||
                             voice_kind(moderation.kind)
                         ? Utf8View{}
                         : Utf8View{moderation.text, moderation.text_bytes};
    switch (moderation.kind) {
    case Kind::nickname:
        request.operation = moderation.self_nickname ? GuildAdminOperation::member_update_self
                                                     : GuildAdminOperation::member_update;
        if (moderation.self_nickname) request.target_id = 0;
        patch->fields = member_patch_nickname;
        patch->nickname = {moderation.text, moderation.text_bytes};
        request.member = patch;
        break;
    case Kind::timeout:
    case Kind::end_timeout:
        request.operation = GuildAdminOperation::member_update;
        patch->fields = member_patch_timeout;
        // Wall-clock milliseconds, as the official client's toISOString() carries.
        patch->communication_disabled_until_ms =
            moderation.kind == Kind::timeout ? now_ms + u64{moderation.choice} * 1000 : 0;
        request.member = patch;
        break;
    case Kind::kick:
        request.operation = GuildAdminOperation::member_kick;
        break;
    case Kind::ban:
        request.operation = GuildAdminOperation::ban_add;
        request.delete_message_seconds = moderation.choice;
        break;
    case Kind::disconnect:
    case Kind::move:
        request.operation = GuildAdminOperation::member_update;
        patch->fields = member_patch_channel;
        patch->channel_id = moderation.kind == Kind::move ? moderation.move_to : 0;
        request.member = patch;
        break;
    default: break;
    }
    return request;
}

}

bool application_member_moderation_action(u32 action) noexcept {
    return action > kMemberModerationActionBase && action < kMoveFirst + kMoveCount;
}

// The one caller (application_user_menu_open) has an account UI, a user and a guild.
u32 application_member_moderation_menu_items(u64 guild_id, u64 user_id, u64 voice_channel_id,
                                              Slice<PopupItem> output) noexcept {
    moderation.menu_guild_id = guild_id;
    moderation.menu_user_id = user_id;
    moderation.menu_channel_id = voice_channel_id;
    auto shown = capabilities(guild_id, user_id);
    // The role order does not apply to Disconnect and Move to: they act on the voice session alone.
    const u8 voice = static_cast<u8>(
        (permitted(Kind::disconnect, guild_id, user_id, voice_channel_id) ? moderation_action_disconnect : 0) |
        (permitted(Kind::move, guild_id, user_id, voice_channel_id) ? moderation_action_move : 0));
    shown.visible |= voice;
    shown.allowed |= voice;
    return member_context_moderation_build(shown, kActions, output);
}

bool application_member_moderation_activate(u32 action) noexcept {
    if (!g_app.account_ui || !g_app.popup_scene.active || g_app.popup_owner_kind != PopupOwnerKind::member)
        return dismiss_popup();
    const u64 user = g_app.popup_scene.owner_id;
    if (action >= kMoveFirst) {
        const u32 index = action - kMoveFirst;
        // Only open_move_choices offers these, and every change of kind resets the step.
        if (moderation.step != Step::choosing || moderation.kind != Kind::move || user != moderation.user_id ||
            index >= moderation.move_count) {
            reset();
            return dismiss_popup();
        }
        moderation.move_to = moderation.move_channels[index];
        if (!dismiss_popup()) return false;
        // As Disconnect: it sends at once; the send checks the permissions again.
        queue_request();
        return true;
    }
    if (action >= kActions.choice_first) {
        const u32 index = action - kActions.choice_first;
        // Only open_timeout_choices offers these, and every change of kind resets the step.
        if (moderation.step != Step::choosing || moderation.kind != Kind::timeout || user != moderation.user_id ||
            index >= sizeof(kModerationTimeoutChoices) / sizeof(u32)) {
            reset();
            return dismiss_popup();
        }
        moderation.choice = kModerationTimeoutChoices[index];
        if (!dismiss_popup()) return false;
        if (still_allowed()) open_form();
        else reset();
        return true;
    }
    const u64 guild = moderation.menu_guild_id;
    if (user != moderation.menu_user_id || !guild) return dismiss_popup();
    const Kind kind = action == kActions.nickname      ? Kind::nickname
                      : action == kActions.timeout     ? Kind::timeout
                      : action == kActions.end_timeout ? Kind::end_timeout
                      : action == kActions.kick        ? Kind::kick
                      : action == kActions.ban         ? Kind::ban
                      : action == kActions.disconnect  ? Kind::disconnect
                      : action == kActions.move        ? Kind::move
                                                       : Kind::none;
    // Disconnect sends at once, with no dialog, as in the official client.
    if (kind == Kind::disconnect) {
        const u64 channel = moderation.menu_channel_id;
        if (!dismiss_popup()) return false;
        if (begin(kind, guild, user, channel)) queue_request();
        return true;
    }
    if (kind == Kind::none || !begin(kind, guild, user, kind == Kind::move ? moderation.menu_channel_id : 0))
        return dismiss_popup();
    if (kind == Kind::timeout) return open_timeout_choices();
    if (kind == Kind::move) return open_move_choices();
    if (!dismiss_popup()) return false;
    open_form();
    return true;
}

bool application_member_moderation_start(u64 guild_id, u64 user_id, u8 action, u32 choice) noexcept {
    const Kind kind = action == moderation_action_nickname      ? Kind::nickname
                      : action == moderation_action_timeout     ? Kind::timeout
                      : action == moderation_action_end_timeout ? Kind::end_timeout
                      : action == moderation_action_kick        ? Kind::kick
                                                                : Kind::ban;
    if (!begin(kind, guild_id, user_id)) return false;
    moderation.choice = kind == Kind::timeout ? choice : 0;
    return open_form();
}

// The one caller (the Members page) passes its guild and 1 to kGuildBulkBanMaximumUsers selected members.
bool application_member_moderation_bulk_ban(u64 guild_id, ConstSlice<u64> user_ids) noexcept {
    if (moderation.step == Step::queued || moderation.step == Step::sending || g_app.text_form ||
        !bulk_allowed(guild_id))
        return false;
    reset();
    moderation.actor = current_actor();
    moderation.guild_id = guild_id;
    moderation.kind = Kind::bulk_ban;
    copy_bytes(moderation.users, user_ids.data, user_ids.count * sizeof(u64));
    moderation.user_count = user_ids.count;
    moderation.serial = ++moderation_serial;
    return open_form();
}

bool application_member_moderation_pending(u64 now_ms) noexcept {
    return moderation.step == Step::queued && moderation.retry_at <= now_ms && connected() &&
           actor_current(moderation.actor);
}

bool application_member_moderation_submit(u64 request_id, u64 now_ms) noexcept {
    if (!application_member_moderation_pending(now_ms)) return false;
    if (!still_allowed()) return fail(utf8_literal("You can't do this to this member anymore."));
    MemberPatch patch{};
    const GuildAdminRequest request = build_request(&patch, clock_unix_milliseconds());
    GuildModerationRequest bulk{};
    bulk.operation = GuildModerationOperation::bulk_ban;
    bulk.guild_id = moderation.guild_id;
    bulk.user_ids = {moderation.users, moderation.user_count};
    bulk.delete_message_seconds = moderation.choice;
    bulk.reason = {moderation.text, moderation.text_bytes};
    const auto submitted = moderation.kind == Kind::bulk_ban
                               ? account_module_guild_moderation(g_app.account.instance, &bulk, request_id)
                               : account_module_guild_admin(g_app.account.instance, &request, request_id);
    if (submit_busy(submitted, moderation.retry_at, now_ms, 100)) return false;
    if (!submitted.ok()) {
        if (moderation.kind == Kind::bulk_ban)
            application_guild_settings_bulk_ban_failed(moderation.guild_id);
        if (moderation.kind == Kind::ban || moderation.kind == Kind::bulk_ban) {
            reset();
            return false;
        }
        return fail(utf8_literal("This change couldn't be sent."));
    }
    moderation.step = Step::sending;
    moderation.request_id = request_id;
    changed();
    return true;
}

bool application_member_moderation_response(const RestClientResponse& response, Utf8View) noexcept {
    if (moderation.step != Step::sending || response.request_id != moderation.request_id) return true;
    moderation.request_id = 0;
    moderation.http_status = response.status_code;
    const bool ok = response.succeeded();
    if (voice_kind(moderation.kind)) {
        if (ok) {
            reset();
            changed();
        } else fail(failure_text(response));
        return true;
    }
    // A ban's dialog closed as it sent; only a failed bulk ban is reported.
    if (moderation.kind == Kind::ban || moderation.kind == Kind::bulk_ban) {
        if (!ok && moderation.kind == Kind::bulk_ban)
            application_guild_settings_bulk_ban_failed(moderation.guild_id);
        reset();
        changed();
        return true;
    }
    if (ok) {
        moderation.step = Step::done;
    } else {
        moderation.step = Step::failed;
        moderation.status = failure_text(response);
        if (!moderation.http_status) moderation.http_status = 1;
    }
    changed();
    // Closes the form on success; failures stay editable with the reason.
    application_text_form_synchronize();
    return true;
}

u64 application_member_moderation_next_wake() noexcept {
    return moderation.step == Step::queued ? (moderation.retry_at ? moderation.retry_at : 1) : 0;
}

void application_member_moderation_release() noexcept {
    if (moderation.serial) application_text_form_cancel_owner(owner_current);
    reset();
    moderation.menu_guild_id = moderation.menu_user_id = moderation.menu_channel_id = 0;
}

}
