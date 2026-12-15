#pragma once
#include "maicord/app/guild/member_list_channel_binding.hpp"
#include "maicord/model/chat/chat_state.hpp"
#include "maicord/model/guild/member_store.hpp"
#include "maicord/protocol/encoding/json_ids.hpp"

namespace maicord::app_detail {
// What the touch chat header reads about a server channel (Discord's: the online count under the name, a lock on the
// channel's glyph). `scope` is the channel's member list as the Gateway counted it (null before the first packet, and
// for a conversation or an ordinary thread, which have no positional list); `restricted` is a channel that @everyone
// cannot view, whose list is not the server's everyone list.
struct ChatHeaderList {
    const MemberListScope* scope;
    bool restricted;
};

// Finds the list through the channel's visibility identity, the one the subscription asked for
// (member_list_channel_cached_id), not through the channel's own server-given id alone: that is zero for most channels.
inline ChatHeaderList chat_header_list(const ChatStateStore& state, const GuildMemberStore& members,
                                       MemberListIdentityCache* cache, const ChannelRecord* channel) noexcept {
    if (!channel || channel_is_private(channel->type)) return {};
    const u64 list = member_list_channel_cached_id(cache, state, channel->id);
    return {guild_member_store_list(members, channel->guild_id, list), list && list != kMemberListEveryone};
}

// The header's "N Online": zero (the line hides) until the list counted its online members.
inline u32 chat_header_online(const ChatHeaderList& list) noexcept {
    return list.scope && list.scope->online_count_known ? list.scope->online_count : 0;
}
}
