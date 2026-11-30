#include "maicord/app/chat/channel_memory.hpp"
#include "maicord/app/net/file_persistence.hpp"
#include "maicord/core/data_path.hpp"
#include "maicord/core/hash.hpp"
#include "maicord/core/utf.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/byte_order.hpp"
#include "maicord/model/chat/chat_state.hpp"

namespace maicord {
namespace {
constexpr u8 kMagic[] = {'M', 'C', 'C', 'M'};
constexpr u8 kVersion = 1, kTabsVersion = 2, kPinsVersion = 3;

inline bool entry_valid(const ChannelMemoryEntry& entry) noexcept {
    return entry.channel_id != 0 && entry.parent_id != entry.channel_id;
}
} // namespace

bool channel_memory_remember(ChannelMemory* memory, u64 guild_id, u64 channel_id, u64 parent_id) noexcept {
    const ChannelMemoryEntry entry{guild_id, channel_id, parent_id};
    if (!entry_valid(entry))
        return false;
    u32 found = memory->count;
    for (u32 i = 0; i < memory->count; ++i)
        if (memory->entries[i].guild_id == guild_id)
            found = i;
    if (found == 0 && memory->entries[0].channel_id == channel_id && memory->entries[0].parent_id == parent_id)
        return false;
    // Shift the newer entries down over the old slot, or over the least recent one when full.
    const u32 last = found < memory->count ? found : minimum<u32>(memory->count, kChannelMemoryCapacity - 1);
    for (u32 i = last; i > 0; --i)
        memory->entries[i] = memory->entries[i - 1];
    memory->entries[0] = entry;
    if (found == memory->count && memory->count < kChannelMemoryCapacity)
        ++memory->count;
    ++memory->revision;
    return true;
}

const ChannelMemoryEntry* channel_memory_find(const ChannelMemory& memory, u64 guild_id) noexcept {
    for (u32 i = 0; i < memory.count; ++i)
        if (memory.entries[i].guild_id == guild_id)
            return &memory.entries[i];
    return nullptr;
}

const ChannelMemoryEntry* channel_memory_latest(const ChannelMemory& memory) noexcept {
    return memory.count ? &memory.entries[0] : nullptr;
}

bool channel_memory_observe(ChannelMemory* memory, const ChatStateStore& state) noexcept {
    if (!state.selected_channel_id || state.restore_channel_id)
        return false;
    const ChannelRecord* channel = chat_state_store_find_channel(state, state.selected_channel_id);
    return channel && channel_memory_remember(memory, channel->guild_id, channel->id,
                                              channel_is_thread(channel->type) ? channel->parent_id : 0);
}

bool channel_memory_set_tabs(ChannelMemory* memory, ConstSlice<ChannelMemoryTab> tabs) noexcept {
    if (tabs.count > kChannelMemoryTabCapacity)
        return false;
    bool same = tabs.count == memory->tab_count;
    for (u32 i = 0; i < tabs.count; ++i) {
        for (u32 j = 0; j < i; ++j)
            if (tabs[j].channel_id == tabs[i].channel_id)
                return false;
        if (!tabs[i].channel_id || tabs[i].label_bytes > kChannelMemoryTabLabelBytes)
            return false;
        const ChannelMemoryTab& old = memory->tabs[i];
        same = same && old.channel_id == tabs[i].channel_id && old.guild_id == tabs[i].guild_id &&
               old.label_bytes == tabs[i].label_bytes && bytes_equal(old.label, tabs[i].label, old.label_bytes);
    }
    if (same)
        return false;
    // Tabs past tab_count keep old bytes. Every reader stops at tab_count.
    copy_bytes(memory->tabs, tabs.data, tabs.count * sizeof(ChannelMemoryTab));
    memory->tab_count = static_cast<u8>(tabs.count);
    ++memory->revision;
    return true;
}

u32 channel_memory_pin_index(ConstSlice<u64> pinned, u64 channel_id) noexcept {
    u32 at = 0;
    while (at < pinned.count && pinned[at] != channel_id)
        ++at;
    return at;
}

bool channel_memory_pin(ChannelMemory* memory, u64 channel_id, bool pinned) noexcept {
    const u32 count = memory->pinned_count;
    const u32 at = channel_memory_pin_index({memory->pinned, count}, channel_id);
    if (!channel_id || (at < count) == pinned || (pinned && count == kChannelMemoryPinCapacity))
        return false;
    if (pinned)
        memory->pinned[count] = channel_id;
    else
        copy_bytes(memory->pinned + at, memory->pinned + at + 1, (count - at - 1) * 8);
    memory->pinned_count = static_cast<u8>(pinned ? count + 1 : count - 1);
    ++memory->revision;
    return true;
}

bool channel_memory_move_pin(ChannelMemory* memory, u64 channel_id, u64 target_id, bool after) noexcept {
    const ConstSlice<u64> pinned{memory->pinned, memory->pinned_count};
    const u32 from = channel_memory_pin_index(pinned, channel_id), target = channel_memory_pin_index(pinned, target_id);
    // The index the conversation takes once it has left its own.
    const u32 to = target + after - (from < target);
    if (from == pinned.count || target == pinned.count || from == target || to == from)
        return false;
    if (from < to)
        copy_bytes(memory->pinned + from, memory->pinned + from + 1, (to - from) * 8);
    else
        copy_bytes(memory->pinned + to + 1, memory->pinned + to, (from - to) * 8);
    memory->pinned[to] = channel_id;
    ++memory->revision;
    return true;
}

u64 channel_memory_pin_neighbor(ConstSlice<u64> pinned, const ChatStateStore& state, u64 channel_id,
                                bool below) noexcept {
    const u32 at = channel_memory_pin_index(pinned, channel_id), step = below ? 1u : ~0u;
    for (u32 i = at + step; at < pinned.count && i < pinned.count; i += step)
        if (chat_state_store_find_channel(state, pinned[i]))
            return pinned[i];
    return 0;
}

void channel_memory_seed_restore(const ChannelMemory& memory, ChatStateStore* state) noexcept {
    if (const ChannelMemoryEntry* latest = channel_memory_latest(memory)) {
        state->restore_channel_id = latest->channel_id;
        state->restore_guild_id = latest->guild_id;
        state->home_selected = latest->guild_id == 0;
    }
    if (const ChannelMemoryEntry* home = channel_memory_find(memory, 0))
        state->last_private_channel_id = home->channel_id;
}

// remember, set_tabs, pin and decode keep count, tab_count, pinned_count and each label within their capacities, so
// the record fits kChannelMemoryFileBytes.
u32 channel_memory_encode(const ChannelMemory& memory, Slice<u8> output) noexcept {
    const u8 version = memory.pinned_count ? kPinsVersion : memory.tab_count ? kTabsVersion : kVersion;
    const u8 header[] = {kMagic[0], kMagic[1], kMagic[2], kMagic[3], version, memory.count};
    copy_bytes(output.data, header, sizeof(header));
    for (u32 i = 0; i < memory.count; ++i) {
        u8* at = output.data + 6 + i * kChannelMemoryEntryBytes;
        byte_store_le64(at, memory.entries[i].guild_id);
        byte_store_le64(at + 8, memory.entries[i].channel_id);
        byte_store_le64(at + 16, memory.entries[i].parent_id);
    }
    u32 at = 6 + memory.count * kChannelMemoryEntryBytes;
    if (version != kVersion)
        output.data[at++] = memory.tab_count;
    for (u32 i = 0; i < memory.tab_count; ++i) {
        const ChannelMemoryTab& tab = memory.tabs[i];
        byte_store_le64(output.data + at, tab.channel_id);
        byte_store_le64(output.data + at + 8, tab.guild_id);
        output.data[at + 16] = tab.label_bytes;
        copy_bytes(output.data + at + 17, tab.label, tab.label_bytes);
        at += 17 + tab.label_bytes;
    }
    if (version == kPinsVersion)
        output.data[at++] = memory.pinned_count;
    for (u32 i = 0; i < memory.pinned_count; ++i, at += 8)
        byte_store_le64(output.data + at, memory.pinned[i]);
    const u32 hash = hash32_bytes(output.data, at);
    byte_store_le32(output.data + at, hash);
    return at + 4;
}

bool channel_memory_decode(ConstSlice<u8> input, ChannelMemory* memory) noexcept {
    if (!memory || input.count < 10 || input.count > kChannelMemoryFileBytes ||
        !bytes_equal(input.data, kMagic, 4) || input[4] < kVersion || input[4] > kPinsVersion ||
        input[5] > kChannelMemoryCapacity)
        return false;
    const u32 entries = 6 + input[5] * kChannelMemoryEntryBytes;
    const u32 body = input.count - 4;
    if (entries > body || byte_load_le32(input.data + body) != hash32_bytes(input.data, body))
        return false;
    ChannelMemory decoded{};
    for (u32 i = 0; i < input[5]; ++i) {
        const u8* at = input.data + 6 + i * kChannelMemoryEntryBytes;
        const ChannelMemoryEntry entry{byte_load_le64(at), byte_load_le64(at + 8), byte_load_le64(at + 16)};
        if (!entry_valid(entry) || channel_memory_find(decoded, entry.guild_id))
            return false;
        decoded.entries[i] = entry;
        decoded.count = static_cast<u8>(i + 1);
    }
    // Version 2 appends the tab count and the tabs, which the saved selections do not depend on: a tab that cannot be
    // used (no channel, a repeated one, a label that is not UTF-8) is skipped, and a record that runs out of the file
    // ends the list, so one bad tab costs that tab and nothing else. Version 3 then appends the pinned conversations'
    // count and ids, read the same way: a zero or repeated id is skipped.
    ChannelMemoryTab tabs[kChannelMemoryTabCapacity]{};
    u32 count = 0;
    if (input[4] == kVersion) {
        if (entries != body)
            return false;
    } else {
        u32 at = entries;
        const u32 saved = at < body ? input[at++] : 0;
        for (u32 i = 0; i < saved && at + 17 <= body; ++i) {
            ChannelMemoryTab tab{};
            tab.channel_id = byte_load_le64(input.data + at);
            tab.guild_id = byte_load_le64(input.data + at + 8);
            tab.label_bytes = input[at + 16];
            const char* label = reinterpret_cast<const char*>(input.data + at + 17);
            if (at + 17 + tab.label_bytes > body) {
                at = body;
                break;
            }
            at += 17 + tab.label_bytes;
            bool usable = count < kChannelMemoryTabCapacity && tab.channel_id &&
                          tab.label_bytes <= kChannelMemoryTabLabelBytes &&
                          utf8_validate({label, tab.label_bytes}).valid;
            for (u32 j = 0; j < count; ++j)
                usable = usable && tabs[j].channel_id != tab.channel_id;
            if (!usable)
                continue;
            copy_bytes(tab.label, label, tab.label_bytes);
            tabs[count++] = tab;
        }
        const u32 pins = input[4] == kPinsVersion && at < body ? input[at++] : 0;
        for (u32 i = 0; i < pins && at + 8 <= body; ++i, at += 8)
            channel_memory_pin(&decoded, byte_load_le64(input.data + at), true);
    }
    if (count && !channel_memory_set_tabs(&decoded, {tabs, count}))
        return false;
    decoded.revision = memory->revision + 1;
    *memory = decoded;
    return true;
}

bool channel_memory_path(u64 profile_id, wchar_t* path, u32 capacity) noexcept {
    return profile_data_path(profile_id, path, capacity, L"accounts\\channels-", L".last");
}

bool channel_memory_load_file(const wchar_t* path, ChannelMemory* memory) noexcept {
    if (!path)
        return false;
    const u32 revision = memory->revision + 1;
    clear_bytes(memory, sizeof(*memory));
    memory->revision = revision;
    u8 record[kChannelMemoryFileBytes];
    const FileReadResult read = file_persistence_read_file(path, {record, sizeof(record)});
    return read.error == FileReadError::missing || (read.ok() && channel_memory_decode({record, read.bytes}, memory));
}

bool channel_memory_save_file(const wchar_t* path, const ChannelMemory& memory) noexcept {
    u8 record[kChannelMemoryFileBytes];
    const u32 bytes = channel_memory_encode(memory, {record, sizeof(record)});
    const u32 length = wide_length(path, 32768);
    return length && file_persistence_write_atomic(path, length, {record, bytes}).ok();
}

} // namespace maicord
