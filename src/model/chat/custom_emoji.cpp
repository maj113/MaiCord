#include "maicord/model/chat/chat_state.hpp"

#include "maicord/core/ascii.hpp"
#include "maicord/core/byte_order.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/model/guild/permission_bits.hpp"
#include "../guild/activity.hpp"
#include "chat_state_backing.hpp"

// Not machine-outlined (see src/app/gateway/chat_state_dispatch.cpp).
#pragma clang attribute push([[clang::no_outline]], apply_to = function)

namespace maicord {
using chat_activity_detail::mutable_guild;
using chat_state_detail::back_range;
namespace {

// ASCII letters, digits and '_' only, so no UTF-8 check is needed.
inline bool valid_emoji_name(Utf8View name) noexcept {
    if (name.bytes == 0 || name.bytes > kCustomEmojiNameMaximumBytes) return false;
    for (u32 index = 0; index < name.bytes; ++index) {
        if (!ascii_is_alnum(name.data[index]) && name.data[index] != '_') return false;
    }
    return true;
}

inline bool read_role(ConstSlice<u8> roles, u32 index, u64* role_id) noexcept {
    const u64 offset = static_cast<u64>(index) * 8;
    if (offset + 8 > roles.count) return false;
    const u64 value = byte_load_le64(roles.data + static_cast<u32>(offset));
    *role_id = value;
    return value != 0;
}

inline bool roles_valid(ConstSlice<u8> roles, u32 role_count) noexcept {
    if (role_count > kGuildRoleMaximum || roles.count != role_count * 8u) return false;
    for (u32 index = 0; index < role_count; ++index) {
        u64 role_id = 0;
        if (!read_role(roles, index, &role_id)) return false;
        for (u32 previous = 0; previous < index; ++previous) {
            u64 previous_id = 0;
            if (!read_role(roles, previous, &previous_id) || previous_id == role_id) return false;
        }
    }
    return true;
}

// The guild's emoji role IDs. They are packed in record order, so the run's IDs end where the next record's begin.
inline u32 run_roles(const ChatStateStore& store, const GuildRecord& guild) noexcept {
    if (!guild.emoji_count) return 0;
    const u32 end = guild.emoji_first + guild.emoji_count;
    return (end < store.emoji_count ? store.emojis[end].role_offset : store.emoji_role_count) -
           store.emojis[guild.emoji_first].role_offset;
}

// A guild the store does not hold yet (the GUILD_CREATE preflight) has no emojis.
ChatStateStoreError admit(const ChatStateStore& store, const GuildRecord* guild, u32 emoji_count,
                          u32 role_count) noexcept {
    if (!store.emojis || !store.emoji_roles || emoji_count > kGuildEmojiMaximum)
        return ChatStateStoreError::invalid_input;
    const u32 old_emojis = guild ? guild->emoji_count : 0;
    const u32 old_roles = guild ? run_roles(store, *guild) : 0;
    // A replacement removes the guild's emojis before appending, so each array
    // peaks at its final count; back both before admitting.
    if (emoji_count > store.emoji_capacity - (store.emoji_count - old_emojis) ||
        !back_range(store, ChatStateBacking::emojis, 0, store.emoji_backed_count, store.emoji_capacity,
                    store.emoji_count - old_emojis + emoji_count))
        return ChatStateStoreError::emoji_capacity;
    if (role_count > store.emoji_role_capacity - (store.emoji_role_count - old_roles) ||
        !back_range(store, ChatStateBacking::emoji_roles, 0, store.emoji_role_backed_count,
                    store.emoji_role_capacity, store.emoji_role_count - old_roles + role_count))
        return ChatStateStoreError::emoji_role_capacity;
    return ChatStateStoreError::none;
}

// The records and role IDs after the guild's run move down over it, and the runs after it start lower.
void remove_run(ChatStateStore* store, GuildRecord* guild) noexcept {
    const u32 first = guild->emoji_first, count = guild->emoji_count;
    if (!count) return;
    const u32 end = first + count;
    const u32 role_start = store->emojis[first].role_offset;
    const u32 roles = run_roles(*store, *guild);
    copy_bytes(store->emojis + first, store->emojis + end,
               (store->emoji_count - end) * static_cast<u32>(sizeof(CustomEmojiRecord)));
    copy_bytes(store->emoji_roles + role_start, store->emoji_roles + role_start + roles,
               (store->emoji_role_count - role_start - roles) * 8u);
    store->emoji_count -= count;
    store->emoji_role_count -= roles;
    for (u32 index = first; index < store->emoji_count; ++index) store->emojis[index].role_offset -= roles;
    clear_bytes(store->emojis + store->emoji_count, count * static_cast<u32>(sizeof(CustomEmojiRecord)));
    clear_bytes(store->emoji_roles + store->emoji_role_count, roles * 8u);
    for (u32 index = 0; index < store->guild_count; ++index) {
        GuildRecord& other = store->guilds[store->guild_order[index]];
        if (other.emoji_first >= end) other.emoji_first -= count;
    }
    guild->emoji_first = guild->emoji_count = 0;
}

} // namespace

bool chat_state_store_bind_emojis_sparse(ChatStateStore* store, Slice<CustomEmojiRecord> emojis,
                                            Slice<u64> emoji_roles) noexcept {
    if (!store->guilds || store->emojis || store->emoji_roles || emojis.count == 0 || emoji_roles.count == 0 ||
        store->emoji_count ||
        store->emoji_role_count)
        return false;
    store->emojis = emojis.data;
    store->emoji_roles = emoji_roles.data;
    store->emoji_capacity = emojis.count;
    store->emoji_role_capacity = emoji_roles.count;
    // Under on-demand backing the arrays start uncommitted.
    store->emoji_backed_count = store->backing_reserve ? 0 : emojis.count;
    store->emoji_role_backed_count = store->backing_reserve ? 0 : emoji_roles.count;
    return true;
}

const CustomEmojiRecord* chat_state_store_find_emoji(const ChatStateStore& store,
                                                         u64 emoji_id) noexcept {
    if (!store.emojis || emoji_id == 0) return nullptr;
    for (u32 index = 0; index < store.emoji_count; ++index) {
        if (store.emojis[index].id == emoji_id) return &store.emojis[index];
    }
    return nullptr;
}

ConstSlice<CustomEmojiRecord> chat_state_store_guild_emojis(const ChatStateStore& store, u64 guild_id) noexcept {
    const GuildRecord* guild = chat_state_store_find_guild(store, guild_id);
    return guild ? ConstSlice<CustomEmojiRecord>{store.emojis + guild->emoji_first, guild->emoji_count}
                 : ConstSlice<CustomEmojiRecord>{};
}

Utf8View chat_state_store_emoji_name(const CustomEmojiRecord& record) noexcept {
    return record.id != 0 && record.guild_id != 0 && record.name_bytes != 0
               ? Utf8View{record.name, record.name_bytes}
               : Utf8View{};
}

bool chat_state_store_emoji_usable(const ChatStateStore& store,
                                      const CustomEmojiRecord& record) noexcept {
    if (!store.emoji_roles || record.id == 0 || record.guild_id == 0 ||
        (record.flags & custom_emoji_available) == 0 || record.role_offset > store.emoji_role_count ||
        record.role_count > store.emoji_role_count - record.role_offset)
        return false;
    if (record.role_count == 0) return true;
    for (u32 index = 0; index < record.role_count; ++index) {
        if (chat_state_store_self_has_role(store, record.guild_id,
                                              store.emoji_roles[record.role_offset + index]))
            return true;
    }
    return false;
}

bool chat_state_store_emoji_needs_nitro(const ChatStateStore& store, const CustomEmojiRecord& record,
                                        u64 channel_guild_id) noexcept {
    // Every Nitro tier, Basic and Classic too, carries custom emoji everywhere.
    return !store.self_premium_type && ((record.flags & custom_emoji_animated) != 0 || !channel_guild_id ||
                                        record.guild_id != channel_guild_id);
}

bool chat_state_store_external_emoji_allowed(const ChannelRecord* channel) noexcept {
    return !channel || !channel->guild_id || !channel->permissions_resolved ||
           (channel->effective_permissions & kPermissionUseExternalEmojis) != 0;
}

ChatStateStoreError chat_state_store_guild_emoji_admission(const ChatStateStore& store, u64 guild_id,
                                                           u32 emoji_count, u32 role_count) noexcept {
    return guild_id ? admit(store, chat_state_store_find_guild(store, guild_id), emoji_count, role_count)
                    : ChatStateStoreError::invalid_input;
}

void chat_state_store_remove_guild_emojis(ChatStateStore* store, u64 guild_id) noexcept {
    if (!store || !store->emojis || !store->emoji_roles || guild_id == 0) return;
    if (GuildRecord* guild = mutable_guild(store, guild_id)) remove_run(store, guild);
    saturating_increment(store->emoji_mutations);
}

bool chat_state_store_replace_guild_emojis(ChatStateStore* store, u64 guild_id,
                                              ConstSlice<CustomEmojiInput> emojis) noexcept {
    if (!store || guild_id == 0 ||
        emojis.count > kGuildEmojiMaximum)
        return false;
    u32 role_count = 0;
    for (u32 index = 0; index < emojis.count; ++index) {
        const CustomEmojiInput& input = emojis[index];
        if (input.id == 0 || !valid_emoji_name(input.name) ||
            !roles_valid(input.role_ids_le, input.role_count) || role_count > ~0u - input.role_count)
            return false;
        role_count += input.role_count;
        for (u32 previous = 0; previous < index; ++previous) {
            if (emojis[previous].id == input.id) return false;
        }
    }
    // The dispatch adds the guild before its emojis.
    GuildRecord* guild = mutable_guild(store, guild_id);
    if (!guild || admit(*store, guild, emojis.count, role_count) != ChatStateStoreError::none) return false;
    remove_run(store, guild);
    saturating_increment(store->emoji_mutations);
    guild->emoji_first = store->emoji_count;
    guild->emoji_count = emojis.count;
    for (u32 index = 0; index < emojis.count; ++index) {
        const CustomEmojiInput& input = emojis[index];
        CustomEmojiRecord& record = store->emojis[store->emoji_count++];
        reset_value<CustomEmojiRecord>(&record);
        record.id = input.id;
        record.guild_id = guild_id;
        record.role_offset = store->emoji_role_count;
        record.role_count = input.role_count;
        record.name_bytes = static_cast<u8>(input.name.bytes);
        record.flags = input.flags;
        copy_bytes(record.name, input.name.data, input.name.bytes);
        // roles_valid read every id above.
        for (u32 role = 0; role < input.role_count; ++role)
            store->emoji_roles[store->emoji_role_count++] = byte_load_le64(input.role_ids_le.data + role * 8u);
    }
    return true;
}

} // namespace maicord
#pragma clang attribute pop
