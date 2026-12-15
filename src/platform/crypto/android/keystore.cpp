// keystore.hpp: java.security.KeyStore "AndroidKeyStore" and javax.crypto.Cipher "AES/GCM/NoPadding".
#include "keystore.hpp"
#include "java.hpp"

namespace maicord {
namespace {

constexpr char kAlias[] = "maicord-master-key";
constexpr jint kEncryptMode = 1;  // Cipher.ENCRYPT_MODE
constexpr jint kDecryptMode = 2;  // Cipher.DECRYPT_MODE
constexpr jint kPurposes = 1 | 2; // KeyProperties.PURPOSE_ENCRYPT | PURPOSE_DECRYPT

// The Keystore key, or null. With `create`, a missing one is generated: AES-256, GCM, no padding, the IV
// chosen by the Keystore on every encryption (the default), no user authentication (the secrets are read at
// start-up).
jobject master_key(JNIEnv* env, const java::Java& java, bool create) noexcept {
    jobject store = java::instance(env, java.key_store, java.key_store_get, "AndroidKeyStore");
    if (!store) return nullptr;
    env->CallVoidMethod(store, java.key_store_load, nullptr);
    jstring alias = jni_exception_clear(env) ? nullptr : env->NewStringUTF(kAlias);
    jobject key = alias ? env->CallObjectMethod(store, java.key_store_key, alias, nullptr) : nullptr;
    if (jni_exception_clear(env) || key || !create) return key;
    jstring provider = env->NewStringUTF("AndroidKeyStore");
    jstring algorithm = provider ? env->NewStringUTF("AES") : nullptr;
    jobject generator = algorithm ? env->CallStaticObjectMethod(java.key_generator, java.key_generator_get,
                                                                algorithm, provider)
                                  : nullptr;
    jobject builder = generator && !jni_exception_clear(env)
                          ? env->NewObject(java.spec_builder, java.spec_builder_new, alias, kPurposes)
                          : nullptr;
    static constexpr const char* kModes[] = {"GCM"};
    static constexpr const char* kPaddings[] = {"NoPadding"};
    jobjectArray modes = builder && !jni_exception_clear(env) ? java::new_strings(env, java, kModes, 1) : nullptr;
    jobjectArray paddings = modes ? java::new_strings(env, java, kPaddings, 1) : nullptr;
    // Each setter returns the builder itself.
    if (paddings) env->CallObjectMethod(builder, java.spec_builder_modes, modes);
    if (paddings && !jni_exception_clear(env))
        env->CallObjectMethod(builder, java.spec_builder_paddings, paddings);
    if (paddings && !jni_exception_clear(env)) env->CallObjectMethod(builder, java.spec_builder_size, 256);
    jobject spec =
        paddings && !jni_exception_clear(env) ? env->CallObjectMethod(builder, java.spec_builder_build) : nullptr;
    if (spec && !jni_exception_clear(env)) env->CallVoidMethod(generator, java.key_generator_init, spec);
    if (spec && !jni_exception_clear(env)) key = env->CallObjectMethod(generator, java.key_generator_make);
    return jni_exception_clear(env) ? nullptr : key;
}

} // namespace

bool keystore_seal(const u8 (&key)[32], u8 (&sealed)[kKeystoreSealedBytes], u32* native_error) noexcept {
    JNIEnv* env;
    const java::Java* java = java::table(&env);
    *native_error = static_cast<u32>(java ? java::kStatusException : java::kStatusUnavailable);
    if (!java) return false;
    java::Frame frame(env);
    jobject master = master_key(env, *java, true);
    jobject cipher =
        master ? java::instance(env, java->cipher, java->cipher_get, "AES/GCM/NoPadding") : nullptr;
    if (!cipher) return false;
    env->CallVoidMethod(cipher, java->cipher_init, kEncryptMode, master);
    auto* iv = jni_exception_clear(env) ? nullptr
                                 : static_cast<jbyteArray>(env->CallObjectMethod(cipher, java->cipher_iv));
    jbyteArray plain = iv && !jni_exception_clear(env) ? java::new_bytes(env, {key, 32}) : nullptr;
    auto* output =
        plain ? static_cast<jbyteArray>(env->CallObjectMethod(cipher, java->cipher_final, plain)) : nullptr;
    const bool good =
        !jni_exception_clear(env) && output && java::length(env, iv) == 12 && java::length(env, output) == 48;
    java::wipe(env, plain, 32);
    if (!good) return false;
    env->GetByteArrayRegion(iv, 0, 12, reinterpret_cast<jbyte*>(sealed));
    env->GetByteArrayRegion(output, 0, 48, reinterpret_cast<jbyte*>(sealed + 12));
    return true;
}

bool keystore_open(const u8* sealed, u8 (&key)[32], u32* native_error) noexcept {
    JNIEnv* env;
    const java::Java* java = java::table(&env);
    *native_error = static_cast<u32>(java ? java::kStatusException : java::kStatusUnavailable);
    if (!java) return false;
    java::Frame frame(env);
    jobject master = master_key(env, *java, false);
    jobject cipher =
        master ? java::instance(env, java->cipher, java->cipher_get, "AES/GCM/NoPadding") : nullptr;
    jbyteArray iv = cipher ? java::new_bytes(env, {sealed, 12}) : nullptr;
    jobject spec = iv ? env->NewObject(java->gcm, java->gcm_new, 128, iv) : nullptr;
    if (spec && !jni_exception_clear(env))
        env->CallVoidMethod(cipher, java->cipher_init_with, kDecryptMode, master, spec);
    jbyteArray input = spec && !jni_exception_clear(env) ? java::new_bytes(env, {sealed + 12, 48}) : nullptr;
    auto* output =
        input ? static_cast<jbyteArray>(env->CallObjectMethod(cipher, java->cipher_final, input)) : nullptr;
    const bool good = !jni_exception_clear(env) && java::length(env, output) == 32;
    if (good) env->GetByteArrayRegion(output, 0, 32, reinterpret_cast<jbyte*>(key));
    java::wipe(env, output, java::length(env, output));
    return good;
}

} // namespace maicord
