// hash_stream.hpp over java.security.MessageDigest (the platform's Conscrypt): a stream is a global
// reference to one MessageDigest. An update hands the caller's bytes over as a direct ByteBuffer, which
// Conscrypt hashes in place.
#include "maicord/platform/crypto/hash_stream.hpp"
#include "java.hpp"

namespace maicord {

i32 hash_stream_begin(HashStream* stream, HashAlgorithm algorithm) noexcept {
    JNIEnv* env;
    const java::Java* java = java::table(&env);
    if (!java) return java::kStatusUnavailable;
    java::Frame frame(env);
    const char* name = algorithm == HashAlgorithm::md5 ? "MD5" : "SHA-256";
    jobject digest = java::instance(env, java->digest, java->digest_get, name);
    if (!digest) return java::kStatusException;
    *stream = env->NewGlobalRef(digest);
    return 0;
}

// Update and finish run only on a stream that begin made, so the table is loaded.
i32 hash_stream_update(HashStream stream, const void* data, u32 bytes) noexcept {
    if (!bytes) return 0;
    JNIEnv* env;
    const java::Java* java = java::table(&env);
    java::Frame frame(env);
    jobject buffer = env->NewDirectByteBuffer(const_cast<void*>(data), bytes);
    if (buffer) env->CallVoidMethod(static_cast<jobject>(stream), java->digest_update, buffer);
    return jni_exception_clear(env) || !buffer ? java::kStatusException : 0;
}

i32 hash_stream_finish(HashStream stream, u8* digest, u32 digest_bytes) noexcept {
    JNIEnv* env;
    const java::Java* java = java::table(&env);
    java::Frame frame(env);
    jbyteArray output = env->NewByteArray(static_cast<jsize>(digest_bytes));
    if (output)
        env->CallIntMethod(static_cast<jobject>(stream), java->digest_finish, output, 0,
                           static_cast<jint>(digest_bytes));
    if (jni_exception_clear(env) || !output) return java::kStatusException;
    env->GetByteArrayRegion(output, 0, static_cast<jsize>(digest_bytes), reinterpret_cast<jbyte*>(digest));
    return 0;
}

i32 hash_stream_destroy(HashStream stream) noexcept {
    if (stream) jni_env()->DeleteGlobalRef(static_cast<jobject>(stream));
    return 0;
}

} // namespace maicord
