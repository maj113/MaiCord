#include "channel_follow.hpp"
#include "../account/account_access.hpp"
#include "../account/account_presentation.hpp"
#include "../account/account_ui_runtime.hpp"
#include "composer/composer.hpp"
#include "messages/history.hpp"
#include "messages/interaction.hpp"
#include "../shell/state.hpp"
#include "../shell/toast.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "maicord/core/utf.hpp"
#include "maicord/model/guild/settings_model.hpp"
#include "maicord/protocol/guild/assets.hpp"
#include "maicord/protocol/guild/automation.hpp"
#include "maicord/ui/shell/popup_scene.hpp"

namespace maicord::app_detail {
namespace {

constexpr u32 kActionBase = 0x4643'0000u; // "FC"
constexpr u32 kItems = 256, kLabelBytes = 104;
constexpr float kPickerWidth = 280;
// Discord's error code for a channel at its webhook limit.
constexpr u64 kMaximumWebhooks = 30'007;
constexpr Utf8View kFailed = utf8_literal("Following the channel did not work. Try again.");

struct ChannelFollow {
    u64 scope;
    u64 source;
    // The picked target: queued until the DETAILS lane takes it, then sent as request_id.
    GuildAutomationRequest request;
    u64 request_id, retry_at;
    bool queued;
};
ChannelFollow follow{};
// The picker's rows, and each target row's channel and server (row action - kActionBase): pages committed
// when the picker opens and released when it closes.
struct FollowPicker {
    u64 channels[kItems], guilds[kItems];
    PopupItem items[kItems];
    char labels[kItems][kLabelBytes];
};
FollowPicker* picker;

bool scope_current() noexcept {
    if (follow.scope != g_app.plugin_account_scope_serial) {
        reset_value(&follow);
        follow.scope = g_app.plugin_account_scope_serial;
    }
    return g_app.account_ui && g_app.account.instance;
}

bool picker_open() noexcept {
    return picker && g_app.popup_scene.active && g_app.popup_owner_kind == PopupOwnerKind::channel_follow;
}

Utf8View label(u32 index, Utf8View prefix, Utf8View name) noexcept {
    char* text = picker->labels[index];
    const u32 bytes = utf8_copy_truncated(text, kLabelBytes, prefix);
    return {text, bytes + utf8_copy_truncated(text + bytes, kLabelBytes - bytes, name)};
}

}

MessageComposerFollow application_channel_follow_mode() noexcept {
    if (!g_app.account_ui || g_app.message_edit.editor_active) return MessageComposerFollow::none;
    const auto& state = g_app.account_ui->chat_state;
    const auto* channel =
        state.home_selected ? nullptr : chat_state_store_find_channel(state, state.selected_channel_id);
    if (!channel || channel->type != 5 || !channel->permissions_resolved ||
        (channel->actions & channel_action_send_messages))
        return MessageComposerFollow::none;
#if defined(MAICORD_TOUCH_SHELL)
    if (g_app.shell_scene.layout_flags & ui_shell_layout_touch) return MessageComposerFollow::card;
#endif
    return MessageComposerFollow::bar;
}

bool application_channel_follow_open(const UiRect& anchor) noexcept {
    if (application_channel_follow_mode() == MessageComposerFollow::none || !scope_current() ||
        (!picker && !(picker = commit_pages<FollowPicker>())))
        return false;
    const auto& state = g_app.account_ui->chat_state;
    const auto& rail = g_app.account_ui->navigation_view;
    follow.source = state.selected_channel_id;
    u32 count = 0, targets = 0;
    for (u32 i = 0; i < rail.guild_count && count + 2 <= kItems; ++i) {
        const GuildViewRow& row = rail.guild_rows[i];
        const auto* guild = row.folder_role != GuildFolderRole::header && !row.unavailable
                                ? chat_state_store_find_guild(state, row.id)
                                : nullptr;
        const u32 found =
            guild ? channel_follow_targets(state, row.id, {picker->channels + targets, kItems - count - 1})
                  : 0;
        if (!found) continue;
        PopupItem& header = picker->items[count];
        reset_value(&header);
        header.label = label(count, {}, chat_state_store_guild_name(state, *guild));
        header.flags = static_cast<u16>(count ? popup_item_separator_before : popup_item_none);
#if defined(MAICORD_TOUCH_SHELL)
        header.flags = static_cast<u16>(header.flags | popup_item_group_title);
#endif
        ++count;
        for (const u32 end = targets + found; targets < end; ++targets, ++count) {
            const auto* channel = chat_state_store_find_channel(state, picker->channels[targets]);
            picker->guilds[targets] = row.id;
            PopupItem& item = picker->items[count];
            reset_value(&item);
            item.label = label(count, utf8_literal("#"), chat_state_store_channel_name(state, *channel));
            item.action = kActionBase + targets;
            item.flags = popup_item_enabled;
        }
    }
    if (!count) {
        if (!picker_open()) application_channel_follow_closed();
        application_toast_show(UiToastKind::failure,
                               utf8_literal("You don't have webhook permissions in any server you're in."));
        return true;
    }
    if (!popup_scene_open(&g_app.popup_scene, PopupKind::context_menu, follow.source, {picker->items, count},
                          anchor, application_viewport_dips(), kPickerWidth, true)
             .ok()) {
        if (!picker_open()) application_channel_follow_closed();
        return false;
    }
    set_popup_owner(PopupOwnerKind::channel_follow);
    return refresh_popup_text();
}

bool application_channel_follow_menu_action(u32 action) noexcept {
    return picker_open() && action >= kActionBase && action < kActionBase + kItems;
}

bool application_channel_follow_menu_activate(u32 action) noexcept {
    if (!application_channel_follow_menu_action(action)) return false;
    const u64 channel = picker->channels[action - kActionBase], guild = picker->guilds[action - kActionBase];
    if (!dismiss_popup()) return false;
    // An account switch drops the picker's source. One follow at a time: the picker opens again once the
    // last one is answered.
    if (!scope_current() || !follow.source || follow.queued || follow.request_id) return true;
    reset_value(&follow.request);
    follow.request.operation = GuildAutomationOperation::channel_follow;
    follow.request.guild_id = guild;
    follow.request.target_id = follow.source;
    follow.request.webhook_channel_id = channel;
    follow.queued = true;
    follow.retry_at = 0;
    return pump_message_history();
}

void application_channel_follow_closed() noexcept {
    if (picker) pages_release(picker, sizeof(FollowPicker));
    picker = nullptr;
}

bool application_channel_follow_pending(u64 now_ms) noexcept {
    return follow.queued && scope_current() && follow.retry_at <= now_ms && application_account_connected();
}

bool application_channel_follow_submit(u64 request_id, u64 now_ms) noexcept {
    if (!application_channel_follow_pending(now_ms)) return false;
    const auto submitted =
        account_module_guild_automation(g_app.account.instance, &follow.request, request_id);
    if (submit_busy(submitted, follow.retry_at, now_ms, 100)) return false;
    follow.queued = false;
    if (!submitted.ok()) {
        application_toast_show(UiToastKind::failure, kFailed);
        return false;
    }
    follow.request_id = request_id;
    return true;
}

bool application_channel_follow_response(const RestClientResponse& response, Utf8View body) noexcept {
    if (!follow.request_id || response.request_id != follow.request_id || !scope_current()) return true;
    follow.request_id = 0;
    if (response.succeeded()) {
        application_toast_show(UiToastKind::success, utf8_literal("Updates from this channel now go to your server."));
        return true;
    }
    const Slice<u32> scratch{g_app.account_ui->message_history_object_structurals,
                             kMessageHistoryObjectStructuralCount};
    const bool full = response.transport_ok() && body.bytes &&
                      guild_asset_error_code(body, scratch) == kMaximumWebhooks;
    application_toast_show(UiToastKind::failure, full ? utf8_literal("That channel cannot have more webhooks. Remove one or pick another channel.")
                                                      : kFailed);
    return true;
}

}
