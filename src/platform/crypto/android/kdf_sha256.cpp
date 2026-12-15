// hkdf_sha256.hpp over the platform's Conscrypt: SHA-256 through java.security.MessageDigest and
// HMAC-SHA-256 through javax.crypto.Mac, with the extract/expand loop of the other systems. The workspace
// storage holds global references to the worker's Mac, its MessageDigest and a 32-byte array for the
// result, created once. Inputs go over as direct ByteBuffers (hashed in place); a key goes over as a byte[]
// that is wiped after Mac.init. What stays on the Java heap until the collector reuses it: the copies of
// the key that SecretKeySpec and Conscrypt's Mac keep. No caller runs these per message or per frame: the
// voice ratchet derives a key per generation (2^24 frames) and MLS per commit.
#include "maicord/platform/crypto/hkdf_sha256.hpp"
#include "java.hpp"
#include "maicord/core/memory.hpp"

namespace maicord {
#include "../kdf_shared.inc"
namespace {

struct State {
    jobject mac;
    jobject digest;
    jbyteArray block;
};

// Mac.init with a new SecretKeySpec of `key`. HMAC pads a key to its block with zeros, so the empty key,
// which SecretKeySpec refuses, is the one zero byte.
bool mac_init(JNIEnv* env, const java::Java& java, const State& state, ConstSlice<u8> key) noexcept {
    static constexpr u8 zero = 0;
    jbyteArray bytes = java::new_bytes(env, key.count ? key : ConstSlice<u8>{&zero, 1});
    if (!bytes) return false;
    jstring algorithm = env->NewStringUTF("HmacSHA256");
    jobject spec =
        algorithm ? env->NewObject(java.secret_key, java.secret_key_new, bytes, algorithm) : nullptr;
    if (spec) env->CallVoidMethod(state.mac, java.mac_init, spec);
    const bool good = !jni_exception_clear(env) && spec;
    java::wipe(env, bytes, key.count);
    return good;
}

KdfResult calculate(KdfSha256Workspace& workspace, ConstSlice<u8> key, ConstSlice<ConstSlice<u8>> parts,
                    Slice<u8> output, bool expand, bool keyed, ConstSlice<u8> prefix) noexcept {
    // As on the other systems: only a workspace whose initialization failed is refused (an initialized one
    // loaded the table), and an expansion is one block.
    if (!workspace.storage.data) return result(KdfError::not_initialized);
    const u32 wanted = expand ? output.count : 32;
    JNIEnv* env;
    const java::Java& java = *java::table(&env);
    const State& state = *reinterpret_cast<const State*>(workspace.storage.data);
    java::Frame frame(env);
    jobject hash = keyed ? state.mac : state.digest;
    const jmethodID update = keyed ? java.mac_update : java.digest_update;
    // T(1) = HMAC(PRK, info | 0x01), RFC 5869 section 2.3.
    static constexpr u8 first = 1;
    const auto feed = [&](ConstSlice<u8> bytes) noexcept {
        if (!bytes.count) return true;
        jobject buffer = env->NewDirectByteBuffer(const_cast<u8*>(bytes.data), bytes.count);
        if (buffer) env->CallVoidMethod(hash, update, buffer);
        return !jni_exception_clear(env) && buffer;
    };
    bool good = (!keyed || mac_init(env, java, state, key)) && feed(prefix);
    for (u32 part = 0; good && part != parts.count; ++part) good = feed(parts.data[part]);
    good = good && (!expand || feed({&first, 1}));
    if (good) {
        if (keyed) env->CallVoidMethod(state.mac, java.mac_finish, state.block, 0);
        else env->CallIntMethod(state.digest, java.digest_finish, state.block, 0, 32);
        good = !jni_exception_clear(env);
    }
    if (good)
        env->GetByteArrayRegion(state.block, 0, static_cast<jsize>(wanted),
                                reinterpret_cast<jbyte*>(output.data));
    java::wipe(env, state.block, 32);
    // Conscrypt keeps the key's pads in the Mac after doFinal: replace them with the empty key's.
    if (keyed) mac_init(env, java, state, {});
    if (!good) {
        secure_clear_bytes(output.data, wanted);
        return result(KdfError::platform_failure, 0, java::kStatusException);
    }
    return result(KdfError::none, wanted);
}

void free_state(JNIEnv* env, const State& state) noexcept {
    if (state.mac) env->DeleteGlobalRef(state.mac);
    if (state.digest) env->DeleteGlobalRef(state.digest);
    if (state.block) env->DeleteGlobalRef(state.block);
}

} // namespace

KdfResult kdf_sha256_initialize(KdfSha256Workspace* workspace) noexcept {
    JNIEnv* env;
    const java::Java* java = java::table(&env);
    if (!java) return result(KdfError::platform_failure, 0, java::kStatusUnavailable);
    State state{};
    {
        java::Frame frame(env);
        jobject mac = java::instance(env, java->mac, java->mac_get, "HmacSHA256");
        jobject digest = mac ? java::instance(env, java->digest, java->digest_get, "SHA-256") : nullptr;
        jbyteArray block = digest ? env->NewByteArray(32) : nullptr;
        if (jni_exception_clear(env) || !block)
            return result(KdfError::platform_failure, 0, java::kStatusException);
        state = {env->NewGlobalRef(mac), env->NewGlobalRef(digest),
                 static_cast<jbyteArray>(env->NewGlobalRef(block))};
    }
    const auto allocated = secure_buffer_initialize(&workspace->storage, sizeof(State));
    if (!allocated.ok()) {
        free_state(env, state);
        return result(KdfError::storage, 0, static_cast<i32>(allocated.native_error));
    }
    copy_bytes(workspace->storage.data, &state, sizeof(State));
    workspace->storage.bytes = sizeof(State);
    return result(KdfError::none);
}

// A workspace with storage was initialized, so the thread has its JNIEnv.
void kdf_sha256_release(KdfSha256Workspace* workspace) noexcept {
    if (workspace->storage.data)
        free_state(jni_env(), *reinterpret_cast<const State*>(workspace->storage.data));
    secure_buffer_release(&workspace->storage);
}

} // namespace maicord
