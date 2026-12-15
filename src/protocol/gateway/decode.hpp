#pragma once

#include "maicord/protocol/gateway/events.hpp"

namespace maicord::protocol_detail {

inline GatewayEventDecodeResult decode_failure(GatewayEventDecodeError error, u32 offset = 0,
                                               JsonScanError scan_error = JsonScanError::none,
                                               JsonReadError read_error = JsonReadError::none) noexcept {
    return GatewayEventDecodeResult{offset, error, scan_error, read_error};
}

// A rejected read: the error its visitor recorded, else `fallback`.
inline GatewayEventDecodeResult read_failure(
    GatewayEventDecodeError visitor_error, const JsonReadResult& read,
    GatewayEventDecodeError fallback = GatewayEventDecodeError::invalid_json) noexcept {
    return decode_failure(visitor_error != GatewayEventDecodeError::none ? visitor_error : fallback,
                          read.error_offset, JsonScanError::none, read.error);
}

// Visit a nested object/array of an indexed document (no rescan). A rejected read reports offsets
// relative to `value`, the visitor's error else invalid_json, and the rejected member's schema key.
GatewayEventDecodeResult read_object(const JsonValue& value, const JsonIndexedDocument& document,
                                     u32 maximum_depth, JsonMemberVisitor visitor, void* context,
                                     GatewayEventDecodeError* schema_error) noexcept;
GatewayEventDecodeResult read_array(const JsonValue& value, const JsonIndexedDocument& document,
                                    u32 maximum_depth, JsonArrayVisitor visitor, void* context,
                                    GatewayEventDecodeError* schema_error) noexcept;

template <typename Seen>
inline bool mark_seen(Seen* seen, u64 bit, GatewayEventDecodeError* error) noexcept {
    if ((*seen & bit) != 0) {
        *error = GatewayEventDecodeError::duplicate_field;
        return false;
    }
    *seen |= static_cast<Seen>(bit);
    return true;
}

template <typename Seen>
inline bool accept_member(Seen* seen, u64 bit, bool valid, GatewayEventDecodeError* error,
                          GatewayEventDecodeError invalid = GatewayEventDecodeError::invalid_data) noexcept {
    if (!mark_seen(seen, bit, error)) return false;
    if (!valid) {
        *error = invalid;
        return false;
    }
    return true;
}

// A reaction emoji object: "id" (null for a unicode emoji), "name" (null for a deleted custom emoji) and "animated",
// each at most once.
struct EmojiContext {
    u64 id;
    JsonString name;
    GatewayEventDecodeError error;
    u32 seen;
    bool name_null;
    bool animated;
};
constexpr u32 emoji_seen_id = 1, emoji_seen_name = 2, emoji_seen_animated = 4;
bool visit_emoji(void* opaque, JsonString name, JsonValue value) noexcept;

} // namespace maicord::protocol_detail
