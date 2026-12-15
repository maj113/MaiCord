#pragma once

#include "maicord/core/json_scan.hpp"

namespace maicord {

// `none` is first, so an absent member (a JsonValue{}) is never an object, array or scalar.
enum class JsonValueKind : u8 { none, object, array, string, number, boolean, null_value };

struct JsonString {
    Utf8View encoded;
    u32 source_offset;
    // Exact for strings the reader produced (member names and json_value_as_string); the comparison and decode
    // functions below never rely on it, but member-name lists skip the escape-aware comparison for a plain name.
    bool has_escapes;
};

struct JsonValue {
    Utf8View source;
    u32 source_offset;
    JsonValueKind kind;
    // Set only by the reader, after the value's complete source passed RFC
    // 8259/UTF-8 validation. Visits of a validated value skip re-validating
    // its contents; any other value is validated in full. A value-initialised
    // JsonValue ({}) is not validated; a default-initialised one holds nothing.
    bool validated;
};

enum class JsonReadError : u8 {
    none,
    invalid_input,
    structural_index_mismatch,
    expected_root_object,
    expected_root_array,
    expected_member_name,
    expected_colon,
    expected_value,
    expected_comma_or_end,
    invalid_string,
    invalid_escape,
    invalid_unicode_escape,
    invalid_utf8,
    invalid_number,
    invalid_literal,
    depth_limit,
    trailing_data,
    visitor_rejected,
};

struct JsonReadResult {
    // The count of members visited when ok, else the offset of the error: 8 bytes, so a result returns in a
    // register.
    union {
        u32 member_count;
        u32 error_offset;
    };
    JsonReadError error;

