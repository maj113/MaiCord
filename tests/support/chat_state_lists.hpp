#pragma once
// The channel lists of ChatStateStore, for tests: the link step for a store that a test builds by hand (records and
// channel_order written directly).
#include "maicord/model/chat/chat_state.hpp"

namespace maicord {

// Links every channel of channel_order (ascending IDs) into its list, for a store built without the upserts.
inline void chat_state_store_link_lists(ChatStateStore* store) noexcept {
    for (u32 order = 0; order < store->guild_count; ++order)
        store->guilds[store->guild_order[order]].channel_list = {};
    store->private_channel_list = store->detached_channel_list = {};
    for (u32 order = 0; order < store->channel_count; ++order) {
        const u16 slot = store->channel_order[order];
        ChannelRecord& channel = store->channels[slot];
        const GuildRecord* guild = channel.guild_id ? chat_state_store_find_guild(*store, channel.guild_id) : nullptr;
        ChannelList& list = guild ? store->guilds[guild - store->guilds].channel_list
                            : channel.guild_id ? store->detached_channel_list
                                               : store->private_channel_list;
        channel.guild_next = 0;
        if (list.tail) store->channels[list.tail - 1].guild_next = static_cast<u16>(slot + 1);
        else list.head = static_cast<u16>(slot + 1);
        list.tail = static_cast<u16>(slot + 1);
    }
}

} // namespace maicord
