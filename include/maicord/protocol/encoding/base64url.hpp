#pragma once

#include "maicord/protocol/encoding/base64.hpp"

namespace maicord {

// RFC 4648 section 5, URL alphabet. Decode accepts canonical padded or
// unpadded input; encode always emits the WebAuthn/JOSE unpadded form. Both
// operations validate and size the complete transaction before touching the
// destination. A null, zero-sized destination is therefore a size query.
Base64Result base64url_decode(const Utf8View& input, const Slice<u8>& output) noexcept;
Base64Result base64url_encode(const ConstSlice<u8>& input, const Slice<char>& output) noexcept;

} // namespace maicord
