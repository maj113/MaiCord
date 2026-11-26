#pragma once

#include "json_field_lists.hpp"
#include "maicord/core/json_reader.hpp"
#include "maicord/protocol/encoding/json_ids.hpp"

namespace maicord::protocol_detail {

// A member that exists and is not null.
inline bool filled(JsonValue v) noexcept {
    return v.source.data && v.kind != JsonValueKind::null_value;
}

// Fills a FieldSet from an object in one pass; a repeated named member fails.
// An absent or null object leaves every field empty (no source text).
__declspec(noinline) inline bool object_list(const JsonIndexedDocument& doc, const JsonValue& value, FieldValue* out,
                                             const u8* table) noexcept {
    if (!filled(value)) {
        for (u32 i = 0; i < table[0]; ++i)
            out[i] = FieldValue{};
        return true;
    }
    return fields_table(doc, value, 64, out, table);
}
template <MemberName... Names>
__forceinline bool object(const JsonIndexedDocument& doc, const JsonValue& value, FieldSet<Names...>& set) noexcept {
    return object_list(doc, value, set.fields, NameTable<Names...>::data.bytes);
}
// An integer sent as a JSON number or as a snowflake string; absent or null is 0.
__declspec(noinline) inline bool number(const JsonValue& v, u64* n) noexcept {
    *n = 0;
    if (!filled(v))
        return true;
    return v.kind == JsonValueKind::string ? json_value_to_snowflake(v, n) : json_value_to_u64(v, n);
}

} // namespace maicord::protocol_detail
