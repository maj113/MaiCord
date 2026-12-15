#pragma once

#include "maicord/protocol/encoding/writer.hpp"
#include "maicord/core/utf.hpp"

namespace maicord::protocol_detail {

struct EncodedString {
    Utf8View source;
    u32 bytes;
};

bool measure_json_string(const Utf8View& source, u32* encoded_bytes) noexcept;
void write_json_string(u8* output, const Utf8View& source) noexcept;
bool encoded_string(const Utf8View& source, bool require_nonempty, EncodedString* output) noexcept;
bool encoded_string(const Utf8View& source, u32 maximum_bytes, EncodedString* output) noexcept;
// True when the reason percent-encodes within the audit-reason bounds (the encoding is discarded).
bool audit_reason_encodes(const Utf8View& reason) noexcept;
} // namespace maicord::protocol_detail
