#pragma once

#include "maicord/core/utf.hpp"

namespace maicord {

// Channel topics (the channel object's "topic"; post guidelines for forum and media channels), kept beside the chat
// state. Each guild's topics are one heap block, sized exactly: the channel ids (u64 each), then the end offset of
// each topic in the text (u32 each), then the topic bytes, so a stored topic costs 12 bytes plus its text. A guild
// without topics has no block. A change rebuilds its guild's block; removing the guild frees it.
inline constexpr u32 kChannelTopicMaximumBytes = 12'288; // 4096 characters, at most 3 UTF-8 bytes per UTF-16 unit

struct ChannelTopicGuild {
    u64 guild_id;
    u8* block;
    u32 count;
    u32 text_bytes;
};

struct ChannelTopicStore {
    ChannelTopicGuild* guilds;
    u32 guild_count;
    u32 guild_capacity;
    // Advances with every change, for views that cache a topic.
    u32 revision;
};

// One channel's topic as a guild's channels list it: an empty topic is none.
struct ChannelTopicInput {
    u64 channel_id;
    Utf8View topic;
};
using ChannelTopicRead = bool (*)(const void* context, u32 index, ChannelTopicInput* output) noexcept;

// Replaces every topic of the guild with the `count` the reader lists (ids distinct; empty topics are skipped). False,
// with the guild's topics removed, when memory is exhausted.
bool channel_topic_store_replace_guild(ChannelTopicStore*, u64 guild_id, u32 count, ChannelTopicRead read,
                                       const void* context) noexcept;
// Sets one channel's topic; an empty topic removes it. False, with the topic removed, when memory is exhausted.
bool channel_topic_store_set(ChannelTopicStore*, u64 guild_id, u64 channel_id, Utf8View topic) noexcept;
void channel_topic_store_remove_guild(ChannelTopicStore*, u64 guild_id) noexcept;
// Frees every block and the guild table.
void channel_topic_store_clear(ChannelTopicStore*) noexcept;
// Empty when the channel has no topic.
Utf8View channel_topic_store_find(const ChannelTopicStore&, u64 guild_id, u64 channel_id) noexcept;
// Bytes the store holds: blocks and the guild table.
usize channel_topic_store_bytes(const ChannelTopicStore&) noexcept;

} // namespace maicord
