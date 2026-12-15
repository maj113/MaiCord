// remote_auth_crypto_fingerprint, the same over the system OpenSSL and over Android's Conscrypt (src/platform/crypto/
// android/remote_auth_crypto.cpp): included inside namespace maicord by both, after remote_auth_crypto_export_spki.

// The one caller gives a 32-byte array.
RemoteAuthCryptoResult remote_auth_crypto_fingerprint(const RemoteAuthCrypto& crypto, Slice<u8> digest) noexcept {
    u8 spki[kRemoteAuthPublicSpkiMaximumBytes];
    const RemoteAuthCryptoResult exported =
        remote_auth_crypto_export_spki(crypto, Slice<u8>{spki, static_cast<u32>(sizeof(spki))});
    if (!exported.ok()) return exported;
    HashStream hash = nullptr;
    i32 status = hash_stream_begin(&hash, HashAlgorithm::sha256);
    if (status >= 0) status = hash_stream_update(hash, spki, exported.bytes);
    if (status >= 0) status = hash_stream_finish(hash, digest.data, kRemoteAuthSha256Bytes);
    hash_stream_destroy(hash);
    return status >= 0 ? result(RemoteAuthCryptoError::none, kRemoteAuthSha256Bytes)
                       : result(RemoteAuthCryptoError::platform_failure, 0, status);
}
