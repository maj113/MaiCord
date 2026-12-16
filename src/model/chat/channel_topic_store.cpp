#include "maicord/model/chat/channel_topic_store.hpp"
#include "maicord/core/heap.hpp"
#include "maicord/core/memory.hpp"

namespace maicord {
namespace {

const u64* block_ids(const ChannelTopicGuild& guild) noexcept { return reinterpret_cast<const u64*>(guild.block); }
const u32* block_ends(const ChannelTopicGuild& guild) noexcept {
    return reinterpret_cast<const u32*>(guild.block + usize{guild.count} * 8);
}
const char* block_text(const ChannelTopicGuild& guild) noexcept {
    return reinterpret_cast<const char*>(guild.block + usize{guild.count} * 12);
}

ChannelTopicGuild* find_guild(const ChannelTopicStore& store, u64 guild_id) noexcept {
    for (u32 i = 0; i < store.guild_count; ++i)
        if (store.guilds[i].guild_id == guild_id) return &store.guilds[i];
    return nullptr;
}

void drop_guild(ChannelTopicStore* store, ChannelTopicGuild* guild) noexcept {
    heap_free(guild->block);
    *guild = store->guilds[--store->guild_count];
}

// A block for `count` topics of `text_bytes` in total, filled by append; the writer keeps the cursors.
struct BlockWriter {
    u8* block;
    u32 count, text_bytes, index, text_used;
    void append(u64 channel_id, Utf8View topic) noexcept {
        reinterpret_cast<u64*>(block)[index] = channel_id;
        copy_bytes(block + usize{count} * 12 + text_used, topic.data, topic.bytes);
        text_used += topic.bytes;
        reinterpret_cast<u32*>(block + usize{count} * 8)[index++] = text_used;
    }
};

// Installs a filled block as the guild's, adding the guild's entry when it has none. False when the guild table
// cannot grow; the block is then freed.
bool install(ChannelTopicStore* store, u64 guild_id, const BlockWriter& writer) noexcept {
    ChannelTopicGuild* guild = find_guild(*store, guild_id);
    if (!guild) {
        if (store->guild_count == store->guild_capacity) {
            const u32 capacity = store->guild_capacity ? store->guild_capacity * 2 : 16;
            auto* grown = static_cast<ChannelTopicGuild*>(heap_allocate(usize{capacity} * sizeof(ChannelTopicGuild)));
            if (!grown) {
                heap_free(writer.block);
                return false;
            }
            if (store->guilds) {
                copy_bytes(grown, store->guilds, store->guild_count * u32{sizeof(ChannelTopicGuild)});
                heap_free(store->guilds);
            }
            store->guilds = grown;
            store->guild_capacity = capacity;
        }
        guild = &store->guilds[store->guild_count++];
        guild->guild_id = guild_id;
        guild->block = nullptr;
    }
    if (guild->block) heap_free(guild->block);
    guild->block = writer.block;
    guild->count = writer.count;
    guild->text_bytes = writer.text_bytes;
    return true;
}

bool topic_kept(Utf8View topic) noexcept { return topic.bytes != 0 && topic.bytes <= kChannelTopicMaximumBytes; }

// A guild's topics with one channel's replaced: its stored topic reads empty and the new one follows the rest.
struct SetContext {
    const ChannelTopicGuild* guild;
    u64 channel_id;
    Utf8View topic;
};
bool read_set(const void* opaque, u32 index, ChannelTopicInput* output) noexcept {
    const auto& context = *static_cast<const SetContext*>(opaque);
    const ChannelTopicGuild* guild = context.guild;
    if (!guild || index == guild->count) {
        *output = {context.channel_id, context.topic};
        return true;
    }
    const u64 id = block_ids(*guild)[index];
    const u32 begin = index ? block_ends(*guild)[index - 1] : 0;
    *output = {id, id == context.channel_id ? Utf8View{} : Utf8View{block_text(*guild) + begin,
                                                                   block_ends(*guild)[index] - begin}};
    return true;
}

} // namespace

bool channel_topic_store_replace_guild(ChannelTopicStore* store, u64 guild_id, u32 count, ChannelTopicRead read,
                                       const void* context) noexcept {
    ++store->revision;
    BlockWriter writer{};
    ChannelTopicInput input{};
    for (u32 i = 0; i < count; ++i)
        if (read(context, i, &input) && topic_kept(input.topic)) {
            ++writer.count;
            writer.text_bytes += input.topic.bytes;
        }
    if (!writer.count) {
        if (ChannelTopicGuild* guild = find_guild(*store, guild_id)) drop_guild(store, guild);
        return true;
    }
    writer.block = static_cast<u8*>(heap_allocate(usize{writer.count} * 12 + writer.text_bytes));
    if (!writer.block) {
        if (ChannelTopicGuild* guild = find_guild(*store, guild_id)) drop_guild(store, guild);
        return false;
    }
    for (u32 i = 0; i < count; ++i)
        if (read(context, i, &input) && topic_kept(input.topic)) writer.append(input.channel_id, input.topic);
    return install(store, guild_id, writer);
}

bool channel_topic_store_set(ChannelTopicStore* store, u64 guild_id, u64 channel_id, Utf8View topic) noexcept {
    if (!topic_kept(topic)) topic = {};
    const Utf8View stored = channel_topic_store_find(*store, guild_id, channel_id);
    if (stored.bytes == topic.bytes && bytes_equal(stored.data, topic.data, topic.bytes)) return true;
    // The guild's block is rebuilt from the old one, which install frees once the new one is filled.
    const ChannelTopicGuild* guild = find_guild(*store, guild_id);
    const SetContext context{guild, channel_id, topic};
    return channel_topic_store_replace_guild(store, guild_id, guild ? guild->count + 1 : 1, read_set, &context);
}

void channel_topic_store_remove_guild(ChannelTopicStore* store, u64 guild_id) noexcept {
    if (ChannelTopicGuild* guild = find_guild(*store, guild_id)) {
        drop_guild(store, guild);
        ++store->revision;
    }
}

void channel_topic_store_clear(ChannelTopicStore* store) noexcept {
    for (u32 i = 0; i < store->guild_count; ++i) heap_free(store->guilds[i].block);
    if (store->guilds) heap_free(store->guilds);
    const u32 revision = store->revision + 1;
    reset_value(store);
    store->revision = revision;
}

Utf8View channel_topic_store_find(const ChannelTopicStore& store, u64 guild_id, u64 channel_id) noexcept {
    const ChannelTopicGuild* guild = guild_id ? find_guild(store, guild_id) : nullptr;
    for (u32 i = 0; guild && i < guild->count; ++i) {
        if (block_ids(*guild)[i] != channel_id) continue;
        const u32 begin = i ? block_ends(*guild)[i - 1] : 0;
        return {block_text(*guild) + begin, block_ends(*guild)[i] - begin};
    }
    return {};
}

usize channel_topic_store_bytes(const ChannelTopicStore& store) noexcept {
    usize bytes = usize{store.guild_capacity} * sizeof(ChannelTopicGuild);
    for (u32 i = 0; i < store.guild_count; ++i)
        bytes += usize{store.guilds[i].count} * 12 + store.guilds[i].text_bytes;
    return bytes;
}

} // namespace maicord
