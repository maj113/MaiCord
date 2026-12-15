// p256.hpp over the platform's Conscrypt (java.security). The argument rules (scalar range, SEC1 shape and
// output capacities) are src/platform/crypto/p256_shared.inc's; this file adds the Java encodings:
//   - a key handle is a heap Key: a global reference to the Java PrivateKey or PublicKey and the 65 SEC1
//   bytes of its
//     public point;
//   - a public key is imported from its SubjectPublicKeyInfo (X509EncodedKeySpec), which Conscrypt refuses
//   for a point
//     that is not on the curve;
//   - a private key is imported from an ECPrivateKeySpec of its scalar on the curve's ECParameterSpec (from
//     AlgorithmParameters "EC" for "secp256r1", made once). Conscrypt then computes the public point, and
//     the key's PKCS#8 encoding (getEncoded) ends with it ([1] publicKey): the point is read there, and
//     export_private reads the scalar back from the same encoding. (A key parsed from PKCS#8 without the
//     point would not encode it.)
//   - ECDH is KeyAgreement "ECDH" (the raw x coordinate, big-endian), and signatures are "NONEwithECDSA" over the
//     digest, converted between DER and the API's r||s (p256_signature.hpp).
// Arrays that held a scalar, a shared secret or a private key encoding are wiped before they are let go;
// the BigInteger of an imported scalar stays on the Java heap until the collector reuses it, as do the
// copies Java's key classes make.
#include "maicord/platform/crypto/p256.hpp"
#include "maicord/platform/crypto/p256_signature.hpp"
#include "java.hpp"
#include "maicord/platform/crypto/random.hpp"
#include "maicord/core/heap.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/win32_kernel.hpp"

