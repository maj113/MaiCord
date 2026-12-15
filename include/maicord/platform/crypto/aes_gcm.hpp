#pragma once

#include "maicord/platform/crypto/aead.hpp"
#include "maicord/platform/crypto/secure_buffer.hpp"

namespace maicord {

inline constexpr u32 kAesGcmNonceBytes = 12;
inline constexpr u32 kAesGcmTagBytes = 16;

// AES-GCM on AES-NI and PCLMULQDQ: the voice transport (AES-256), HPKE and the
// MLS welcome (AES-128) with a 128-bit tag, and DAVE frames (AES-128) with a
// 64-bit tag. Zero-initialize, do not copy, and release explicitly. A single
// worker uses the key and serializes operations/release. One secure allocation
// holds the GHASH subkey powers and the AES round keys; a live key has
// storage.data set. Packets do not allocate or expand keys.
struct AesGcmKey {
    SecureBuffer storage;
};

// The bytes of a key's storage for a 16- or 32-byte secret: H^1..H^8 with their Karatsuba operands, then the
// round keys (11 for AES-128, 15 for AES-256).
constexpr u32 aes_gcm_key_bytes(u32 secret_bytes) noexcept { return 8 * 32 + (secret_bytes / 4 + 7) * 16; }

// Accepts exactly 16 or 32 key bytes. A live destination is rejected unchanged.
AeadResult aes_gcm_initialize(AesGcmKey* key, ConstSlice<u8> secret) noexcept;
void aes_gcm_release(AesGcmKey* key) noexcept;
// The same key in the caller's secure storage of at least aes_gcm_key_bytes(secret.count) bytes, at any alignment,
// with no allocation: key->storage views it. The caller erases that storage in place of aes_gcm_release, which a key
// made here never takes.
AeadResult aes_gcm_initialize_in(AesGcmKey* key, Slice<u8> storage, ConstSlice<u8> secret) noexcept;

// Fixed 96-bit nonce and a detached tag of exactly 16 or 8 bytes (DAVE). The
// caller fixes the tag length, so a peer cannot negotiate a shorter tag. The
// caller must guarantee nonce uniqueness for each encryption key, including
// across reconnects/counter wrap. In-place payload operation is supported; the
// caller passes no other overlap: no argument overlaps the key object or its
// storage, and writes do not overlap the payload, nonce, AAD or tag. Only the
// input-length prefix of output is used, so a trailing packet tag is allowed.
// The calls do not check the nonce, tag or output sizes: the caller gives a
// 12-byte nonce, an 8- or 16-byte tag and an output at least as long as the
// input. Decryption verifies the complete tag before it produces any
// plaintext. A failed authentication erases the attempted output prefix,
// returns zero bytes and must never be interpreted as authenticated plaintext.
AeadResult aes_gcm_encrypt(const AesGcmKey& key, ConstSlice<u8> nonce, ConstSlice<u8> aad,
                           ConstSlice<u8> plaintext, Slice<u8> ciphertext, Slice<u8> tag) noexcept;
AeadResult aes_gcm_decrypt(const AesGcmKey& key, ConstSlice<u8> nonce, ConstSlice<u8> aad,
                           ConstSlice<u8> ciphertext, ConstSlice<u8> tag, Slice<u8> plaintext) noexcept;

} // namespace maicord
