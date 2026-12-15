// remote_auth_crypto.hpp over the platform's Conscrypt: `rsa_key` is a global reference to a
// java.security.KeyPair (RSA-2048, e = 65537, from KeyPairGenerator). The public key's getEncoded is the
// SubjectPublicKeyInfo with rsaEncryption and a NULL parameter. Decryption is Cipher "RSA/ECB/OAEPPadding"
// with SHA-256 for both the digest and MGF1, named in an OAEPParameterSpec (the algorithm name alone would
// leave the MGF1 digest to the provider).
#include "maicord/platform/crypto/remote_auth_crypto.hpp"
#include "maicord/platform/crypto/hash_stream.hpp"
#include "java.hpp"
#include "maicord/core/memory.hpp"

namespace maicord {
namespace {

RemoteAuthCryptoResult result(RemoteAuthCryptoError error, u32 bytes = 0, i32 status = 0) noexcept {
    return RemoteAuthCryptoResult{bytes, status, error};
}

RemoteAuthCryptoResult failure() noexcept {
    return result(RemoteAuthCryptoError::platform_failure, 0, java::kStatusException);
}

} // namespace

// The one caller (remote_auth_handshake_initialize) refuses a handshake whose crypto is already set.
RemoteAuthCryptoResult remote_auth_crypto_initialize(RemoteAuthCrypto* crypto) noexcept {
    JNIEnv* env;
    const java::Java* java = java::table(&env);
    if (!java) return result(RemoteAuthCryptoError::platform_failure, 0, java::kStatusUnavailable);
    java::Frame frame(env);
    jobject generator = java::instance(env, java->pair_generator, java->pair_generator_get, "RSA");
    if (!generator) return failure();
    env->CallVoidMethod(generator, java->pair_generator_size, 2048);
    jobject pair =
        jni_exception_clear(env) ? nullptr : env->CallObjectMethod(generator, java->pair_generator_make);
    if (jni_exception_clear(env) || !pair) return failure();
    crypto->rsa_key = env->NewGlobalRef(pair);
    return result(RemoteAuthCryptoError::none);
}

// A key exists only after an initialize that loaded the table.
void remote_auth_crypto_release(RemoteAuthCrypto* crypto) noexcept {
    if (crypto->rsa_key) jni_env()->DeleteGlobalRef(static_cast<jobject>(crypto->rsa_key));
    secure_clear_bytes(crypto, sizeof(*crypto));
}

// The callers give a local array (or, in a test, an empty size query), after a successful
// remote_auth_crypto_initialize: the table is loaded.
RemoteAuthCryptoResult remote_auth_crypto_export_spki(const RemoteAuthCrypto& crypto,
                                                      Slice<u8> output) noexcept {
    JNIEnv* env;
    const java::Java& java = *java::table(&env);
    java::Frame frame(env);
    jobject key = env->CallObjectMethod(static_cast<jobject>(crypto.rsa_key), java.pair_public);
    auto* encoded =
        jni_exception_clear(env) ? nullptr : static_cast<jbyteArray>(env->CallObjectMethod(key, java.key_encoded));
    const u32 required = jni_exception_clear(env) ? 0 : java::length(env, encoded);
    if (!required) return failure();
    if (required > output.count) return result(RemoteAuthCryptoError::output_too_small, required);
    env->GetByteArrayRegion(encoded, 0, static_cast<jsize>(required),
                            reinterpret_cast<jbyte*>(output.data));
    return result(RemoteAuthCryptoError::none, required);
}

#include "../openssl/remote_auth_fingerprint.inc"

// The handshake gives its own arrays. The ciphertext size comes from a Remote Auth packet. The plaintext
// (the user's token) is wiped from the Java array it arrives in.
RemoteAuthCryptoResult remote_auth_crypto_decrypt(const RemoteAuthCrypto& crypto, ConstSlice<u8> ciphertext,
                                                  Slice<u8> plaintext) noexcept {
    if (ciphertext.count != 256) return result(RemoteAuthCryptoError::invalid_input);
    JNIEnv* env;
    const java::Java& java = *java::table(&env);
    java::Frame frame(env);
    jobject key = env->CallObjectMethod(static_cast<jobject>(crypto.rsa_key), java.pair_private);
    jobject cipher = jni_exception_clear(env)
                         ? nullptr
                         : java::instance(env, java.cipher, java.cipher_get, "RSA/ECB/OAEPPadding");
    jstring digest = cipher ? env->NewStringUTF("SHA-256") : nullptr;
    jstring mask = digest ? env->NewStringUTF("MGF1") : nullptr;
    jobject spec = mask ? env->NewObject(java.oaep, java.oaep_new, digest, mask, java.mgf1_sha256,
                                         java.psource_default)
                        : nullptr;
    jbyteArray input = spec ? java::new_bytes(env, ciphertext) : nullptr;
    if (input)
        env->CallVoidMethod(cipher, java.cipher_init_with, 2 /* Cipher.DECRYPT_MODE */, key, spec);
    auto* output = !input || jni_exception_clear(env)
                       ? nullptr
                       : static_cast<jbyteArray>(env->CallObjectMethod(cipher, java.cipher_final, input));
    const u32 written = jni_exception_clear(env) ? 0 : java::length(env, output);
    RemoteAuthCryptoResult outcome = result(RemoteAuthCryptoError::none, written);
    if (!output) {
        outcome = failure();
        secure_clear_bytes(plaintext.data, plaintext.count);
    } else if (written > plaintext.count) {
        outcome = result(RemoteAuthCryptoError::output_too_small, written);
    } else {
        env->GetByteArrayRegion(output, 0, static_cast<jsize>(written),
                                reinterpret_cast<jbyte*>(plaintext.data));
    }
    java::wipe(env, output, written);
    return outcome;
}

} // namespace maicord