namespace maicord {
#include "../p256_shared.inc"
namespace {

struct Key {
    jobject key;
    u8 point[65];
};

// SubjectPublicKeyInfo {id-ecPublicKey, prime256v1}, up to the 65 point bytes of its BIT STRING.
constexpr u8 kPublicPrefix[26]{0x30, 0x59, 0x30, 0x13, 0x06, 0x07, 0x2a, 0x86, 0x48,
                               0xce, 0x3d, 0x02, 0x01, 0x06, 0x08, 0x2a, 0x86, 0x48,
                               0xce, 0x3d, 0x03, 0x01, 0x07, 0x03, 0x42, 0x00};
// The curve's ECParameterSpec (a global reference), made by the first private import.
SRWLOCK g_curve_lock = SRWLOCK_INIT;
jobject g_curve;

// In a key's own PKCS#8 encoding: what precedes the scalar, and the [1] publicKey BIT STRING header that
// precedes the 65 point bytes at its end.
constexpr u8 kScalarMark[5]{0x02, 0x01, 0x01, 0x04, 0x20};
constexpr u8 kPointMark[5]{0xa1, 0x44, 0x03, 0x42, 0x00};
constexpr u32 kEncodingCapacity = 160; // BoringSSL's encoding of a P-256 key is 138 bytes

P256Result failure() noexcept { return {0, java::kStatusException, P256Error::platform_failure}; }

const Key& held(const P256Key& key) noexcept { return *static_cast<const Key*>(key.handle); }

// The PKCS#8 encoding of a private key into `encoded`: its length, or 0. The caller wipes it.
u32 encoding(JNIEnv* env, const java::Java& java, jobject key, u8 (&encoded)[kEncodingCapacity]) noexcept {
    auto* array = static_cast<jbyteArray>(env->CallObjectMethod(key, java.key_encoded));
    const u32 bytes = jni_exception_clear(env) ? 0 : java::length(env, array);
    if (bytes > kEncodingCapacity || bytes < 70) return 0;
    env->GetByteArrayRegion(array, 0, static_cast<jsize>(bytes), reinterpret_cast<jbyte*>(encoded));
    java::wipe(env, array, bytes);
    return bytes;
}

jobject curve(JNIEnv* env, const java::Java& java) noexcept {
    AcquireSRWLockExclusive(&g_curve_lock);
    if (!g_curve) {
        jobject parameters = java::instance(env, java.algorithm_parameters, java.parameters_get, "EC");
        jstring name = parameters ? env->NewStringUTF("secp256r1") : nullptr;
        jobject named = name ? env->NewObject(java.curve_name, java.curve_name_new, name) : nullptr;
        if (named) env->CallVoidMethod(parameters, java.parameters_init, named);
        jobject made = named && !jni_exception_clear(env)
                           ? env->CallObjectMethod(parameters, java.parameters_spec, java.curve)
                           : nullptr;
        if (!jni_exception_clear(env) && made) g_curve = env->NewGlobalRef(made);
    }
    jobject spec = g_curve;
    ReleaseSRWLockExclusive(&g_curve_lock);
    return spec;
}

// The Java key of a scalar (as ECPrivateKeySpec) or of a SEC1 point (as SubjectPublicKeyInfo) through
// KeyFactory "EC", or null.
jobject decode(JNIEnv* env, const java::Java& java, const u8* value, bool private_key) noexcept {
    jobject factory = java::instance(env, java.key_factory, java.key_factory_get, "EC");
    if (!factory) return nullptr;
    jobject spec;
    jbyteArray array;
    if (private_key) {
        jobject parameters = curve(env, java);
        array = parameters ? java::new_bytes(env, {value, 32}) : nullptr;
        jobject scalar = array ? env->NewObject(java.big_integer, java.big_integer_new, 1, array) : nullptr;
        spec =
            scalar ? env->NewObject(java.private_spec, java.private_spec_new, scalar, parameters) : nullptr;
    } else {
        u8 der[sizeof(kPublicPrefix) + 65];
        copy_bytes(der, kPublicPrefix, sizeof(kPublicPrefix));
        copy_bytes(der + sizeof(kPublicPrefix), value, 65);
        array = java::new_bytes(env, {der, sizeof(der)});
        spec = array ? env->NewObject(java.x509, java.x509_new, array) : nullptr;
    }
    jobject key =
        spec ? env->CallObjectMethod(factory,
                                     private_key ? java.key_factory_private : java.key_factory_public, spec)
             : nullptr;
    const bool good = !jni_exception_clear(env) && key;
    java::wipe(env, array, private_key ? 32 : 0);
    return good ? key : nullptr;
}

P256Result import(P256Key* key, P256Kind kind, ConstSlice<u8> point, ConstSlice<u8> scalar,
                  bool private_scalar) noexcept {
    if (key->handle) return {0, 0, P256Error::invalid_input};
    if ((!private_scalar || point.count) && !public_valid(point)) return {0, 0, P256Error::invalid_key};
    if (private_scalar && (scalar.count != 32 || !scalar_valid(scalar)))
        return {0, 0, P256Error::invalid_key};
    JNIEnv* env;
    const java::Java* java = java::table(&env);
    if (!java) return {0, java::kStatusUnavailable, P256Error::platform_failure};
    java::Frame frame(env);
    jobject made = decode(env, *java, private_scalar ? scalar.data : point.data, private_scalar);
    // Only an import the library refused for this key is an invalid key.
    if (!made) return {0, java::kStatusException, P256Error::invalid_key};
    u8 derived[65];
    if (private_scalar) {
        u8 encoded[kEncodingCapacity];
        const u32 bytes = encoding(env, *java, made, encoded);
        const bool found = bytes && bytes_equal(encoded + bytes - 70, kPointMark, 5);
        if (found) copy_bytes(derived, encoded + bytes - 65, 65);
        secure_clear_bytes(encoded, sizeof(encoded));
        if (!found) return failure();
        if (point.count && !bytes_equal(derived, point.data, 65)) return {0, 0, P256Error::invalid_key};
    } else {
        copy_bytes(derived, point.data, 65);
    }
    auto* holder = static_cast<Key*>(heap_allocate(sizeof(Key)));
    if (!holder) return failure();
    holder->key = env->NewGlobalRef(made);
    copy_bytes(holder->point, derived, 65);
    *key = {holder, kind, private_scalar};
    return {};
}

P256Result export_key(const P256Key& key, Slice<u8> output, bool private_scalar) noexcept {
    const u32 needed = private_scalar ? 32 : 65;
    auto result = destination(key, output, needed);
    if (!result.ok()) return result;
    if (private_scalar && !key.has_private) return {0, 0, P256Error::private_required};
    result.bytes = needed;
    if (!private_scalar) {
        copy_bytes(output.data, held(key).point, 65);
        return result;
    }
    // A key handle exists only after an import that loaded the table (here and below).
    JNIEnv* env;
    const java::Java& java = *java::table(&env);
    java::Frame frame(env);
    u8 encoded[kEncodingCapacity];
    const u32 bytes = encoding(env, java, held(key).key, encoded);
    u32 at = 0;
    while (at + 5 + 32 <= bytes && !bytes_equal(encoded + at, kScalarMark, 5)) ++at;
    if (at + 5 + 32 <= bytes) copy_bytes(output.data, encoded + at + 5, 32);
    else result = failure();
    secure_clear_bytes(encoded, sizeof(encoded));
    return result;
}

// A NONEwithECDSA Signature started on `key` (initSign for a private key, initVerify for a public one) and
// given the digest, or null.
jobject signature(JNIEnv* env, const java::Java& java, jobject key, bool sign,
                  ConstSlice<u8> digest) noexcept {
    jobject signer = java::instance(env, java.signature, java.signature_get, "NONEwithECDSA");
    jbyteArray bytes = signer ? java::new_bytes(env, digest) : nullptr;
    if (!bytes) return nullptr;
    env->CallVoidMethod(signer, sign ? java.signature_sign_init : java.signature_verify_init, key);
    if (!jni_exception_clear(env)) env->CallVoidMethod(signer, java.signature_update, bytes);
    return jni_exception_clear(env) ? nullptr : signer;
}

} // namespace

void p256_release(P256Key* key) noexcept {
    if (key->handle) {
        jni_env()->DeleteGlobalRef(held(*key).key);
        heap_free(key->handle);
    }
    reset_value(key);
}

P256Result p256_ecdh(const P256Key& key, const P256Key& peer, Slice<u8> output) noexcept {
    auto result = ecdh_arguments(key, peer, output);
    if (!result.ok()) return result;
    JNIEnv* env;
    const java::Java& java = *java::table(&env);
    java::Frame frame(env);
    jobject agreement = java::instance(env, java.agreement, java.agreement_get, "ECDH");
    jbyteArray shared = agreement ? env->NewByteArray(32) : nullptr;
    jint written = 0;
    if (shared) {
        env->CallVoidMethod(agreement, java.agreement_init, held(key).key);
        if (!jni_exception_clear(env))
            env->CallObjectMethod(agreement, java.agreement_phase, held(peer).key, kJniTrue);
        if (!jni_exception_clear(env))
            written = env->CallIntMethod(agreement, java.agreement_secret, shared, 0);
    }
    if (jni_exception_clear(env) || written != 32) {
        result = failure();
    } else {
        env->GetByteArrayRegion(shared, 0, 32, reinterpret_cast<jbyte*>(output.data));
        result.bytes = 32;
    }
    java::wipe(env, shared, 32);
    return result;
}

P256Result p256_sign_digest(const P256Key& key, ConstSlice<u8> digest,
                            Slice<u8> signature_output) noexcept {
    auto result = sign_arguments(key, digest, signature_output);
    if (!result.ok()) return result;
    JNIEnv* env;
    const java::Java& java = *java::table(&env);
    java::Frame frame(env);
    jobject signer = signature(env, java, held(key).key, true, digest);
    auto* der =
        signer ? static_cast<jbyteArray>(env->CallObjectMethod(signer, java.signature_sign)) : nullptr;
    const u32 der_bytes = jni_exception_clear(env) ? 0 : java::length(env, der);
    u8 encoded[kP256DerSignatureMaximum];
    if (!der_bytes || der_bytes > sizeof(encoded)) return failure();
    env->GetByteArrayRegion(der, 0, static_cast<jsize>(der_bytes), reinterpret_cast<jbyte*>(encoded));
    if (!p256_signature_from_der({encoded, der_bytes}, signature_output).ok()) return failure();
    result.bytes = 64;
    return result;
}

P256Result p256_verify_digest(const P256Key& key, ConstSlice<u8> digest,
                              ConstSlice<u8> signature_input) noexcept {
    if (!key.handle) return {0, 0, P256Error::not_initialized};
    if (key.kind != P256Kind::ecdsa) return {0, 0, P256Error::wrong_kind};
    if (digest.count != 32 || signature_input.count != 64) return {0, 0, P256Error::invalid_input};
    u8 der[kP256DerSignatureMaximum];
    // A zero r or s has no DER form: it cannot verify.
    const u32 der_bytes = p256_signature_to_der(signature_input, {der, sizeof(der)}).bytes;
    if (!der_bytes) return {0, 0, P256Error::invalid_signature};
    JNIEnv* env;
    const java::Java& java = *java::table(&env);
    java::Frame frame(env);
    // A private key verifies through its public half.
    jobject public_key = key.has_private ? decode(env, java, held(key).point, false) : held(key).key;
    jobject checker = public_key ? signature(env, java, public_key, false, digest) : nullptr;
    jbyteArray bytes = checker ? java::new_bytes(env, {der, der_bytes}) : nullptr;
    const jboolean verified =
        bytes ? env->CallBooleanMethod(checker, java.signature_verify, bytes) : kJniFalse;
    if (jni_exception_clear(env) || !bytes) return failure();
    // A signature that does not verify (a bad value, r or s out of range, another digest) is false.
    return verified ? P256Result{} : P256Result{0, 0, P256Error::invalid_signature};
}

} // namespace maicord