    constexpr bool ok() const noexcept { return error == JsonReadError::none; }
};

enum class JsonStringDecodeError : u8 { none, invalid_input, invalid_string, output_too_small };

using JsonStringDecodeResult = ByteResult<JsonStringDecodeError>;

using JsonMemberVisitor = bool (*)(void* context, JsonString name, JsonValue value) noexcept;
using JsonArrayVisitor = bool (*)(void* context, u32 index, JsonValue value) noexcept;

// The table of bracket ends of a structural index, one entry for each structural. The entry of an opening
// bracket is the position of its closing bracket in the index. The entry of a closing bracket is a count that
// is not below the nesting levels of its container (1 for a container that holds no other). The other entries
// have no meaning. With the table a visit of a validated value steps over a nested container in one step,
// where it otherwise reads every structural inside. Results are the same with and without it.

// Validates one complete RFC 8259 object and visits each root member without
// allocating a DOM. The structural index must come from the same input.
// `ends` is null or room for the table of bracket ends: the visit writes the entries of each value before the
// visitor sees that value, so the visitor can give the table to visits of it (JsonIndexedDocument::ends).
JsonReadResult json_visit_root_object(const Utf8View& input, const ConstSlice<u32>& structurals,
                                      u32 maximum_depth, JsonMemberVisitor visitor, void* context,
                                      u32* ends = nullptr) noexcept;
JsonReadResult json_visit_root_array(const Utf8View& input, const ConstSlice<u32>& structurals,
                                     u32 maximum_depth, JsonArrayVisitor visitor, void* context,
                                     u32* ends = nullptr) noexcept;
// json_visit_root_* over value.source with an index of exactly that source. `ends` is null or the table of
// bracket ends of that index, for a validated value.
JsonReadResult json_visit_value_object(const JsonValue& value, const ConstSlice<u32>& structurals,
                                       u32 maximum_depth, JsonMemberVisitor visitor, void* context,
                                       const u32* ends = nullptr) noexcept;
JsonReadResult json_visit_value_array(const JsonValue& value, const ConstSlice<u32>& structurals,
                                      u32 maximum_depth, JsonArrayVisitor visitor, void* context) noexcept;

// Room for the table of bracket ends behind an index of `count` entries in `scratch`: null when it does not fit.
inline u32* json_ends_room(const Slice<u32>& scratch, u32 count) noexcept {
    return scratch.count - count >= count ? scratch.data + count : nullptr;
}
// Writes the table of bracket ends of `structurals`, the exact index of valid JSON `input`, to `ends` (an entry for
// each structural). The level counts are exact. False for brackets nested deeper than 128 levels: the table is then
// not usable.
bool json_index_ends(const Utf8View& input, const ConstSlice<u32>& structurals, u32* ends) noexcept;

// Nested visitors borrow the immutable index of the complete document. They do
// not rescan, copy/rebase offsets, allocate, or overwrite an active parent's index.
// The index must come from a scan of exactly `input`. `hint` only speeds up the search for a value's
// first structural; any value is valid and visits keep it current.
struct JsonIndexedDocument {
    Utf8View input;
    ConstSlice<u32> structurals;
    mutable u32 hint;
    // Null, or the table of bracket ends of exactly `structurals`. Visits use it for validated values only.
    const u32* ends;
};
JsonReadResult json_visit_indexed_object(const JsonIndexedDocument& document, const JsonValue& value,
    u32 maximum_depth, JsonMemberVisitor visitor, void* context) noexcept;
JsonReadResult json_visit_indexed_array(const JsonIndexedDocument& document, const JsonValue& value,
    u32 maximum_depth, JsonArrayVisitor visitor, void* context) noexcept;

bool json_string_equals_ascii_bytes(const char* encoded, u32 encoded_bytes, const char* ascii,
                                    u32 ascii_bytes) noexcept;
// Decodes escapes in value (has_escapes is only a hint). The inline forwarder
// passes scalars so field-name chains do not copy both views to the stack.
inline bool json_string_equals_ascii(const JsonString& value, const Utf8View& ascii) noexcept {
    return json_string_equals_ascii_bytes(value.encoded.data, value.encoded.bytes, ascii.data, ascii.bytes);
}
// The same comparison for long field-name chains: a name whose first byte
// differs is rejected without a call.
inline bool json_name_is(const JsonString& name, const Utf8View& ascii) noexcept {
    if (name.encoded.data && name.encoded.bytes && ascii.bytes && name.encoded.data[0] != ascii.data[0] &&
        name.encoded.data[0] != '\\')
        return false;
    return json_string_equals_ascii_bytes(name.encoded.data, name.encoded.bytes, ascii.data, ascii.bytes);
}
bool json_string_equals_utf8(const JsonString& value, const Utf8View& text) noexcept;
bool json_string_to_u64(const JsonString& value, u64* output) noexcept;
// Reports the complete decoded byte count without touching output on error or
// insufficient capacity. A null, zero-sized output is a valid size query.
JsonStringDecodeResult json_string_decode_utf8(const JsonString& value, const Slice<char>& output) noexcept;
bool json_value_as_string(const JsonValue& value, JsonString* output) noexcept;
// A string value without escapes: `output` is its text as it stands in the source. False for any other value.
bool json_value_as_plain_string(const JsonValue& value, Utf8View* output) noexcept;
// A number as digits and a power of ten: value = (negative ? -mantissa : mantissa) * 10^exponent. The mantissa has every
// digit of the literal; the exponent counts the fraction digits in and holds the written exponent within +-exponent_limit.
// The reader has checked the number grammar. The caller applies its own range and the scaling.
struct JsonDecimal {
    double mantissa;
    i32 exponent;
    bool negative;
};
bool json_value_to_decimal(const JsonValue& value, i32 exponent_limit, JsonDecimal* output) noexcept;
bool json_value_to_u64(const JsonValue& value, u64* output) noexcept;
// The same for a number that fits 32 bits; `output` stays untouched on failure.
bool json_value_to_u32(const JsonValue& value, u32* output) noexcept;
bool json_value_to_bool(const JsonValue& value, bool* output) noexcept;

} // namespace maicord
