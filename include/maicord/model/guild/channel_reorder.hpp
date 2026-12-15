#pragma once
#include "maicord/model/chat/chat_state.hpp"

namespace maicord {
struct GuildAdminPosition;

// Channel list drag-and-drop. Text-like (text, announcement, forum, media),
// voice-like (voice, stage) and category channels are independent sort groups.
// A group's guild-wide order is its uncategorized channels, then each
// category's channels, ordered by (position, id). A move renumbers positions
// 0..n-1 along the new order and sends only changed entries, plus parent_id
// for a channel that changes category. Hidden channels take no part.

enum class ChannelReorderDrop : u8 {
    before, // above the target row (same group, or a category for categories)
    after,  // below the target row
    into,   // onto a category header: first in that category's group
};

enum class ChannelSortGroup : u8 { none, text, voice, category };
ChannelSortGroup channel_sort_group(u8 type) noexcept;

// Channel list order. Uncategorized channels lead, then each category by
// (position, id). Inside one, every channel except voice and stage lists by
// position, then voice and stage channels by position; equal positions fall
// back to ascending ID. The channel rail and any picker that lists a server's
// channels share it.
//
// A channel's position key inside its category: voice and stage channels sit
// 10000 positions later, behind any text-like channel a server really has.
u32 channel_list_position(u8 type, u32 position) noexcept;
// Whether guild channel `a` lists before `b` (categories included, threads not).
bool channel_list_before(const ChatStateStore&, const ChannelRecord& a, const ChannelRecord& b) noexcept;
// Inserts the channel into the first `count` IDs of `ids`, which are in channel list order, and returns the new count.
// A full list drops the channel that sorts last.
u32 channel_list_insert(const ChatStateStore&, const ChannelRecord& channel, Slice<u64> ids, u32 count) noexcept;

// Whether a drop is meaningful (same guild, compatible groups, visible rows).
// Permission checks belong to the caller.
bool channel_reorder_valid(const ChatStateStore&, u64 source_id, u64 target_id, ChannelReorderDrop) noexcept;

// Writes the PATCH /guilds/{id}/channels entries. Returns the entry count,
// zero when the layout would not change, ~0u when the move is invalid or the
// output is too small.
u32 channel_reorder_plan(const ChatStateStore&, u64 source_id, u64 target_id, ChannelReorderDrop,
                         Slice<GuildAdminPosition> output) noexcept;

} // namespace maicord
