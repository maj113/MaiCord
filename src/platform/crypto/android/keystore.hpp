#pragma once

#include "maicord/core/base.hpp"

// The Android Keystore half of the user-bound secrets (src/platform/crypto/linux/secure_buffer.cpp): the
// 32-byte master key is kept in the key file sealed with AES-256-GCM under the app's Keystore key
// "maicord-master-key", which never leaves the Keystore (on a phone, its TEE). Sealed layout: the 12-byte
// IV the Keystore chose, the encrypted key, the 16-byte tag. A failure gives a status in *native_error
// (diagnostics only).

namespace maicord {

inline constexpr u32 kKeystoreSealedBytes = 12 + 32 + 16;

// Seals `key`; creates the Keystore key on its first use.
bool keystore_seal(const u8 (&key)[32], u8 (&sealed)[kKeystoreSealedBytes], u32* native_error) noexcept;
// Opens a sealed key; fails when the Keystore key is gone (the app's data was restored without it) or the
// bytes were changed.
bool keystore_open(const u8* sealed, u8 (&key)[32], u32* native_error) noexcept;

} // namespace maicord
