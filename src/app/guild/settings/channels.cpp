#if defined(MAICORD_TOUCH_SHELL)
#include "page_common.hpp"
#include "../lifecycle.hpp"
#include "maicord/model/guild/channel_reorder.hpp"
#include "maicord/model/guild/permission_bits.hpp"
#include "maicord/protocol/guild/admin.hpp"

namespace maicord::app_detail::server_settings {
namespace {

constexpr u64 kChannelRowBase = 20'000;

bool manage_channels() noexcept { return (owner->access.permissions & kPermissionManageChannels) != 0; }
// The server's categories and channels (threads left out) in the channel list's order, and its signature: the ids,
// positions, parents and names' lengths, so a move, rename or new channel shows.
u64 collect() noexcept {
    auto& p = *owner;
    const auto& s = state();
    p.channel_row_count = 0;
    u64 signature = 1469598103934665603ull;
    for (const auto* c = chat_state_store_first_guild_channel(s, p.guild_id);
         c && p.channel_row_count < kGuildChannelRowCapacity; c = chat_state_store_next_guild_channel(s, *c)) {
        if (c->guild_id != p.guild_id || channel_sort_group(c->type) == ChannelSortGroup::none) continue;
        signature = (signature ^ (c->id + c->parent_id * 31 + c->position * 131 + c->name_bytes)) * 1099511628211ull;
        u32 at = p.channel_row_count++;
        for (; at > 0; --at) {
            const auto* before = chat_state_store_find_channel(s, p.channel_rows[at - 1]);
            if (before && channel_list_before(s, *before, *c)) break;
            p.channel_rows[at] = p.channel_rows[at - 1];
        }
        p.channel_rows[at] = c->id;
    }
    return signature;
}

void project(Bank& bank) noexcept {
    auto& p = *owner;
    p.channel_signature = collect();
    const bool reorder = manage_channels() && editable();
    if (reorder)
        push_row(control_channels_help, "Drag a channel to move it. The move saves at once.", {},
                 UiSettingsControlKind::footnote, true);
    for (u32 i = 0; i < p.channel_row_count; ++i) {
        const auto* c = chat_state_store_find_channel(state(), p.channel_rows[i]);
        if (!c) continue;
        const Utf8View name = bank.add(chat_state_store_channel_name(state(), *c));
        if (c->type == 4) push_category(kChannelRowBase + i, name);
        else if (reorder)
            push_row(kChannelRowBase + i, name, {}, UiSettingsControlKind::action, true, false, {},
                     {UiSettingsVariant::standard, ui_settings_presentation_grip, kUiSettingsNoDefault});
        else
            push_row(kChannelRowBase + i, name, {}, UiSettingsControlKind::disclosure, true, false, {},
                     {UiSettingsVariant::standard, 0, kUiSettingsNoDefault, 0, 0, ui_settings_more_plain});
    }
    if (!p.channel_row_count) push_notice("This server has no channels yet.");
}

bool reconcile(u64) noexcept {
    auto& p = *owner;
    const u64 signature = p.channel_signature;
    return collect() != signature;
}

}

void channels_drop(u64 dragged, u64 target, bool after) noexcept {
    auto& p = *owner;
    if (!manage_channels() || !editable() || dragged < kChannelRowBase || target < kChannelRowBase ||
        dragged - kChannelRowBase >= p.channel_row_count || target - kChannelRowBase >= p.channel_row_count)
        return;
    static GuildAdminPosition positions[kGuildAdminMaximumPositions];
    const u32 count = channel_reorder_plan(state(), p.channel_rows[dragged - kChannelRowBase],
                                           p.channel_rows[target - kChannelRowBase],
                                           after ? ChannelReorderDrop::after : ChannelReorderDrop::before,
                                           {positions, kGuildAdminMaximumPositions});
    if (count && count != ~0u && !application_guild_lifecycle_reorder_channels(p.guild_id, {positions, count}))
        show_failure(utf8_literal("Another move is still saving. Try again in a moment."));
}

const PageOps kChannelsPage{nullptr, project, nullptr, nullptr, nullptr, nullptr,
                            nullptr, reconcile, nullptr, nullptr, nullptr, nullptr};

}
#endif
