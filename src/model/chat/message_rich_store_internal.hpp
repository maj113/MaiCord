#pragma once

#include "maicord/model/chat/message_rich_store.hpp"
#include "maicord/core/stable_storage.hpp"
#include "maicord/model/chat/sorted_search.hpp"

namespace maicord {
namespace message_rich_store_detail {

inline constexpr u32 kReferenceFields =
    gateway_message_field_message_reference | gateway_message_field_referenced_message;
inline constexpr u32 kRichFields =
    kReferenceFields | gateway_message_field_reactions | gateway_message_field_attachments |
    gateway_message_field_embeds | gateway_message_field_sticker_items | gateway_message_field_components |
    gateway_message_field_interaction | gateway_message_field_message_snapshots | gateway_message_field_thread |
    gateway_message_field_mentions | gateway_message_field_call;

using StringVisitor = bool (*)(void*, MessageRichString*) noexcept;

inline constexpr u32 kItemBytes[kMessageRichSideKinds] = {
    sizeof(MessageRichReaction), sizeof(MessageRichAttachment), sizeof(MessageRichEmbed),
    sizeof(MessageRichEmbedField), sizeof(MessageRichSticker), sizeof(MessageRichComponent)};

// The offsets of the strings of each item kind, in storage order, one kind after the other: kind k's run starts at
// kItemStringsFirst[k].
#define MAICORD_RICH_STRING(Type, member) static_cast<u8>(__builtin_offsetof(Type, member))
#define MAICORD_RICH_MEDIA(slot)                                                                                    \
    MAICORD_RICH_STRING(MessageRichEmbed, slot.url), MAICORD_RICH_STRING(MessageRichEmbed, slot.proxy_url),         \
        MAICORD_RICH_STRING(MessageRichEmbed, slot.content_type), MAICORD_RICH_STRING(MessageRichEmbed, slot.description)
inline constexpr u8 kItemStrings[] = {
    MAICORD_RICH_STRING(MessageRichReaction, name),
    MAICORD_RICH_STRING(MessageRichAttachment, filename), MAICORD_RICH_STRING(MessageRichAttachment, title),
    MAICORD_RICH_STRING(MessageRichAttachment, description), MAICORD_RICH_STRING(MessageRichAttachment, content_type),
    MAICORD_RICH_STRING(MessageRichAttachment, url), MAICORD_RICH_STRING(MessageRichAttachment, waveform),
    MAICORD_RICH_STRING(MessageRichEmbed, title), MAICORD_RICH_STRING(MessageRichEmbed, description),
    MAICORD_RICH_STRING(MessageRichEmbed, url), MAICORD_RICH_STRING(MessageRichEmbed, author_name),
    MAICORD_RICH_STRING(MessageRichEmbed, footer_text), MAICORD_RICH_STRING(MessageRichEmbed, author_url),
    MAICORD_RICH_STRING(MessageRichEmbed, author_icon), MAICORD_RICH_STRING(MessageRichEmbed, footer_icon),
    MAICORD_RICH_STRING(MessageRichEmbed, provider_name), MAICORD_RICH_STRING(MessageRichEmbed, provider_url),
    MAICORD_RICH_MEDIA(image), MAICORD_RICH_MEDIA(thumbnail), MAICORD_RICH_MEDIA(video),
    MAICORD_RICH_STRING(MessageRichEmbedField, name), MAICORD_RICH_STRING(MessageRichEmbedField, value),
    MAICORD_RICH_STRING(MessageRichSticker, name),
    MAICORD_RICH_STRING(MessageRichComponent, label), MAICORD_RICH_STRING(MessageRichComponent, content),
    MAICORD_RICH_STRING(MessageRichComponent, custom_id), MAICORD_RICH_STRING(MessageRichComponent, url),
    MAICORD_RICH_STRING(MessageRichComponent, emoji_name)};
#undef MAICORD_RICH_MEDIA
#undef MAICORD_RICH_STRING
inline constexpr u8 kItemStringsFirst[kMessageRichSideKinds + 1] = {0, 1, 7, 29, 31, 32, sizeof(kItemStrings)};
static_assert(sizeof(MessageRichEmbed) <= 256 && sizeof(kItemStrings) == 37);

// The strings of one array item, in storage order; `item` points at an item of `kind`. Inline: its callers loop
// over the items of one kind.
__forceinline bool walk_item(u32 kind, void* item, StringVisitor visitor, void* context) noexcept {
    const u8* const end = kItemStrings + kItemStringsFirst[kind + 1];
    for (const u8* offset = kItemStrings + kItemStringsFirst[kind]; offset != end; ++offset)
        if (!visitor(context, reinterpret_cast<MessageRichString*>(static_cast<u8*>(item) + *offset)))
            return false;
    return true;
}

struct SearchResult {
    u32 order_index;
    u16 slot;
    bool found;
};

void* block_of(const MessageRichRecord& record, u32 kind) noexcept;
void set_block(MessageRichRecord* record, u32 kind, void* block) noexcept;
u32 count_of(const MessageRichRecord& record, u32 kind) noexcept;
bool walk_head_strings(MessageRichRecord* record, u32 fields, StringVisitor visitor, void* context) noexcept;
bool walk_strings(MessageRichRecord* record, u32 fields, StringVisitor visitor, void* context) noexcept;
void* fit_block(MessageRichSide* side, u32 kind, void* current, u32 count, bool* fresh) noexcept;
void reset_slot(MessageRichStore* store, MessageRichRecord* record) noexcept;
inline u32 bank_capacity(const MessageRichStore& store) noexcept {
    return store.text_capacity / 2;
}
u32 bank_base(const MessageRichStore& store) noexcept;
// The id's position in the order, searched between low and high (its lower bound lies in that bracket).
SearchResult find_record(const MessageRichStore& store, u64 message_id, u32 low, u32 high) noexcept;
inline SearchResult find_record(const MessageRichStore& store, u64 message_id) noexcept {
    return find_record(store, message_id, 0, store.count);
}
u32 free_slot(const MessageRichStore& store, u32 from, u32 skip) noexcept;
bool compact_excluding(MessageRichStore* store, u16 target_slot, bool has_target,
                       u32 replaced_fields) noexcept;
bool count_wasted(void* opaque, MessageRichString* value) noexcept;
bool erase_slot(MessageRichStore* store, u32 order_index, u16 slot) noexcept;
bool initialize_store(MessageRichStore* store, MessageRichRecord* records, StableStorage* record_storage,
                      u32 capacity, u32 record_extent, Slice<u16> order, Slice<u8> text,
                      u32 physical_capacity, bool sparse_text = false, bool keep_side = false) noexcept;
bool extend_records(MessageRichStore* store) noexcept;

} // namespace message_rich_store_detail
} // namespace maicord
