// remote_auth_crypto.hpp over the system OpenSSL: `rsa_key` is an EVP_PKEY (RSA-2048, e = 65537). i2d_PUBKEY writes
// the SubjectPublicKeyInfo with rsaEncryption and a NULL parameter directly, where the Windows file builds it from the
// CNG blob.
#include "maicord/platform/crypto/remote_auth_crypto.hpp"
#include "maicord/platform/crypto/hash_stream.hpp"
#include "openssl.hpp"
#include "maicord/core/memory.hpp"

namespace maicord {
namespace {

RemoteAuthCryptoResult result(RemoteAuthCryptoError error, u32 bytes = 0, i32 status = 0) noexcept {
    return RemoteAuthCryptoResult{bytes, status, error};
}

RemoteAuthCryptoResult failure(const openssl::Crypto& library) noexcept {
    return result(RemoteAuthCryptoError::platform_failure, 0, openssl::error_status(library));
}

} // namespace

// The one caller (remote_auth_handshake_initialize) refuses a handshake whose crypto is already set.
RemoteAuthCryptoResult remote_auth_crypto_initialize(RemoteAuthCrypto* crypto) noexcept {
    u32 reason = 0;
    const openssl::Crypto* library = openssl::crypto(&reason);
    if (!library)
        return result(RemoteAuthCryptoError::platform_failure, 0, openssl::library_status(reason));
    void* context = library->EVP_PKEY_CTX_new_from_name(nullptr, "RSA", nullptr);
    void* key = nullptr;
    const bool good = context && library->EVP_PKEY_keygen_init(context) == 1 &&
                      library->EVP_PKEY_CTX_set_rsa_keygen_bits(context, 2048) == 1 &&
                      library->EVP_PKEY_generate(context, &key) == 1 && key;
    const auto outcome = good ? result(RemoteAuthCryptoError::none) : failure(*library);
    if (context)
        library->EVP_PKEY_CTX_free(context);
    if (good)
        crypto->rsa_key = key;
    return outcome;
}

// A key exists only after an initialize that loaded the library.
void remote_auth_crypto_release(RemoteAuthCrypto* crypto) noexcept {
    if (crypto->rsa_key)
        openssl::crypto()->EVP_PKEY_free(crypto->rsa_key);
    secure_clear_bytes(crypto, sizeof(*crypto));
}

// The callers give a local array (or, in a test, an empty size query), after a successful
// remote_auth_crypto_initialize: the library is loaded. The SPKI holds the public key only.
RemoteAuthCryptoResult remote_auth_crypto_export_spki(const RemoteAuthCrypto& crypto, Slice<u8> output) noexcept {
    const openssl::Crypto& library = *openssl::crypto();
    const int required = library.i2d_PUBKEY(crypto.rsa_key, nullptr);
    if (required <= 0)
        return failure(library);
    if (static_cast<u32>(required) > output.count)
        return result(RemoteAuthCryptoError::output_too_small, static_cast<u32>(required));
    u8* cursor = output.data;
    if (library.i2d_PUBKEY(crypto.rsa_key, &cursor) != required)
        return result(RemoteAuthCryptoError::invalid_key_blob);
    return result(RemoteAuthCryptoError::none, static_cast<u32>(required));
}

// The one caller gives a 32-byte array.
RemoteAuthCryptoResult remote_auth_crypto_fingerprint(const RemoteAuthCrypto& crypto, Slice<u8> digest) noexcept {
    u8 spki[kRemoteAuthPublicSpkiMaximumBytes];
    const RemoteAuthCryptoResult exported =
        remote_auth_crypto_export_spki(crypto, Slice<u8>{spki, static_cast<u32>(sizeof(spki))});
    if (!exported.ok())
        return exported;
    HashStream hash = nullptr;
    i32 status = hash_stream_begin(&hash, HashAlgorithm::sha256);
    if (status >= 0)
        status = hash_stream_update(hash, spki, exported.bytes);
    if (status >= 0)
        status = hash_stream_finish(hash, digest.data, kRemoteAuthSha256Bytes);
    hash_stream_destroy(hash);
    return status >= 0 ? result(RemoteAuthCryptoError::none, kRemoteAuthSha256Bytes)
                       : result(RemoteAuthCryptoError::platform_failure, 0, status);
}

// The handshake gives its own arrays. The ciphertext size comes from a Remote Auth packet.
RemoteAuthCryptoResult remote_auth_crypto_decrypt(const RemoteAuthCrypto& crypto, ConstSlice<u8> ciphertext,
                                                  Slice<u8> plaintext) noexcept {
    if (ciphertext.count != 256)
        return result(RemoteAuthCryptoError::invalid_input);
    const openssl::Crypto* library = openssl::crypto();
    // OAEP-SHA-256 with MGF1-SHA-256 and no label. The plaintext of an RSA-2048 block is at most 190 bytes.
    u8 decrypted[256];
    usize written = sizeof(decrypted);
    void* context = library->EVP_PKEY_CTX_new(crypto.rsa_key, nullptr);
    const bool good = context && library->EVP_PKEY_decrypt_init(context) == 1 &&
                      library->EVP_PKEY_CTX_set_rsa_padding(context, openssl::kRsaOaepPadding) > 0 &&
                      library->EVP_PKEY_CTX_set_rsa_oaep_md(context, library->EVP_sha256()) > 0 &&
                      library->EVP_PKEY_CTX_set_rsa_mgf1_md(context, library->EVP_sha256()) > 0 &&
                      library->EVP_PKEY_decrypt(context, decrypted, &written, ciphertext.data, ciphertext.count) == 1;
    RemoteAuthCryptoResult outcome;
    if (!good) {
        outcome = failure(*library);
        secure_clear_bytes(plaintext.data, plaintext.count);
    } else if (written > plaintext.count) {
        outcome = result(RemoteAuthCryptoError::output_too_small, static_cast<u32>(written));
    } else {
        copy_bytes(plaintext.data, decrypted, static_cast<u32>(written));
        outcome = result(RemoteAuthCryptoError::none, static_cast<u32>(written));
    }
    if (context)
        library->EVP_PKEY_CTX_free(context);
    secure_clear_bytes(decrypted, sizeof(decrypted));
    return outcome;
}

} // namespace maicord
