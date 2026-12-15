#include "channel_overview_internal.hpp"
#include "control_rows.hpp"
#include "../settings/settings.hpp"
#include "maicord/model/guild/permission_compute.hpp"
#include "maicord/model/guild/settings_model.hpp"
#include "maicord/core/heap_sort.hpp"
#include "maicord/core/intrinsics.hpp"
#include "../account/account_ui_runtime.hpp"
#include "../shell/state.hpp"
#include "maicord/core/deadline.hpp"
#include "maicord/core/time.hpp"
#include "maicord/model/guild/member_store.hpp"

namespace maicord::app_detail {
namespace {

static_assert(__is_trivial(ChannelSettingsDraft));

constexpr u64 kDeleteAction = 1;
constexpr u32 slowmode_values[]{0, 5, 10, 15, 30, 60, 120, 300, 600, 900, 1800, 3600, 7200, 21600};
constexpr Utf8View slowmode_views[]{
    utf8_literal("Off"),        utf8_literal("5 seconds"),  utf8_literal("10 seconds"), utf8_literal("15 seconds"),
    utf8_literal("30 seconds"), utf8_literal("1 minute"),   utf8_literal("2 minutes"),  utf8_literal("5 minutes"),
    utf8_literal("10 minutes"), utf8_literal("15 minutes"), utf8_literal("30 minutes"), utf8_literal("1 hour"),
    utf8_literal("2 hours"),    utf8_literal("6 hours"),    utf8_literal("Current custom value")};
static_assert(sizeof(slowmode_views) / sizeof(slowmode_views[0]) == 15);
constexpr Utf8View kTriState[]{utf8_literal("Deny"), utf8_literal("Neutral"), utf8_literal("Allow")};
constexpr u32 kBitrateSteps = sizeof(kChannelSettingsBitrates) / sizeof(kChannelSettingsBitrates[0]);

constexpr u32 kTargetBase = 1'000;

// Control ids beyond the text overview's 1–5.
enum Control : u64 {
    control_bitrate = 6,
    control_user_limit,
    control_notice,
    control_sync = 10,
    control_targets,
    control_add_target,
    control_grid,
#if defined(MAICORD_TOUCH_SHELL)
    // The touch shell's Channel Settings page (project_touch_overview): its link and danger rows, its helper texts
    // and the untitled groups between its cards.
    control_touch_permissions = 20,
    control_touch_delete,
    control_touch_permissions_help,
    control_touch_age_help,
    control_touch_slowmode_help,
    control_touch_gap,
    // Discord mobile's Category row and its Change Category page (the "Move from" line and Uncategorized), Hide
    // After Inactivity's heading and radios. The gaps take control_touch_gap + 1 and + 2.
    control_touch_category = 30,
    control_touch_move,
    control_touch_uncategorized,
    control_touch_archive_heading,
    control_touch_archive,
#endif
    control_group = 100,
    control_permission = 200,
};

}
namespace channel_overview_detail {

Overview* owner;
u64 lifetime;

const ChatStateStore& state() noexcept { return g_app.account_ui->chat_state; }
ChannelOverviewScope scope(u64 id) noexcept {
    if (!g_app.account_ui) return {};
    const auto* channel = chat_state_store_find_channel(state(), id);
    return channel ? ChannelOverviewScope{g_app.plugin_account_scope_serial,
                                          g_app.account.status.profile_id,
                                          state().self_user_id,
                                          channel->guild_id,
                                          channel->id,
                                          channel->generation}
                   : ChannelOverviewScope{};
}

}
namespace {

// Channel-level permissions of the current account.
PermissionSet self_permissions(u64 channel_id) noexcept {
    const auto* channel = chat_state_store_find_channel(state(), channel_id);
    if (!channel || !channel->guild_id) return 0;
    u64 roles[kGuildRoleMaximum];
    const u32 count = chat_state_store_self_role_ids(state(), channel->guild_id, {roles, kGuildRoleMaximum});
    return chat_state_store_member_permissions(state(), channel->guild_id, channel_id,
                                                  {state().self_user_id, {roles, count}, 0},
                                                  {0, state().self_mfa == SelfMfaState::disabled});
}
inline bool supported_type(u8 type) noexcept {
    return type == 0 || type == 5 || type == 15 || channel_settings_supported(type);
}
inline bool channel_usable(u64 id) noexcept {
    if (!g_app.account_ui) return false;
    const auto* c = chat_state_store_find_channel(state(), id);
    return c && c->occupied && !(c->flags & kChannelObfuscatedFlag) && c->guild_id && supported_type(c->type) &&
           c->permissions_resolved && (c->effective_permissions & kPermissionViewChannel);
}

}
namespace channel_overview_detail {

bool manage(u64 id) noexcept {
    if (!g_app.account_ui) return false;
    const auto* c = chat_state_store_find_channel(state(), id);
    constexpr u64 required = kPermissionViewChannel | kPermissionManageChannels;
    constexpr u32 actions = channel_action_view | channel_action_manage_channel;
    return c && c->occupied && !(c->flags & kChannelObfuscatedFlag) && c->guild_id && c->type == 0 &&
           c->permissions_resolved && (c->effective_permissions & required) == required &&
           (c->actions & actions) == actions;
}
ChannelRights channel_rights(u64 id) noexcept {
    if (!channel_usable(id)) return {};
    const PermissionSet mine = self_permissions(id);
    return {permission_has(mine, kPermissionManageChannels), permission_has(mine, kPermissionManageRoles)};
}
bool available() noexcept {
    return g_app.account_ui && !g_app.login.visible && g_app.account.status.running;
}

}
namespace {

bool busy() noexcept { return owner->queued || owner->request_id; }
bool selected_permissions() noexcept {
    const auto* page = ui_page_registry_selected(owner->registry);
    return page && ui_page_key_equal(page->key, permissions_key);
}
#if defined(MAICORD_TOUCH_SHELL)
bool selected_category() noexcept {
    const auto* page = ui_page_registry_selected(owner->registry);
    return page && ui_page_key_equal(page->key, category_key);
}
#endif

}
namespace channel_overview_detail {

bool editable() noexcept {
    if (!owner || !owner->scene.active || owner->layer.choice || g_app.text_form || busy()) return false;
    if (owner->text && !selected_permissions())
        return owner->controller.active && owner->controller.available && owner->controller.can_manage &&
               owner->controller.authoritative && !owner->controller.request_id && !owner->controller.queued;
    return (channel_settings_supported(owner->type) || selected_permissions()) &&
           scope(owner->identity.channel_id).channel_id != 0;
}

}
namespace {

bool overview_dirty() noexcept {
    if (owner->text) return owner->controller.dirty_fields != 0;
    return owner->loaded && !channel_settings_equal(owner->base, owner->draft);
}
bool overwrites_dirty() noexcept {
    return !permission_overwrite_draft_equal(owner->overwrite_draft,
                                             {owner->overwrite_base.entries, owner->overwrite_base.count});
}
bool page_dirty() noexcept { return selected_permissions() ? overwrites_dirty() : overview_dirty(); }
bool binding_ready(void* model, u64 identity) noexcept {
    return Editors::ready(model, identity) &&
           channel_overview_scope_equal(scope(owner->identity.channel_id), owner->identity);
}

}
namespace channel_overview_detail {

bool import_models() noexcept {
    application_composer_text_input_suspend();
    if (!owner->text) {
        return message_composer_refresh_borrowed(&owner->models[0], owner->draft.name_bytes) &&
               bounded_edit_bind(&owner->bindings[0], &owner->models[0], kGuildAdminNameCodepoints, false,
                                 owner->lifetime, binding_ready, &owner->models[0]);
    }
    const u32 lengths[]{owner->controller.draft.name_bytes, owner->controller.draft.topic_bytes};
    for (u32 i = 0; i < 2; ++i) {
        if (!message_composer_refresh_borrowed(&owner->models[i], lengths[i]) ||
            !bounded_edit_bind(&owner->bindings[i], &owner->models[i], i ? 1024 : 100, i != 0, owner->lifetime,
                               binding_ready, &owner->models[i]))
            return false;
    }
    return true;
}
Utf8View status() noexcept {
    const auto& c = owner->controller;
    if (owner->failed && owner->status.bytes) return owner->status;
    if (selected_permissions() || !owner->text) {
        if (owner->request_id && owner->op != Op::fetch) return utf8_literal("Saving changes…");
        return utf8_literal("You have changes that are not saved.");
    }
    if (c.phase == ChannelOverviewPhase::permission_lost)
        return utf8_literal("You no longer have permission to edit this channel.");
    if (!c.available) return utf8_literal("Reconnect to edit this channel. Your changes are kept.");
    if (c.phase == ChannelOverviewPhase::loading || c.phase == ChannelOverviewPhase::refetch)
        return utf8_literal("Loading…");
    if (c.phase == ChannelOverviewPhase::saving) return utf8_literal("Saving changes…");
    if (c.phase == ChannelOverviewPhase::conflict)
        return utf8_literal("Someone else changed this channel. Review your changes before saving.");
    if (c.failure == ChannelOverviewFailure::input)
        return utf8_literal("Channel name must contain 1–100 characters.");
    if (c.failure != ChannelOverviewFailure::none)
        return utf8_literal("Couldn't confirm the save. Your changes are kept.");
    return c.dirty_fields ? utf8_literal("You have changes that are not saved.") : Utf8View{};
}

}
namespace {

constexpr UiSettingsControlPresentation kCriticalRow{UiSettingsVariant::critical, 0, kUiSettingsNoDefault};
UiSettingsControl& add_control(u64 id, const Utf8View& label, const Utf8View& description, UiSettingsControlKind kind,
                               bool enabled = true, bool checked = false,
                               UiSettingsControlPresentation presentation = {}) noexcept {
    return control_row_add({owner->controls, owner->presentation, owner->avatar_media, &owner->control_count,
                            kControlCapacity},
                           id, label, description, kind, enabled, checked, presentation);
}
inline u32 slowmode_index(u32 seconds) noexcept {
    for (u32 i = 0; i < 14; ++i)
        if (slowmode_values[i] == seconds) return i;
    return 14;
}
void add_slowmode(bool edit, u32 seconds) noexcept {
    auto& slowmode = add_control(3, utf8_literal("Slowmode"),
                                 utf8_literal("Members can send one message per interval unless they can bypass slowmode."),
                                 UiSettingsControlKind::choice, edit);
    slowmode.choices = {slowmode_views, 15};
    slowmode.selected_choice = slowmode_index(seconds);
}
// A voice channel's bitrate slider (marks: the standard steps plus the stored value when higher, and choosing it keeps
// the draft's value) and, for a voice channel, its user limit.
void add_voice_controls(bool edit) noexcept {
    auto& p = *owner;
    auto& d = p.draft;
    Bank text{p.bitrate_text, sizeof(p.bitrate_text), 0};
    u32 selected = 0, marks = 0;
    for (const u32 value : kChannelSettingsBitrates) {
        if (value <= d.bitrate) selected = marks;
        p.bitrate_labels[marks++] = text.number(value / 1000);
    }
    if (d.bitrate > kChannelSettingsBitrates[kBitrateSteps - 1]) {
        selected = marks;
        p.bitrate_labels[marks++] = text.number(d.bitrate / 1000);
    }
    auto& bitrate = add_control(control_bitrate, utf8_literal("Bitrate (kbps)"),
                                utf8_literal("Higher bitrates sound better but use more bandwidth."),
                                UiSettingsControlKind::slider, edit, false,
                                {UiSettingsVariant::standard, ui_settings_presentation_marks, 5});
    bitrate.choices = {p.bitrate_labels, marks};
    bitrate.selected_choice = selected;
    if (p.type == 2) {
        auto& limit = add_control(control_user_limit, utf8_literal("User limit"),
                                  utf8_literal("How many members can join at once. Members who can move others ignore the limit."),
                                  UiSettingsControlKind::slider, edit);
        limit.choices = {p.user_limit_labels, kChannelSettingsUserLimitMaximum + 1};
        limit.selected_choice = minimum(d.user_limit, kChannelSettingsUserLimitMaximum);
    }
}
void project_text_overview() noexcept {
    auto& p = *owner;
    const bool edit = editable();
    add_control(1, utf8_literal("Channel name"), {}, UiSettingsControlKind::edit, edit).editor =
        Editors::view(0, 1, utf8_literal("Channel name"), edit);
    add_control(2, utf8_literal("Channel topic"), {}, UiSettingsControlKind::multiline, edit).editor =
        Editors::view(1, 2, utf8_literal("Tell members what this channel is for"), edit);
    add_slowmode(edit, p.controller.draft.slowmode_seconds);
    add_control(4, utf8_literal("Age-restricted channel"),
                utf8_literal("Members must confirm they meet the age requirement to view this channel."),
                UiSettingsControlKind::toggle, edit, p.controller.draft.nsfw);
    const bool conflict = p.controller.phase == ChannelOverviewPhase::conflict;
    add_control(5, conflict ? utf8_literal("Review your changes") : utf8_literal("Refresh channel settings"),
                conflict ? utf8_literal("Keep your changes on top of the latest settings.")
                         : utf8_literal("Reload the latest settings. Unsaved changes are kept."),
                UiSettingsControlKind::action,
                p.controller.available && p.controller.can_manage && !p.controller.request_id && !p.controller.queued,
                false, {conflict ? UiSettingsVariant::primary : UiSettingsVariant::standard, 0, 0})
        .action_label = conflict ? utf8_literal("Use my changes") : utf8_literal("Refresh");
}
// A generic channel's load state: the failure with its retry, Loading…, or a conflict with its reload.
void add_load_notice() noexcept {
    auto& p = *owner;
    if (p.fetch_failed)
        add_control(control_notice, utf8_literal("Couldn't load this channel"), p.status, UiSettingsControlKind::notice,
                    true, false, kCriticalRow)
            .action_label = utf8_literal("Try again");
    else if (!p.loaded)
        add_control(control_notice, {}, utf8_literal("Loading…"), UiSettingsControlKind::notice);
    else if (p.conflict)
        add_control(control_notice, utf8_literal("Changed elsewhere"),
                    utf8_literal("Someone else updated this channel. Load the latest values or keep editing."),
                    UiSettingsControlKind::notice, true, false, kCriticalRow)
            .action_label = utf8_literal("Load latest");
}
void project_generic_overview() noexcept {
    auto& p = *owner;
    const bool edit = editable() && p.loaded && p.can_overview;
    auto& d = p.draft;
    add_load_notice();
    add_control(1, p.type == 4 ? utf8_literal("Category name") : utf8_literal("Channel name"), {},
                UiSettingsControlKind::edit, edit)
        .editor =
        Editors::view(0, 1, p.type == 4 ? utf8_literal("Category name") : utf8_literal("Channel name"), edit);
    if (p.type == 4) return;
    add_voice_controls(edit);
    add_slowmode(edit, d.slowmode_seconds);
    add_control(4, utf8_literal("Age-restricted channel"),
                utf8_literal("Members must confirm they meet the age requirement to view this channel."),
                UiSettingsControlKind::toggle, edit, d.nsfw);
}
#if defined(MAICORD_TOUCH_SHELL)
constexpr UiSettingsControlPresentation kDangerRow{UiSettingsVariant::critical, 0, kUiSettingsNoDefault, 0,
                                                   static_cast<u8>(static_cast<u32>(UiIcon::trash) + 1), 0};
// The Slowmode Cooldown slider: its value reads "Off" at the start of the track.
constexpr Utf8View kTouchSlowmode[]{
    utf8_literal("Off"), utf8_literal("5 seconds"),  utf8_literal("10 seconds"), utf8_literal("15 seconds"),
    utf8_literal("30 seconds"),       utf8_literal("1 minute"),   utf8_literal("2 minutes"),  utf8_literal("5 minutes"),
    utf8_literal("10 minutes"),       utf8_literal("15 minutes"), utf8_literal("30 minutes"), utf8_literal("1 hour"),
    utf8_literal("2 hours"),          utf8_literal("6 hours"),    utf8_literal("Current custom value")};
static_assert(sizeof(kTouchSlowmode) / sizeof(kTouchSlowmode[0]) == 15);
// Hide After Inactivity's choices, kChannelOverviewArchiveMinutes' labels.
constexpr Utf8View kTouchArchive[]{utf8_literal("1 Hour"), utf8_literal("24 Hours"), utf8_literal("3 Days"),
                                   utf8_literal("1 Week")};
static_assert(sizeof(kTouchArchive) / sizeof(kTouchArchive[0]) ==
              sizeof(kChannelOverviewArchiveMinutes) / sizeof(kChannelOverviewArchiveMinutes[0]));
// Change Category's rows: the guild's categories from here, in their order.
constexpr u64 kCategoryRows = 5'000;
// The draft's category, or Uncategorized, appended to the bank (the "Move from" line builds on it).
Utf8View category_name(Bank& bank, u64 parent_id) noexcept {
    const auto* parent = parent_id ? chat_state_store_find_channel(state(), parent_id) : nullptr;
    return parent ? bank.add(chat_state_store_channel_name(state(), *parent)) : bank.add("Uncategorized");
}
// Change Category: "Move from <category> to", Uncategorized in its own card, then the guild's
// other categories in their order. A row moves the draft there and returns to Channel Settings, whose Save sends it.
void project_category(Bank& bank) noexcept {
    auto& p = *owner;
    const u64 current = p.controller.draft.parent_id;
    const u32 start = bank.used;
    bank.add("Move from ");
    category_name(bank, current);
    bank.add(" to");
    add_control(control_touch_move, bank.since(start), {}, UiSettingsControlKind::footnote);
    if (current)
        add_control(control_touch_uncategorized, utf8_literal("Uncategorized"), {}, UiSettingsControlKind::disclosure);
    add_control(control_touch_gap + 1, {}, {}, UiSettingsControlKind::category);
    p.category_count = 0;
    for (const auto* c = chat_state_store_first_guild_channel(state(), p.identity.guild_id);
         c && p.category_count < kPopupCapacity; c = chat_state_store_next_guild_channel(state(), *c)) {
        if (c->guild_id != p.identity.guild_id || c->type != 4 || c->id == current) continue;
        // Insertion by position, then id (the channel list's order).
        u32 at = p.category_count++;
        for (; at > 0; --at) {
            const auto* before = chat_state_store_find_channel(state(), p.category_ids[at - 1]);
            if (before->position < c->position || (before->position == c->position && before->id < c->id))
                break;
            p.category_ids[at] = p.category_ids[at - 1];
        }
        p.category_ids[at] = c->id;
    }
    for (u32 i = 0; i < p.category_count; ++i)
        add_control(kCategoryRows + i,
                    bank.add(chat_state_store_channel_name(state(), *chat_state_store_find_channel(state(),
                                                                                                  p.category_ids[i]))),
                    {}, UiSettingsControlKind::disclosure);
}
// The Channel Settings page on touch: the name and the topic (with its characters left) as fields
// under their titles, then cards with their helper texts under them: a text channel's category, a voice channel's
// bitrate and user limit, the permissions, the age restriction, the Slowmode Cooldown slider, a text channel's Hide
// After Inactivity; the delete card last. A conflict adds its review row. The notification settings, the pinned
// messages, the invites and the integrations are no settings of MaiCord's.
void project_touch_overview(Bank& bank) noexcept {
    auto& p = *owner;
    const bool edit = p.text ? editable() : editable() && p.loaded && p.can_overview;
    const auto helper = [](u64 id, Utf8View text) noexcept {
        add_control(id, text, {}, UiSettingsControlKind::footnote);
    };
    if (!p.text) add_load_notice();
    const Utf8View name = p.type == 4 ? utf8_literal("Category Name") : utf8_literal("Channel Name");
    add_control(1, name, {}, UiSettingsControlKind::edit, edit).editor = Editors::view(0, 1, name, edit);
    if (p.text) {
        u32 used = 0;
        const Utf8View topic = message_composer_text(p.models[1]);
        for (u32 i = 0; i < topic.bytes; ++i) used += (static_cast<u8>(topic.data[i]) & 0xc0) != 0x80;
        auto& field = add_control(2, utf8_literal("Channel Topic"), {}, UiSettingsControlKind::multiline, edit);
        field.editor = Editors::view(1, 2, utf8_literal("Tell members what this channel is for"), edit);
        field.action_label = bank.number(kChannelOverviewTopicCodepoints - minimum(used, kChannelOverviewTopicCodepoints));
        p.category_value = category_name(bank, p.controller.draft.parent_id);
        auto& category = add_control(control_touch_category, utf8_literal("Category"), {},
                                     UiSettingsControlKind::choice, edit);
        category.choices = {&p.category_value, 1};
        category.selected_choice = 0;
        add_control(control_touch_gap + 2, {}, {}, UiSettingsControlKind::category);
    } else if (p.type != 4) {
        add_voice_controls(edit);
        add_control(control_touch_gap, {}, {}, UiSettingsControlKind::category);
    }
    if (p.can_permissions) {
        add_control(control_touch_permissions, utf8_literal("Channel Permissions"), {},
                    UiSettingsControlKind::disclosure);
        helper(control_touch_permissions_help,
               utf8_literal("Who can see this channel and what members can do in it."));
    }
    if (p.type != 4) {
        add_control(4, utf8_literal("Age-Restricted Channel"), {}, UiSettingsControlKind::toggle, edit,
                    p.text ? p.controller.draft.nsfw : p.draft.nsfw);
        helper(control_touch_age_help,
               utf8_literal("Members confirm their age before they see this channel. The explicit content filter does not scan it."));
        const u32 selected =
            slowmode_index(p.text ? p.controller.draft.slowmode_seconds : p.draft.slowmode_seconds);
        auto& slowmode = add_control(3, utf8_literal("Slowmode Cooldown"), {}, UiSettingsControlKind::slider, edit);
        // The custom value is a stop of the track only while the channel holds it.
        slowmode.choices = {kTouchSlowmode, selected < 14 ? 14u : 15u};
        slowmode.selected_choice = selected;
        helper(control_touch_slowmode_help,
               utf8_literal("How often a member can send a message or start a thread here. Members with Bypass Slowmode have no limit."));
    }
    if (p.text) {
        add_control(control_touch_archive_heading, utf8_literal("Hide quiet threads after"),
                    utf8_literal("How long a quiet thread stays in the channel list."),
                    UiSettingsControlKind::category);
        u32 selected = kUiSettingsNoChoice;
        for (u32 i = 0; i < sizeof(kTouchArchive) / sizeof(kTouchArchive[0]); ++i)
            if (kChannelOverviewArchiveMinutes[i] == p.controller.draft.archive_minutes) selected = i;
        auto& archive = add_control(control_touch_archive, {}, {}, UiSettingsControlKind::radio, edit);
        archive.choices = {kTouchArchive, sizeof(kTouchArchive) / sizeof(kTouchArchive[0])};
        archive.selected_choice = selected;
    }
    if (p.text && p.controller.phase == ChannelOverviewPhase::conflict)
        add_control(5, utf8_literal("Review your changes"), utf8_literal("Keep your changes on top of the latest settings."),
                    UiSettingsControlKind::action,
                    p.controller.available && p.controller.can_manage && !p.controller.request_id &&
                        !p.controller.queued,
                    false, {UiSettingsVariant::primary, 0, 0})
            .action_label = utf8_literal("Use my changes");
    if (p.can_delete) {
        if (p.controls[p.control_count - 1].kind != UiSettingsControlKind::footnote)
            add_control(control_touch_gap + 1, {}, {}, UiSettingsControlKind::category);
        add_control(control_touch_delete, p.type == 4 ? utf8_literal("Delete Category") : utf8_literal("Delete Channel"),
                    {}, UiSettingsControlKind::action, true, false, kDangerRow);
    }
}
#endif

Utf8View target_name(Bank& bank, const PermissionOverwriteRecord& entry, u32* color, bool* member) noexcept {
    *color = 0;
    *member = entry.type == 1;
    if (entry.type == 0) {
        if (entry.id == owner->identity.guild_id) return utf8_literal("@everyone");
        const auto* r = chat_state_store_find_role(state(), owner->identity.guild_id, entry.id);
        if (!r) return utf8_literal("Deleted role");
        *color = guild_role_color_rgba(r->color);
        return bank.add(chat_state_store_role_name(state(), *r));
    }
    const auto& users = g_app.account_ui->user_store;
    if (const auto* m = guild_member_store_find(g_app.account_ui->guild_member_store, owner->identity.guild_id,
                                                        entry.id)) {
        const auto nick = guild_member_store_nickname(*m);
        if (nick.bytes) return bank.add(nick);
    }
    if (const auto* user = user_store_find(users, entry.id)) {
        const auto name = user_store_name(users, *user);
        if (name.bytes) return bank.add(name);
    }
    // Uncached members show their user ID.
    const u32 start = bank.used;
    bank.add("Member ");
    if (entry.id) bank.number(entry.id);
    return bank.since(start);
}
// Display order: @everyone, roles by hierarchy, then members.
inline u32 target_order(u32* order) noexcept {
    const auto& d = owner->overwrite_draft;
    const u64 guild = owner->identity.guild_id;
    // Each target's rank over its role's inverted position (highest first), so the sort looks up no role.
    u64 keys[kPermissionOverwriteDraftMaximum];
    for (u32 i = 0; i < d.count; ++i) {
        order[i] = i;
        const auto& entry = d.entries[i];
        const u64 rank = entry.id == guild ? 0 : entry.type == 0 ? 1 : 2;
        const auto* r = rank == 1 ? chat_state_store_find_role(state(), guild, entry.id) : nullptr;
        keys[i] = rank << 32 | ~(r ? r->position : 0u);
    }
    heap_sort_shared(order, d.count, [&](u32 a, u32 b) noexcept {
        return keys[a] != keys[b] ? keys[a] < keys[b] : d.entries[a].id < d.entries[b].id;
    });
    return d.count;
}
const ChannelRecord* parent_channel() noexcept {
    const auto* channel = chat_state_store_find_channel(state(), owner->identity.channel_id);
    return channel && channel->parent_id ? chat_state_store_find_channel(state(), channel->parent_id) : nullptr;
}
void project_permissions(Bank& bank) noexcept {
    auto& p = *owner;
    const bool edit = editable() && p.can_permissions;
    if (p.failed && p.status.bytes)
        add_control(control_notice, {}, p.status, UiSettingsControlKind::notice, true, false, kCriticalRow);
    if (p.overwrite_conflict)
        add_control(control_notice, utf8_literal("Changed elsewhere"),
                    utf8_literal("Someone else changed these permissions. Load the latest values or keep editing."),
                    UiSettingsControlKind::notice, true, false, kCriticalRow)
            .action_label = utf8_literal("Load latest");
    if (const auto* parent = parent_channel()) {
        const bool synced = permission_overwrite_draft_equal(p.overwrite_draft,
                                                             chat_state_store_channel_overwrites(state(), *parent));
        const u32 start = bank.used;
        bank.add(synced ? utf8_literal("Synced with ") : utf8_literal("Not synced with "));
        bank.add(chat_state_store_channel_name(state(), *parent));
        add_control(control_sync, Utf8View{bank.data + start, bank.used - start},
                    synced ? utf8_literal("This channel uses its category's permissions.")
                           : utf8_literal("Sync to copy the category's permissions to this channel."),
                    UiSettingsControlKind::notice, edit || synced, false,
                    {synced ? UiSettingsVariant::positive : UiSettingsVariant::standard, 0, kUiSettingsNoDefault})
            .action_label = synced ? Utf8View{} : utf8_literal("Sync now");
    }
    add_control(control_targets, utf8_literal("Roles and members"),
                utf8_literal("Overrides replace role permissions for this channel. Pick one to edit it."),
                UiSettingsControlKind::category);
    add_control(control_add_target, utf8_literal("Add a role or member"), {}, UiSettingsControlKind::action, edit)
        .action_label = utf8_literal("Add");
    // @everyone is always listed, even without an explicit override.
    if (permission_overwrite_draft_find(p.overwrite_draft, p.identity.guild_id) == ~0u) {
        add_control(kTargetBase + kPermissionOverwriteDraftMaximum, utf8_literal("@everyone"), utf8_literal("Role"),
                    UiSettingsControlKind::action, true, false,
                    {UiSettingsVariant::standard,
                     static_cast<u8>(ui_settings_presentation_compact | ui_settings_presentation_accent |
                                     (p.selected_target == p.identity.guild_id ? ui_settings_presentation_selected : 0)),
                     kUiSettingsNoDefault});
        p.row_accent[kPermissionOverwriteDraftMaximum] = guild_role_color_rgba(0);
    }
    u32 order[kPermissionOverwriteDraftMaximum];
    const u32 count = target_order(order);
    for (u32 i = 0; i < count; ++i) {
        const auto entry = p.overwrite_draft.entries[order[i]];
        u32 color = 0;
        bool member = false;
        const auto name = target_name(bank, entry, &color, &member);
        const u32 overrides = population_count(entry.allow | entry.deny);
        const u32 start = bank.used;
        bank.add(member ? utf8_literal("Member") : utf8_literal("Role"));
        if (overrides) {
            bank.add(" · ");
            bank.number(overrides);
            bank.add(overrides == 1 ? utf8_literal(" override") : utf8_literal(" overrides"));
        }
        u8 flags = ui_settings_presentation_compact;
        if (entry.id == p.selected_target) flags |= ui_settings_presentation_selected;
        if (member) flags |= ui_settings_presentation_avatar;
        const u32 target = p.control_count;
        add_control(kTargetBase + order[i], name, Utf8View{bank.data + start, bank.used - start},
                    UiSettingsControlKind::action, true, false,
                    {UiSettingsVariant::standard, static_cast<u8>(flags | ui_settings_presentation_accent),
                     kUiSettingsNoDefault})
            .action_label = entry.id == p.identity.guild_id || !edit ? Utf8View{} : utf8_literal("Remove");
        if (member && target < kControlCapacity)
            p.avatar_media[target] = application_user_avatar_media(entry.id);
        p.row_accent[order[i]] = member ? guild_person_color(entry.id) : (color ? color : guild_role_color_rgba(0));
    }
    const u32 selected = permission_overwrite_draft_find(p.overwrite_draft, p.selected_target);
    const PermissionSet allow = selected != ~0u ? p.overwrite_draft.entries[selected].allow : 0;
    const PermissionSet deny = selected != ~0u ? p.overwrite_draft.entries[selected].deny : 0;
    PermissionOverwriteRecord shown{p.selected_target, allow, deny,
                                           static_cast<u8>(selected != ~0u ? p.overwrite_draft.entries[selected].type : 0)};
    u32 color = 0;
    bool member = false;
    const auto name = target_name(bank, shown, &color, &member);
    const u32 start = bank.used;
    bank.add("Permissions for ");
    bank.add(name);
    add_control(control_grid, Utf8View{bank.data + start, bank.used - start},
                utf8_literal("Deny, keep neutral to inherit, or allow each permission."), UiSettingsControlKind::category);
    const u8 scope_bits = permission_grid_channel_scope(p.type);
    const PermissionSet mine = self_permissions(p.identity.channel_id);
    const auto* guild = chat_state_store_find_guild(state(), p.identity.guild_id);
    const PermissionSet grantable =
        (guild && guild->owner_id == state().self_user_id) || (mine & kPermissionAdministrator) ? kPermissionKnownMask
                                                                                               : mine;
    const auto entries = permission_grid_entries();
    u32 group = ~0u;
    for (u32 i = 0; i < entries.count; ++i) {
        const auto& e = entries[i];
        if (!permission_grid_applies(e, scope_bits)) continue;
        if (static_cast<u32>(e.group) != group) {
            group = static_cast<u32>(e.group);
            add_control(control_group + group, permission_group_label(e.group), {}, UiSettingsControlKind::category);
        }
        const auto value = permission_tri_get(allow, deny, e.bit);
        auto& row = add_control(control_permission + i, permission_grid_label(e, scope_bits),
                                permission_grid_description(e, scope_bits), UiSettingsControlKind::segments,
                                edit && ((grantable & e.bit) == e.bit || value != PermissionTriState::neutral), false,
                                {UiSettingsVariant::standard, ui_settings_presentation_tristate, kUiSettingsNoDefault});
        row.choices = {kTriState, 3};
        row.selected_choice = static_cast<u32>(value);
    }
}

bool footer_can_save() noexcept {
    auto& p = *owner;
    if (!editable() || busy()) return false;
    if (selected_permissions())
        return p.can_permissions && overwrites_dirty() && !p.overwrite_conflict &&
               application_account_connected();
    if (p.text)
        return p.controller.dirty_fields && p.controller.phase != ChannelOverviewPhase::conflict &&
               channel_overview_snapshot_fields_valid(p.controller.draft);
    ChannelPatch patch{};
    return p.can_overview && !p.conflict && application_account_connected() &&
           channel_settings_patch(p.base, p.draft, &patch);
}
bool resolve_color(void*, u64 id, u32 choice, BackgroundTheme* theme) noexcept {
    if (choice != kUiSettingsAccentChoice || id < kTargetBase ||
        id > kTargetBase + kPermissionOverwriteDraftMaximum)
        return false;
    const u32 rgba = owner->row_accent[id - kTargetBase];
    if (!rgba) return false;
    reset_value(theme);
    theme->colors[0] = rgba >> 8;
    theme->color_count = 1;
    return true;
}

}
namespace channel_overview_detail {

bool project() noexcept {
    if (!owner || !owner->scene.active) return true;
    auto& p = *owner;
    p.bank_index ^= 1;
    Bank bank{p.banks[p.bank_index], kBankBytes, 0};
    p.control_count = 0;
    const bool permissions = selected_permissions();
#if defined(MAICORD_TOUCH_SHELL)
    // A touch page shows Discord's Channel Settings, its footer the header's Save, muted until there is a change.
    const bool page = (kUiTouchShell || p.scene.touch) && p.scene.stack_width > 0;
    const bool category = selected_category();
#else
    constexpr bool page = false, category = false;
#endif
    if (permissions) project_permissions(bank);
#if defined(MAICORD_TOUCH_SHELL)
    else if (category) project_category(bank);
    else if (page) project_touch_overview(bank);
#endif
    else if (p.text) project_text_overview();
    else project_generic_overview();
    const bool dirty = page_dirty();
    const bool saving = permissions || !p.text ? p.request_id && p.op != Op::fetch
                                               : p.controller.phase == ChannelOverviewPhase::saving;
    const bool failed = permissions || !p.text ? p.failed : p.controller.failure != ChannelOverviewFailure::none;
    const bool conflict = !permissions && p.text && p.controller.phase == ChannelOverviewPhase::conflict;
    p.footer = {status(), page ? utf8_literal("Save") : utf8_literal("Save changes"), utf8_literal("Reset"),
                page || dirty || saving || conflict, footer_can_save(), saving, failed};
#if defined(MAICORD_TOUCH_SHELL)
    // Change Category has no Save of its own: Channel Settings' Save sends the moved draft.
    auto& active = permissions ? p.permissions_content : category ? p.category_content : p.content;
    UiSettingsPageContent* const contents[]{&p.content, &p.permissions_content, &p.category_content};
#else
    auto& active = permissions ? p.permissions_content : p.content;
    UiSettingsPageContent* const contents[]{&p.content, &p.permissions_content};
#endif
    for (auto* other : contents) {
        if (other == &active) continue;
        reset_value(&other->controls);
        other->presentation = nullptr;
        other->avatar_media = nullptr;
        other->footer = nullptr;
    }
    active.controls = {p.controls, p.control_count};
    active.presentation = p.presentation;
    active.avatar_media = p.avatar_media;
    active.footer = category ? nullptr : &p.footer;
    ++active.revision;
    p.projected_revision = p.controller.revision;
    ui_settings_scene_set_focus_visible(&p.scene, g_app.keyboard_focus_visible);
    ui_settings_scene_bind_palette(&p.scene, {owner, resolve_color, ++p.palette_revision});
    return ui_settings_scene_update(&p.scene, &p.registry, settings_modal_pages_viewport(p, false));
}
bool repaint() noexcept { return settings_modal_present(project()); }
void build_navigation() noexcept {
    auto& p = *owner;
    const auto* channel = chat_state_store_find_channel(state(), p.identity.channel_id);
    Bank header{p.header, sizeof(p.header), 0};
    if (channel) {
        if (p.type == 0 || p.type == 5 || p.type == 15) header.add("#");
        header.add(chat_state_store_channel_name(state(), *channel));
        for (u32 i = 0; i < header.used; ++i)
            if (p.header[i] >= 'a' && p.header[i] <= 'z') p.header[i] = static_cast<char>(p.header[i] - 32);
    }
    p.nav_count = 0;
    p.nav[p.nav_count++] = {UiSettingsNavKind::header, false, UiIcon::count,
                            header.used ? Utf8View{p.header, header.used} : utf8_literal("Channel"), {}, 0};
    if (p.can_overview)
        p.nav[p.nav_count++] = {UiSettingsNavKind::page, false, UiIcon::settings, utf8_literal("Overview"), page_key, 0};
    if (p.can_permissions)
        p.nav[p.nav_count++] = {UiSettingsNavKind::page, false, UiIcon::lock, utf8_literal("Permissions"),
                                permissions_key, 0};
    if (p.can_delete) {
        p.nav[p.nav_count++] = {UiSettingsNavKind::separator, false, UiIcon::count, {}, {}, 0};
        p.nav[p.nav_count++] = {UiSettingsNavKind::action, true, UiIcon::trash,
                                p.type == 4 ? utf8_literal("Delete category") : utf8_literal("Delete channel"), {},
                                kDeleteAction};
    }
    ui_settings_scene_bind_navigation(&p.scene, {p.nav, p.nav_count}, ++p.nav_revision);
}

void load_overwrites() noexcept {
    const auto* channel = chat_state_store_find_channel(state(), owner->identity.channel_id);
    const auto stored = channel ? chat_state_store_channel_overwrites(state(), *channel)
                                : ConstSlice<PermissionOverwriteRecord>{};
    permission_overwrite_draft_load(&owner->overwrite_base, stored);
    permission_overwrite_draft_load(&owner->overwrite_draft, stored);
    owner->overwrite_conflict = owner->overwrite_echo = false;
    if (permission_overwrite_draft_find(owner->overwrite_draft, owner->selected_target) == ~0u)
        owner->selected_target = owner->identity.guild_id;
}
void queue(Op op) noexcept {
    owner->op = op;
    owner->queued = true;
    owner->retry_at = 0;
    owner->failed = false;
    reset_value(&owner->status);
    application_request_frame();
}

}
namespace {

bool guard_dirty() noexcept {
    if (!page_dirty()) return false;
    settings_layer_shake(&owner->layer);
    return true;
}

}
namespace channel_overview_detail {

bool form_valid(TextFormOwnerKey key) noexcept {
    return owner && owner->scene.active && key.scope == owner->lifetime && key.item == owner->identity.channel_id &&
           channel_overview_scope_equal(scope(key.item), owner->identity);
}

}
namespace {

bool form_delete(TextFormOwnerKey key, Utf8View) noexcept {
    if (!form_valid(key) || busy() || !owner->can_delete) return false;
    application_text_form_close(false, false);
    queue(Op::remove);
    repaint();
    return true;
}
void confirm_delete() noexcept {
    if (!owner->can_delete || busy() || g_app.text_form) return;
    const auto* channel = chat_state_store_find_channel(state(), owner->identity.channel_id);
    if (!channel) return;
    static char title[kGuildAdminNameBytes + 32];
    Bank bank{title, sizeof(title), 0};
    bank.add("Delete ");
    if (owner->type == 0 || owner->type == 5 || owner->type == 15) bank.add("#");
    bank.add(chat_state_store_channel_name(state(), *channel));
    bank.add("?");
    ApplicationTextFormRequest request{};
    request.title = {title, bank.used};
    request.context = owner->type == 4 ? utf8_literal("Channels in this category are kept. This can't be undone.")
                                       : utf8_literal("Its messages are deleted for everyone. This can't be undone.");
    request.accept = owner->type == 4 ? utf8_literal("Delete category") : utf8_literal("Delete channel");
    request.owner = {owner->lifetime, 3, owner->identity.channel_id};
    request.valid = form_valid;
    request.save = form_delete;
    request.confirmation_only = true;
    request.danger = true;
    application_text_form_open(request);
}
void open_slowmode(const UiRect& anchor, u32 current) noexcept {
    for (u32 i = 0; i < 14; ++i)
        popup_item_set(&owner->popup_items[i], slowmode_views[i], 700 + i,
                       static_cast<u16>(popup_item_enabled | (slowmode_values[i] == current ? popup_item_checked : 0)));
    owner->menu = Menu::slowmode;
    settings_layer_open_choice(&owner->layer, owner->identity.channel_id, {owner->popup_items, 14}, anchor, 240);
}
inline void open_target_menu(UiRect anchor) noexcept {
    auto& p = *owner;
    Bank bank{p.popup_text, sizeof(p.popup_text), 0};
    u32 count = 0;
    const RoleRecord* roles[kGuildRoleMaximum];
    const u32 role_count = guild_settings_sorted_roles(state(), p.identity.guild_id, {roles, kGuildRoleMaximum});
    for (u32 i = 0; i < role_count && count < kPopupCapacity; ++i) {
        if (roles[i]->id == p.identity.guild_id || permission_overwrite_draft_find(p.overwrite_draft, roles[i]->id) != ~0u)
            continue;
        popup_item_set(&p.popup_items[count], bank.add(chat_state_store_role_name(state(), *roles[i])), 2'000 + count,
                       popup_item_enabled);
        p.popup_items[count].detail = utf8_literal("Role");
        p.menu_ids[count] = roles[i]->id;
        p.menu_types[count++] = 0;
    }
    const auto& members = g_app.account_ui->guild_member_store;
    const auto& users = g_app.account_ui->user_store;
    bool separated = false;
    for (u32 i = 0; i < members.slot_extent && count < kPopupCapacity; ++i) {
        const auto& m = members.records[i];
        if (!m.occupied || m.guild_id != p.identity.guild_id ||
            permission_overwrite_draft_find(p.overwrite_draft, m.user_id) != ~0u)
            continue;
        Utf8View name = guild_member_store_nickname(m);
        if (!name.bytes)
            if (const auto* user = user_store_find(users, m.user_id)) name = user_store_name(users, *user);
        if (!name.bytes) continue;
        popup_item_set(&p.popup_items[count], bank.add(name), 2'000 + count,
                       static_cast<u16>(popup_item_enabled | (!separated && count ? popup_item_separator_before : 0)));
        p.popup_items[count].detail = utf8_literal("Member");
        separated = true;
        p.menu_ids[count] = m.user_id;
        p.menu_types[count++] = 1;
    }
    if (!count) return;
    p.menu = Menu::target;
    settings_layer_open_choice(&p.layer, p.identity.channel_id, {p.popup_items, count}, anchor, 280);
}
inline void set_override(u64 id, PermissionSet bit, PermissionTriState value) noexcept {
    auto& d = owner->overwrite_draft;
    if (permission_overwrite_draft_find(d, id) == ~0u && !permission_overwrite_draft_add(&d, id, 0)) return;
    permission_overwrite_draft_set(&d, id, bit, value);
    // An implicit @everyone entry that returns to neutral is dropped again.
    const u32 index = permission_overwrite_draft_find(d, id);
    if (id == owner->identity.guild_id && index != ~0u && !d.entries[index].allow && !d.entries[index].deny &&
        permission_overwrite_draft_find(owner->overwrite_base, id) == ~0u)
        permission_overwrite_draft_remove(&d, id);
}

void request_close() noexcept;
inline void select(UiPageKey key) noexcept {
    auto& p = *owner;
    if (guard_dirty()) return;
    settings_layer_close_choice(&p.layer);
    p.failed = false;
    reset_value(&p.status);
    if (ui_page_key_equal(key, permissions_key)) load_overwrites();
    ui_page_registry_select(&p.registry, key);
    project();
    ui_settings_scene_focus(&p.scene, {UiSettingsTargetKind::page, key, 0});
    repaint();
}
#if defined(MAICORD_TOUCH_SHELL)
// Change Category and its way back: the Overview's draft goes along, so no unsaved change holds them back.
void step(UiPageKey key) noexcept {
    auto& p = *owner;
    settings_layer_close_choice(&p.layer);
    ui_page_registry_select(&p.registry, key);
    project();
    ui_settings_scene_focus(&p.scene, {UiSettingsTargetKind::page, key, 0});
    repaint();
}
#endif

}
namespace channel_overview_detail {

void activate_hook(SettingsLayer*, const SettingsLayerActivation& activation) noexcept {
    auto& p = *owner;
    auto& c = p.controller;
    const auto target = activation.value.target;
    if (target.kind == UiSettingsTargetKind::close) {
        request_close();
        return;
    }
    if (target.kind == UiSettingsTargetKind::page) {
        if (!ui_page_key_equal(target.page, p.scene.selected_page)) select(target.page);
        return;
    }
    if (target.kind == UiSettingsTargetKind::action) {
        if (target.control_id == kDeleteAction && !guard_dirty()) confirm_delete();
        return;
    }
    const bool permissions = selected_permissions();
    if (target.kind == UiSettingsTargetKind::save) {
        if (!footer_can_save()) return;
        if (permissions) queue(Op::overwrites);
        else if (p.text) channel_overview_controller_save(&c);
        else queue(Op::update);
        application_composer_text_input_suspend();
        repaint();
        return;
    }
    if (target.kind == UiSettingsTargetKind::reset) {
        if (busy()) return;
        p.failed = false;
        reset_value(&p.status);
        if (permissions) load_overwrites();
        else if (p.text) {
            if (channel_overview_controller_reset(&c)) import_models();
        } else {
            copy_bytes(&p.draft, &p.base, sizeof(p.draft));
            p.conflict = false;
            import_models();
        }
        repaint();
        return;
    }
    if (target.kind != UiSettingsTargetKind::control) return;
    const u64 id = target.control_id;
#if defined(MAICORD_TOUCH_SHELL)
    if (id == control_touch_permissions) {
        select(permissions_key);
        return;
    }
    if (id == control_touch_delete) {
        if (!guard_dirty()) confirm_delete();
        return;
    }
#endif
    if (!permissions && (id == 1 || (id == 2 && p.text))) {
        settings_layer_focus(&p.layer, target);
        return;
    }
    if (id == control_notice) {
        if (permissions && p.overwrite_conflict) load_overwrites();
        else if (!p.text && p.fetch_failed) {
            p.fetch_failed = false;
            queue(Op::fetch);
        } else if (!p.text && p.conflict) {
            p.loaded = false;
            p.conflict = false;
            queue(Op::fetch);
        }
        repaint();
        return;
    }
    if (!permissions && p.text && id == 5) {
        if (c.phase == ChannelOverviewPhase::conflict) channel_overview_controller_rebase(&c);
        else channel_overview_controller_reload(&c);
        repaint();
        return;
    }
    if (!editable()) return;
    if (permissions) {
        if (id == control_sync) {
            if (const auto* parent = parent_channel())
                permission_overwrite_draft_load(&p.overwrite_draft, chat_state_store_channel_overwrites(state(), *parent));
            if (permission_overwrite_draft_find(p.overwrite_draft, p.selected_target) == ~0u)
                p.selected_target = p.identity.guild_id;
        } else if (id == control_add_target) open_target_menu(activation.anchor);
        else if (id >= kTargetBase && id <= kTargetBase + kPermissionOverwriteDraftMaximum) {
            const u32 index = static_cast<u32>(id - kTargetBase);
            const u64 selected = index < p.overwrite_draft.count ? p.overwrite_draft.entries[index].id
                                                                 : p.identity.guild_id;
            if (activation.button && selected != p.identity.guild_id) {
                permission_overwrite_draft_remove(&p.overwrite_draft, selected);
                if (p.selected_target == selected) p.selected_target = p.identity.guild_id;
            } else p.selected_target = selected;
        } else if (id >= control_permission && id < control_permission + permission_grid_entries().count &&
                   activation.value.selected_choice <= 2)
            set_override(p.selected_target, permission_grid_entries()[static_cast<u32>(id - control_permission)].bit,
                         static_cast<PermissionTriState>(activation.value.selected_choice));
        repaint();
        return;
    }
#if defined(MAICORD_TOUCH_SHELL)
    // The touch page's Slowmode Cooldown slider: a stop sets its interval (the custom stop keeps the channel's).
    if (id == 3 && activation.value.kind == UiSettingsControlKind::slider) {
        const u32 stop = activation.value.selected_choice;
        if (stop < 14 && p.text)
            channel_overview_controller_edit(&c, {{}, {}, slowmode_values[stop], channel_overview_slowmode, false});
        else if (stop < 14 && p.loaded && p.can_overview) p.draft.slowmode_seconds = slowmode_values[stop];
        repaint();
        return;
    }
    if (p.text && id == control_touch_category) {
        step(category_key);
        return;
    }
    if (p.text && (id == control_touch_uncategorized || (id >= kCategoryRows && id < kCategoryRows + p.category_count))) {
        ChannelOverviewPatch move{};
        move.fields = channel_overview_parent;
        move.parent_id = id == control_touch_uncategorized ? 0 : p.category_ids[id - kCategoryRows];
        channel_overview_controller_edit(&c, move);
        step(page_key);
        return;
    }
    if (p.text && id == control_touch_archive &&
        activation.value.selected_choice < sizeof(kChannelOverviewArchiveMinutes) / sizeof(u32)) {
        ChannelOverviewPatch archive{};
        archive.fields = channel_overview_archive;
        archive.archive_minutes = kChannelOverviewArchiveMinutes[activation.value.selected_choice];
        channel_overview_controller_edit(&c, archive);
        repaint();
        return;
    }
#endif
    if (p.text) {
        if (id == 4) {
            channel_overview_controller_edit(&c, {{}, {}, 0, channel_overview_nsfw, !c.draft.nsfw});
            ui_settings_scene_animate_toggle(&p.scene, target, c.draft.nsfw, clock_monotonic_milliseconds());
            repaint();
        } else if (id == 3) open_slowmode(activation.anchor, c.draft.slowmode_seconds);
        return;
    }
    if (!p.loaded || !p.can_overview) return;
    if (id == 4) {
        p.draft.nsfw = activation.value.checked;
        ui_settings_scene_animate_toggle(&p.scene, target, p.draft.nsfw, clock_monotonic_milliseconds());
    } else if (id == 3) open_slowmode(activation.anchor, p.draft.slowmode_seconds);
    else if (id == control_bitrate && activation.value.selected_choice < kBitrateSteps)
        p.draft.bitrate = kChannelSettingsBitrates[activation.value.selected_choice];
    else if (id == control_user_limit && activation.value.selected_choice <= kChannelSettingsUserLimitMaximum)
        p.draft.user_limit = activation.value.selected_choice;
    repaint();
}
void choose_hook(SettingsLayer*, u32 action) noexcept {
    auto& p = *owner;
    const Menu menu = p.menu;
    p.menu = Menu::none;
    if (!action || !editable()) return;
    if (menu == Menu::slowmode) {
        if (p.text)
            channel_overview_controller_edit(&p.controller,
                                             {{}, {}, slowmode_values[action - 700], channel_overview_slowmode, false});
        else p.draft.slowmode_seconds = slowmode_values[action - 700];
    } else if (menu == Menu::target) {
        const u32 index = action - 2'000;
        if (permission_overwrite_draft_add(&p.overwrite_draft, p.menu_ids[index], p.menu_types[index]))
            p.selected_target = p.menu_ids[index];
    }
}
SettingsLayerEditor editor_hook(SettingsLayer*, u64 control) noexcept {
    if (selected_permissions() || !(control == 1 || (control == 2 && owner->text))) return {};
    return {&owner->models[control - 1], &owner->bindings[control - 1], control == 2};
}
bool edited_hook(SettingsLayer*, u64 control) noexcept {
    const auto text = message_composer_text(owner->models[control - 1]);
    if (owner->text) {
        ChannelOverviewPatch patch{};
        patch.fields = control == 2 ? channel_overview_topic : channel_overview_name;
        if (control == 2) patch.topic = text;
        else patch.name = text;
        return channel_overview_controller_edit(&owner->controller, patch);
    }
    // The model edits draft.name in place; only the length needs updating.
    owner->draft.name_bytes = static_cast<u16>(minimum(text.bytes, kGuildAdminNameBytes));
    return true;
}
void close_hook(SettingsLayer*) noexcept { request_close(); }

}
namespace {

// Its callers are the layer's activate and close hooks, so the owner exists.
void request_close() noexcept {
    settings_layer_close_choice(&owner->layer);
    if (guard_dirty()) {
        repaint();
        return;
    }
    application_channel_overview_close();
}

}
namespace channel_overview_detail {

// Rebaseline clean drafts from the stores; flag dirty ones.
bool reconcile() noexcept {
    auto& p = *owner;
    const u64 now = clock_monotonic_milliseconds();
    bool changed = false;
    if (!busy()) {
        const auto* channel = chat_state_store_find_channel(state(), p.identity.channel_id);
        const auto stored = channel ? chat_state_store_channel_overwrites(state(), *channel)
                                    : ConstSlice<PermissionOverwriteRecord>{};
        const bool same = permission_overwrite_draft_equal(p.overwrite_base, stored);
        if (p.overwrite_echo) {
            if (same || deadline_due(now, p.overwrite_echo_until)) p.overwrite_echo = false;
        } else if (!same) {
            if (overwrites_dirty()) changed = !p.overwrite_conflict, p.overwrite_conflict = true;
            else {
                load_overwrites();
                changed = true;
            }
        }
    }
    return changed;
}

const HostedModal* active_modal() noexcept {
    if (!g_settings_modal_owners) return nullptr;
    for (const auto& modal : kModals)
        if (modal.active()) return &modal;
    return nullptr;
}

}

bool application_channel_overview_active() noexcept {
    return active_modal() || (owner && owner->scene.active);
}
#if defined(MAICORD_TOUCH_SHELL)

bool application_channel_overview_touch_back(bool go) noexcept {
    if (!owner || !owner->scene.active || g_app.renderer.settings_scene != &owner->scene || !owner->scene.stack_width)
        return false;
    // Change Category returns to Channel Settings with the draft as it was.
    if (selected_category()) {
        if (go) step(page_key);
        return true;
    }
    if (!selected_permissions() || !owner->can_overview) return false;
    if (go) select(page_key);
    return true;
}
#endif

}
