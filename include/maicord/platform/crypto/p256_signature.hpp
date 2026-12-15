#pragma once
#include "maicord/core/memory.hpp"
#include "maicord/core/slice.hpp"

namespace maicord {
constexpr u32 kP256DerSignatureMaximum = 72;
enum class SignatureEncodingError : u8 { none, malformed };
using SignatureEncodingResult = ByteResult<SignatureEncodingError>;

// The two ECDSA signature encodings: the 64-byte IEEE P1363 r||s of p256.hpp, and the DER ECDSA-Sig-Value that MLS
// carries and that OpenSSL and Conscrypt sign and verify. DER is strict: a SEQUENCE of two minimally encoded positive,
// nonzero integers, each at most 256 bits. This validates encoding, not signature arithmetic. The DER output holds
// kP256DerSignatureMaximum bytes. All failures preserve output; success preserves excess capacity. Input/output overlap
// is supported. Signature framing runs once per signature: compiled for size.
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
__declspec(noinline) inline SignatureEncodingResult p256_signature_to_der(ConstSlice<u8> raw, Slice<u8> der) noexcept {
    u8 staged[kP256DerSignatureMaximum]{0x30};
    u32 cursor = 2;
    for (u32 part = 0; part != 2; ++part) {
        const u8* value = raw.data + part * 32;
        u32 first = 0;
        while (first != 32 && !value[first]) ++first;
        if (first == 32) return {0, SignatureEncodingError::malformed};
        const bool padding = (value[first] & 0x80) != 0;
        staged[cursor++] = 2;
        staged[cursor++] = static_cast<u8>(32 - first + padding);
        if (padding) staged[cursor++] = 0;
        copy_bytes(staged + cursor, value + first, 32 - first);
        cursor += 32 - first;
    }
    staged[1] = static_cast<u8>(cursor - 2);
    copy_bytes(der.data, staged, cursor);
    return {cursor, SignatureEncodingError::none};
}
__declspec(noinline) inline SignatureEncodingResult p256_signature_from_der(ConstSlice<u8> der, Slice<u8> raw) noexcept {
    if (der.count < 8 || der.count > kP256DerSignatureMaximum || der.data[0] != 0x30 ||
        der.data[1] != der.count - 2)
        return {0, SignatureEncodingError::malformed};
    u8 staged[64]{};
    u32 cursor = 2;
    for (u32 part = 0; part != 2; ++part) {
        if (der.count - cursor < 2 || der.data[cursor++] != 2)
            return {0, SignatureEncodingError::malformed};
        u32 count = der.data[cursor++];
        if (!count || count > 33 || count > der.count - cursor || (der.data[cursor] & 0x80))
            return {0, SignatureEncodingError::malformed};
        if (!der.data[cursor]) {
            if (count == 1 || !(der.data[cursor + 1] & 0x80)) return {0, SignatureEncodingError::malformed};
            ++cursor;
            --count;
        }
        if (count > 32) return {0, SignatureEncodingError::malformed};
        copy_bytes(staged + part * 32 + 32 - count, der.data + cursor, count);
        cursor += count;
    }
    if (cursor != der.count) return {0, SignatureEncodingError::malformed};
    copy_bytes(raw.data, staged, 64);
    return {64, SignatureEncodingError::none};
}
#pragma clang attribute pop
} // namespace maicord
