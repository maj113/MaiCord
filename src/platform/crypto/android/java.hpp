#pragma once

#include "maicord/core/android/jni.hpp"
#include "maicord/core/slice.hpp"

// The framework classes behind Android's crypto and TLS (owner decision D2: the platform's Conscrypt through JNI). The
// first call resolves every class, method and constant of the table below at once and keeps them for the life of the
// process; a failure is not remembered (the next call tries again), as for openssl.hpp on Linux.
//
// Each entry point of the crypto files opens a Frame: the local references made in it are freed when it ends, because a
// thread that native code attached never returns to Java to free them. A Java exception is cleared right after the call
// that threw (any other JNI call with one pending is an error) and becomes a status (diagnostics only):
//   0x84000001 no Java VM on this thread, or a class or method of the table is missing;
//   0x84000002 the Java call threw.

namespace maicord {
namespace java {

inline constexpr i32 kStatusUnavailable = static_cast<i32>(0x84000001u);
inline constexpr i32 kStatusException = static_cast<i32>(0x84000002u);

// F(member, "binary/class/Name").
#define MAICORD_JAVA_CLASSES(F)                                                                                        \
    F(object, "java/lang/Object")                                                                                      \
    F(string, "java/lang/String")                                                                                      \
    F(enumeration, "java/lang/Enum")                                                                                   \
    F(runnable, "java/lang/Runnable")                                                                                  \
    F(buffer, "java/nio/Buffer")                                                                                       \
    F(digest, "java/security/MessageDigest")                                                                           \
    F(mac, "javax/crypto/Mac")                                                                                         \
    F(secret_key, "javax/crypto/spec/SecretKeySpec")                                                                   \
    F(key, "java/security/Key")                                                                                        \
    F(key_factory, "java/security/KeyFactory")                                                                         \
    F(big_integer, "java/math/BigInteger")                                                                             \
    F(private_spec, "java/security/spec/ECPrivateKeySpec")                                                             \
    F(curve, "java/security/spec/ECParameterSpec")                                                                     \
    F(curve_name, "java/security/spec/ECGenParameterSpec")                                                             \
    F(algorithm_parameters, "java/security/AlgorithmParameters")                                                       \
    F(x509, "java/security/spec/X509EncodedKeySpec")                                                                   \
    F(agreement, "javax/crypto/KeyAgreement")                                                                          \
    F(signature, "java/security/Signature")                                                                            \
    F(pair_generator, "java/security/KeyPairGenerator")                                                                \
    F(pair, "java/security/KeyPair")                                                                                   \
    F(cipher, "javax/crypto/Cipher")                                                                                   \
    F(oaep, "javax/crypto/spec/OAEPParameterSpec")                                                                     \
    F(mgf1, "java/security/spec/MGF1ParameterSpec")                                                                    \
    F(psource, "javax/crypto/spec/PSource$PSpecified")                                                                 \
    F(gcm, "javax/crypto/spec/GCMParameterSpec")                                                                       \
    F(key_store, "java/security/KeyStore")                                                                             \
    F(key_generator, "javax/crypto/KeyGenerator")                                                                      \
    F(spec_builder, "android/security/keystore/KeyGenParameterSpec$Builder")                                           \
    F(ssl_context, "javax/net/ssl/SSLContext")                                                                         \
    F(engine, "javax/net/ssl/SSLEngine")                                                                               \
    F(parameters, "javax/net/ssl/SSLParameters")                                                                       \
    F(result, "javax/net/ssl/SSLEngineResult")

// F(member, class member, "name", "signature", static).
#define MAICORD_JAVA_METHODS(F)                                                                                        \
    F(to_string, object, "toString", "()Ljava/lang/String;", false)                                                    \
    F(ordinal, enumeration, "ordinal", "()I", false)                                                                   \
    F(run, runnable, "run", "()V", false)                                                                              \
    F(buffer_clear, buffer, "clear", "()Ljava/nio/Buffer;", false)                                                     \
    F(buffer_limit, buffer, "limit", "(I)Ljava/nio/Buffer;", false)                                                    \
    F(digest_get, digest, "getInstance", "(Ljava/lang/String;)Ljava/security/MessageDigest;", true)                    \
    F(digest_update, digest, "update", "(Ljava/nio/ByteBuffer;)V", false)                                              \
    F(digest_finish, digest, "digest", "([BII)I", false)                                                               \
    F(mac_get, mac, "getInstance", "(Ljava/lang/String;)Ljavax/crypto/Mac;", true)                                     \
    F(mac_init, mac, "init", "(Ljava/security/Key;)V", false)                                                          \
    F(mac_update, mac, "update", "(Ljava/nio/ByteBuffer;)V", false)                                                    \
    F(mac_finish, mac, "doFinal", "([BI)V", false)                                                                     \
    F(secret_key_new, secret_key, "<init>", "([BLjava/lang/String;)V", false)                                          \
    F(key_encoded, key, "getEncoded", "()[B", false)                                                                   \
    F(key_factory_get, key_factory, "getInstance", "(Ljava/lang/String;)Ljava/security/KeyFactory;", true)            \
    F(key_factory_private, key_factory, "generatePrivate",                                                             \
      "(Ljava/security/spec/KeySpec;)Ljava/security/PrivateKey;", false)                                               \
    F(key_factory_public, key_factory, "generatePublic", "(Ljava/security/spec/KeySpec;)Ljava/security/PublicKey;",    \
      false)                                                                                                           \
    F(big_integer_new, big_integer, "<init>", "(I[B)V", false)                                                         \
    F(private_spec_new, private_spec, "<init>", "(Ljava/math/BigInteger;Ljava/security/spec/ECParameterSpec;)V",     \
      false)                                                                                                           \
    F(curve_name_new, curve_name, "<init>", "(Ljava/lang/String;)V", false)                                            \
    F(parameters_get, algorithm_parameters, "getInstance", "(Ljava/lang/String;)Ljava/security/AlgorithmParameters;",  \
      true)                                                                                                            \
    F(parameters_init, algorithm_parameters, "init", "(Ljava/security/spec/AlgorithmParameterSpec;)V", false)         \
    F(parameters_spec, algorithm_parameters, "getParameterSpec",                                                       \
      "(Ljava/lang/Class;)Ljava/security/spec/AlgorithmParameterSpec;", false)                                        \
    F(x509_new, x509, "<init>", "([B)V", false)                                                                        \
    F(agreement_get, agreement, "getInstance", "(Ljava/lang/String;)Ljavax/crypto/KeyAgreement;", true)                \
    F(agreement_init, agreement, "init", "(Ljava/security/Key;)V", false)                                              \
    F(agreement_phase, agreement, "doPhase", "(Ljava/security/Key;Z)Ljava/security/Key;", false)                       \
    F(agreement_secret, agreement, "generateSecret", "([BI)I", false)                                                  \
    F(signature_get, signature, "getInstance", "(Ljava/lang/String;)Ljava/security/Signature;", true)                  \
    F(signature_sign_init, signature, "initSign", "(Ljava/security/PrivateKey;)V", false)                              \
    F(signature_verify_init, signature, "initVerify", "(Ljava/security/PublicKey;)V", false)                           \
    F(signature_update, signature, "update", "([B)V", false)                                                           \
    F(signature_sign, signature, "sign", "()[B", false)                                                                \
    F(signature_verify, signature, "verify", "([B)Z", false)                                                           \
    F(pair_generator_get, pair_generator, "getInstance", "(Ljava/lang/String;)Ljava/security/KeyPairGenerator;", true) \
    F(pair_generator_size, pair_generator, "initialize", "(I)V", false)                                                \
    F(pair_generator_make, pair_generator, "generateKeyPair", "()Ljava/security/KeyPair;", false)                      \
    F(pair_public, pair, "getPublic", "()Ljava/security/PublicKey;", false)                                            \
    F(pair_private, pair, "getPrivate", "()Ljava/security/PrivateKey;", false)                                         \
    F(cipher_get, cipher, "getInstance", "(Ljava/lang/String;)Ljavax/crypto/Cipher;", true)                            \
    F(cipher_init, cipher, "init", "(ILjava/security/Key;)V", false)                                                   \
    F(cipher_init_with, cipher, "init", "(ILjava/security/Key;Ljava/security/spec/AlgorithmParameterSpec;)V", false)   \
    F(cipher_iv, cipher, "getIV", "()[B", false)                                                                       \
    F(cipher_final, cipher, "doFinal", "([B)[B", false)                                                                \
    F(oaep_new, oaep, "<init>",                                                                                        \
      "(Ljava/lang/String;Ljava/lang/String;Ljava/security/spec/AlgorithmParameterSpec;Ljavax/crypto/spec/PSource;)V", \
      false)                                                                                                           \
    F(gcm_new, gcm, "<init>", "(I[B)V", false)                                                                         \
    F(key_store_get, key_store, "getInstance", "(Ljava/lang/String;)Ljava/security/KeyStore;", true)                   \
    F(key_store_load, key_store, "load", "(Ljava/security/KeyStore$LoadStoreParameter;)V", false)                      \
    F(key_store_key, key_store, "getKey", "(Ljava/lang/String;[C)Ljava/security/Key;", false)                          \
    F(key_generator_get, key_generator, "getInstance",                                                                 \
      "(Ljava/lang/String;Ljava/lang/String;)Ljavax/crypto/KeyGenerator;", true)                                       \
    F(key_generator_init, key_generator, "init", "(Ljava/security/spec/AlgorithmParameterSpec;)V", false)              \
    F(key_generator_make, key_generator, "generateKey", "()Ljavax/crypto/SecretKey;", false)                           \
    F(spec_builder_new, spec_builder, "<init>", "(Ljava/lang/String;I)V", false)                                       \
    F(spec_builder_modes, spec_builder, "setBlockModes",                                                               \
      "([Ljava/lang/String;)Landroid/security/keystore/KeyGenParameterSpec$Builder;", false)                           \
    F(spec_builder_paddings, spec_builder, "setEncryptionPaddings",                                                    \
      "([Ljava/lang/String;)Landroid/security/keystore/KeyGenParameterSpec$Builder;", false)                           \
    F(spec_builder_size, spec_builder, "setKeySize", "(I)Landroid/security/keystore/KeyGenParameterSpec$Builder;",     \
      false)                                                                                                           \
    F(spec_builder_build, spec_builder, "build", "()Landroid/security/keystore/KeyGenParameterSpec;", false)          \
    F(ssl_context_default, ssl_context, "getDefault", "()Ljavax/net/ssl/SSLContext;", true)                            \
    F(ssl_context_engine, ssl_context, "createSSLEngine", "(Ljava/lang/String;I)Ljavax/net/ssl/SSLEngine;", false)     \
    F(engine_client_mode, engine, "setUseClientMode", "(Z)V", false)                                                   \
    F(engine_parameters, engine, "getSSLParameters", "()Ljavax/net/ssl/SSLParameters;", false)                         \
    F(engine_set_parameters, engine, "setSSLParameters", "(Ljavax/net/ssl/SSLParameters;)V", false)                   \
    F(engine_begin, engine, "beginHandshake", "()V", false)                                                            \
    F(engine_wrap, engine, "wrap", "(Ljava/nio/ByteBuffer;Ljava/nio/ByteBuffer;)Ljavax/net/ssl/SSLEngineResult;",     \
      false)                                                                                                           \
    F(engine_unwrap, engine, "unwrap", "(Ljava/nio/ByteBuffer;Ljava/nio/ByteBuffer;)Ljavax/net/ssl/SSLEngineResult;", \
      false)                                                                                                           \
    F(engine_handshake_status, engine, "getHandshakeStatus",                                                           \
      "()Ljavax/net/ssl/SSLEngineResult$HandshakeStatus;", false)                                                      \
    F(engine_task, engine, "getDelegatedTask", "()Ljava/lang/Runnable;", false)                                        \
    F(parameters_identification, parameters, "setEndpointIdentificationAlgorithm", "(Ljava/lang/String;)V", false)    \
    F(parameters_protocols, parameters, "setProtocols", "([Ljava/lang/String;)V", false)                               \
    F(parameters_alpn, parameters, "setApplicationProtocols", "([Ljava/lang/String;)V", false)                         \
    F(result_status, result, "getStatus", "()Ljavax/net/ssl/SSLEngineResult$Status;", false)                           \
    F(result_consumed, result, "bytesConsumed", "()I", false)                                                          \
    F(result_produced, result, "bytesProduced", "()I", false)

struct Java {
#define MAICORD_JAVA_MEMBER(member, ...) jclass member;
    MAICORD_JAVA_CLASSES(MAICORD_JAVA_MEMBER)
#undef MAICORD_JAVA_MEMBER
#define MAICORD_JAVA_MEMBER(member, ...) jmethodID member;
    MAICORD_JAVA_METHODS(MAICORD_JAVA_MEMBER)
#undef MAICORD_JAVA_MEMBER
    // MGF1ParameterSpec.SHA256 and PSource.PSpecified.DEFAULT (global references).
    jobject mgf1_sha256;
    jobject psource_default;
};

// The table, with this thread's JNIEnv in *env; null when either is missing.
const Java* table(JNIEnv** env) noexcept;

struct Frame {
    JNIEnv* env;
    explicit Frame(JNIEnv* frame_env) noexcept : env(frame_env) { env->PushLocalFrame(16); }
    ~Frame() noexcept { env->PopLocalFrame(nullptr); }
};

// As jni_exception_clear (true when the call before it threw; the exception is cleared), and logs the exception's
// text under `component` (a TLS failure says why: an untrusted chain, a host name mismatch, an alert).
bool thrown_logged(JNIEnv* env, const Java& java, const char* component) noexcept;

// `type`.getInstance(algorithm) through its static `get`, or null (the exception cleared).
jobject instance(JNIEnv* env, jclass type, jmethodID get, const char* algorithm) noexcept;
// A new byte[] holding `bytes`, or null (the exception cleared).
jbyteArray new_bytes(JNIEnv* env, ConstSlice<u8> bytes) noexcept;
// A String[] of the ASCII `strings`, or null.
jobjectArray new_strings(JNIEnv* env, const Java& java, const char* const* strings, u32 count) noexcept;
// The length of a byte[] (zero for null).
u32 length(JNIEnv* env, jbyteArray array) noexcept;
// Overwrites the first `bytes` bytes of a byte[] that held a secret with zeros, in place.
void wipe(JNIEnv* env, jbyteArray array, u32 bytes) noexcept;

} // namespace java
} // namespace maicord
