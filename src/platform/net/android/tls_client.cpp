// tls_client.hpp on Android: the TlsClient seam over javax.net.ssl.SSLEngine, the platform's Conscrypt
// (owner decision D2), through JNI. The connection owns no socket: the caller's network layer carries the
// bytes, as with Schannel and OpenSSL.
//
//   - One process-wide SSLContext, SSLContext.getDefault() (the counterpart of Schannel's shared credential): the
//     platform's trust store under the app's network security configuration, and Conscrypt's session cache, so a
//     later connection to the same host can resume. Each engine is a client for the host (Conscrypt sends it as SNI)
//     with endpoint identification "HTTPS" (the certificate must name the host), TLS 1.3 and 1.2 only and ALPN
//     "http/1.1".
//   - The engine reads and writes two direct ByteBuffers over the connection's own memory (`records`), made once:
//     `network` holds one TLS record, `plain` its plaintext. A call copies its record or plaintext in and the result
//     out, so no call makes a Java buffer; Conscrypt's SSLEngineResult is the one Java object of a wrap or unwrap.
//   - Whole TLS records are lent one at a time, as on Linux, so `consumed` is exact and a record that follows the end
//     of the handshake stays in the caller's queue for tls_client_decrypt.
//   - Records the engine owes the peer after a decrypt (a key update answer) go out in front of the next encrypt's
//     record: wrap returns them first.
//
// Statuses (diagnostics only): misuse and a short output use the Schannel values of tls_client_shared.inc;
// java.hpp's 0x84000001 (no VM or table) and 0x84000002 (a Java exception, whose text goes to the log under
// "tls": an untrusted chain, a name mismatch, an alert); 0x85000000 | the SSLEngineResult status of a wrap
// or unwrap that did not go on.
#include "maicord/platform/net/tls_client.hpp"
#include "../../crypto/android/java.hpp"
#include "maicord/core/heap.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/win32_kernel.hpp"

namespace maicord {

#include "../tls_client_shared.inc"

namespace {

constexpr u32 kHeaderBytes = 5;
constexpr u32 kMaximumRecordBody = 16384 + 2048; // the TLS ciphertext length limit
constexpr u32 kMaximumPlaintext = 16384;
constexpr u32 kNetworkBytes = kHeaderBytes + kMaximumRecordBody;
// As on Linux: 1.3 adds 5 + 17 bytes to a record and 1.2 GCM 13 + 16; the trailer also has room for the
// records the engine owes the peer, which go out in front.
constexpr u32 kRecordHeader = 13;
constexpr u32 kRecordTrailer = 17 + 512;
constexpr u32 kHostCapacity = 254;

constexpr i32 kStatusNoMemory = static_cast<i32>(0x80090300u); // SEC_E_INSUFFICIENT_MEMORY
constexpr i32 kStatusEngine = static_cast<i32>(0x85000000u);

// The ordinals of SSLEngineResult.HandshakeStatus and SSLEngineResult.Status.
constexpr jint kNeedTask = 2;
constexpr jint kNeedWrap = 3;
constexpr jint kNeedUnwrap = 4;
constexpr jint kStatusOk = 2;
constexpr jint kStatusClosed = 3;

SRWLOCK g_context_lock = SRWLOCK_INIT;
jobject g_context;

// The process-wide SSLContext (see the top of the file). The first client gets it here, so a missing VM is
// reported at initialize, where Schannel reports its credential failures; the engine is created by the
// first handshake step.
TlsResult start_client(TlsClient* client) noexcept {
    JNIEnv* env;
    const java::Java* java = java::table(&env);
    if (!java) return TlsResult{java::kStatusUnavailable};
    TlsResult outcome{kTlsStatusOk};
    AcquireSRWLockExclusive(&g_context_lock);
    if (!g_context) {
        java::Frame frame(env);
        jobject context = env->CallStaticObjectMethod(java->ssl_context, java->ssl_context_default);
        if (java::thrown_logged(env, *java, "tls") || !context) outcome = TlsResult{java::kStatusException};
        else g_context = env->NewGlobalRef(context);
    }
    ReleaseSRWLockExclusive(&g_context_lock);
    client->credentials_valid = outcome.ok();
    return outcome;
}

u32 record_length(const u8* header) noexcept { return (static_cast<u32>(header[3]) << 8) | header[4]; }

#include "../linux/tls_record_shared.inc"

// Lends the first `bytes` bytes of a buffer: position 0, limit `bytes`.
void lend(JNIEnv* env, const java::Java& java, void* buffer, u32 bytes) noexcept {
    env->DeleteLocalRef(env->CallObjectMethod(static_cast<jobject>(buffer), java.buffer_clear));
    env->DeleteLocalRef(
        env->CallObjectMethod(static_cast<jobject>(buffer), java.buffer_limit, static_cast<jint>(bytes)));
}

jint ordinal(JNIEnv* env, const java::Java& java, jobject value) noexcept {
    const jint result = env->CallIntMethod(value, java.ordinal);
    env->DeleteLocalRef(value);
    return result;
}

struct Step {
    jint status;
    u32 consumed;
    u32 produced;
};

// engine.wrap(plain, network) or engine.unwrap(network, plain) over the lent parts. False when it threw
// (logged).
bool exchange(JNIEnv* env, const java::Java& java, const TlsNative& native, bool wrap,
              Step* step) noexcept {
    auto* network = static_cast<jobject>(native.network);
    auto* plain = static_cast<jobject>(native.plain);
    jobject result =
        wrap ? env->CallObjectMethod(static_cast<jobject>(native.engine), java.engine_wrap, plain, network)
             : env->CallObjectMethod(static_cast<jobject>(native.engine), java.engine_unwrap, network,
                                     plain);
    if (java::thrown_logged(env, java, "tls") || !result) return false;
    step->status = ordinal(env, java, env->CallObjectMethod(result, java.result_status));
    step->consumed = static_cast<u32>(env->CallIntMethod(result, java.result_consumed));
    step->produced = static_cast<u32>(env->CallIntMethod(result, java.result_produced));
    env->DeleteLocalRef(result);
    return true;
}

TlsResult create_connection(JNIEnv* env, const java::Java& java, TlsClient* client) noexcept {
    char host[kHostCapacity];
    if (!narrow_host(client->server_name, host)) return TlsResult{kStatusInvalidArgument};
    auto* records = static_cast<u8*>(heap_allocate(kNetworkBytes + kMaximumPlaintext));
    if (!records) return TlsResult{kStatusNoMemory};
    bool good = true;
    const auto call = [&](jobject target, jmethodID method, auto... arguments) noexcept {
        if (good) {
            env->CallVoidMethod(target, method, arguments...);
            good = !java::thrown_logged(env, java, "tls");
        }
    };
    jstring name = env->NewStringUTF(host);
    jobject engine = name ? env->CallObjectMethod(g_context, java.ssl_context_engine, name, 443) : nullptr;
    good = !java::thrown_logged(env, java, "tls") && engine;
    call(engine, java.engine_client_mode, kJniTrue);
    jobject parameters = good ? env->CallObjectMethod(engine, java.engine_parameters) : nullptr;
    static constexpr const char* kProtocols[] = {"TLSv1.3", "TLSv1.2"};
    static constexpr const char* kApplicationProtocols[] = {"http/1.1"};
    jstring identification = parameters && !jni_exception_clear(env) ? env->NewStringUTF("HTTPS") : nullptr;
    jobjectArray protocols = identification ? java::new_strings(env, java, kProtocols, 2) : nullptr;
    jobjectArray application = protocols ? java::new_strings(env, java, kApplicationProtocols, 1) : nullptr;
    good = good && !jni_exception_clear(env) && application;
    call(parameters, java.parameters_identification, identification);
    call(parameters, java.parameters_protocols, protocols);
    call(parameters, java.parameters_alpn, application);
    call(engine, java.engine_set_parameters, parameters);
    call(engine, java.engine_begin);
    jobject network = good ? env->NewDirectByteBuffer(records, kNetworkBytes) : nullptr;
    jobject plain =
        network ? env->NewDirectByteBuffer(records + kNetworkBytes, kMaximumPlaintext) : nullptr;
    if (jni_exception_clear(env) || !plain) {
        heap_free(records);
        return TlsResult{java::kStatusException};
    }
    client->native =
        TlsNative{env->NewGlobalRef(engine), env->NewGlobalRef(network), env->NewGlobalRef(plain), records};
    client->context_valid = true;
    return TlsResult{kTlsStatusOk};
}

// A client with credentials passed start_client: the table is loaded and g_context is set, both for good.
TlsHandshakeStep handshake_step(TlsClient* client, ConstSlice<u8> incoming, Slice<u8> outgoing) noexcept {
    JNIEnv* env;
    const java::Java& java = *java::table(&env);
    java::Frame frame(env);
    if (!client->context_valid) {
        const TlsResult created = create_connection(env, java, client);
        if (!created.ok()) return handshake_failure(created.native_status);
    }
    const TlsNative& native = client->native;
    auto* engine = static_cast<jobject>(native.engine);
    u32 consumed = 0;
    u32 produced = 0;
    i32 failure = 0;
    bool finished = false;
    // A wrap may produce nothing while the engine moves on (Conscrypt's first wrap after a TLS 1.2 server's
    // flight runs the handshake and returns its records on the next one). Three steps in a row without
    // progress end it.
    u32 idle = 0;
    while (!failure && idle < 3) {
        const jint state = ordinal(env, java, env->CallObjectMethod(engine, java.engine_handshake_status));
        Step step{};
        if (state == kNeedTask) {
            // Conscrypt checks the certificates inline, but the contract of SSLEngine allows work handed
            // out here.
            jobject task = env->CallObjectMethod(engine, java.engine_task);
            if (task) env->CallVoidMethod(task, java.run);
            if (java::thrown_logged(env, java, "tls") || !task)
                failure = task ? java::kStatusException : kStatusEngine | kNeedTask;
            env->DeleteLocalRef(task);
            continue;
        }
        if (state == kNeedWrap) {
            lend(env, java, native.plain, 0);
            lend(env, java, native.network, kNetworkBytes);
            if (!exchange(env, java, native, true, &step)) {
                failure = java::kStatusException;
            } else if (step.status != kStatusOk) {
                failure = kStatusEngine | step.status;
            } else if (step.produced > outgoing.count - produced) {
                failure = kStatusBufferTooSmall;
            } else {
                copy_bytes(outgoing.data + produced, native.records, step.produced);
                produced += step.produced;
                idle = step.produced ? 0 : idle + 1;
            }
            continue;
        }
        if (state != kNeedUnwrap) {
            // NOT_HANDSHAKING (or FINISHED): the handshake is over.
            finished = true;
            break;
        }
        // Whole records only, one at a time; a partial one waits for more input.
        const u32 remaining = incoming.count - consumed;
        if (remaining < kHeaderBytes) break;
        const u8* header = incoming.data + consumed;
        if (!record_header_valid(header)) {
            failure = kStatusEngine;
            break;
        }
        const u32 record_bytes = kHeaderBytes + record_length(header);
        if (remaining < record_bytes) break;
        copy_bytes(native.records, header, record_bytes);
        lend(env, java, native.network, record_bytes);
        lend(env, java, native.plain, kMaximumPlaintext);
        if (!exchange(env, java, native, false, &step)) {
            failure = java::kStatusException;
        } else if (step.status != kStatusOk) {
            failure = kStatusEngine | step.status;
        } else {
            consumed += step.consumed;
            idle = step.consumed ? 0 : idle + 1;
        }
    }
    if (idle == 3) failure = kStatusEngine;
    if (failure) return TlsHandshakeStep{consumed, produced, failure, TlsHandshakeState::failed};
    if (!finished) {
        return TlsHandshakeStep{consumed, produced, kTlsStatusIncomplete,
                                produced != 0 ? TlsHandshakeState::need_send
                                              : TlsHandshakeState::need_receive};
    }
    client->stream_sizes = TlsStreamSizes{kRecordHeader, kRecordTrailer, kMaximumPlaintext, 4, 1};
    client->handshake_complete = true;
    return TlsHandshakeStep{consumed, produced, kTlsStatusOk,
                            produced != 0 ? TlsHandshakeState::complete_and_send
                                          : TlsHandshakeState::complete};
}

// A finished handshake loaded the table for good.
TlsResult encrypt_record(TlsClient* client, ConstSlice<ConstSlice<u8>> plaintext, u32 total,
                         Slice<u8> output, u32* produced) noexcept {
    JNIEnv* env;
    const java::Java& java = *java::table(&env);
    java::Frame frame(env);
    const TlsNative& native = client->native;
    u8* plain = native.records + kNetworkBytes;
    u32 offset = 0;
    for (u32 span = 0; span < plaintext.count; ++span) {
        copy_bytes(plain + offset, plaintext[span].data, plaintext[span].count);
        offset += plaintext[span].count;
    }
    lend(env, java, native.plain, total);
    // A wrap first returns the records the engine owes the peer, consuming nothing; then the record of the
    // plaintext.
    TlsResult outcome{kTlsStatusOk};
    u32 written = 0;
    for (u32 taken = 0; outcome.ok() && taken != total;) {
        lend(env, java, native.network, kNetworkBytes);
        Step step{};
        if (!exchange(env, java, native, true, &step)) {
            outcome = TlsResult{java::kStatusException};
        } else if (step.status != kStatusOk || (!step.consumed && !step.produced)) {
            outcome = TlsResult{kStatusEngine | step.status};
        } else if (step.produced > output.count - written) {
            outcome = TlsResult{kStatusBufferTooSmall};
        } else {
            copy_bytes(output.data + written, native.records, step.produced);
            written += step.produced;
            taken += step.consumed;
        }
    }
    // The plaintext (a request may carry the account token) does not stay in the connection's memory.
    secure_clear_bytes(plain, total);
    if (outcome.ok()) *produced = written;
    return outcome;
}

TlsDecryptResult decrypt_record(TlsClient* client, Slice<u8> encrypted) noexcept {
    // Less than a whole record is not given to the engine at all, so a partial record costs nothing.
    if (encrypted.count < kHeaderBytes)
        return TlsDecryptResult{{nullptr, 0}, 0, kTlsStatusIncomplete, TlsDecryptState::need_receive};
    if (!record_header_valid(encrypted.data)) return decrypt_failure(0, kStatusEngine);
    const u32 record_bytes = kHeaderBytes + record_length(encrypted.data);
    if (encrypted.count < record_bytes)
        return TlsDecryptResult{{nullptr, 0}, 0, kTlsStatusIncomplete, TlsDecryptState::need_receive};
    JNIEnv* env;
    const java::Java& java = *java::table(&env);
    java::Frame frame(env);
    const TlsNative& native = client->native;
    copy_bytes(native.records, encrypted.data, record_bytes);
    lend(env, java, native.network, record_bytes);
    lend(env, java, native.plain, kMaximumPlaintext);
    Step step{};
    if (!exchange(env, java, native, false, &step))
        return decrypt_failure(record_bytes, java::kStatusException);
    // close_notify.
    if (step.status == kStatusClosed)
        return TlsDecryptResult{
            {encrypted.data, 0}, record_bytes, kTlsStatusOk, TlsDecryptState::peer_closed};
    if (step.status != kStatusOk || step.consumed != record_bytes)
        return decrypt_failure(record_bytes, kStatusEngine | step.status);
    // A record with no application data (a TLS 1.3 session ticket or key update, an empty record) has no
    // plaintext.
    copy_bytes(encrypted.data, native.records + kNetworkBytes, step.produced);
    return TlsDecryptResult{
        {encrypted.data, step.produced}, record_bytes, kTlsStatusOk, TlsDecryptState::plaintext};
}

} // namespace

// Frees the connection; the context is shared and stays. A connection exists only after the first handshake
// step.
void tls_client_release(TlsClient* client) noexcept {
    TlsNative& native = client->native;
    if (native.records) {
        JNIEnv* env = jni_env();
        env->DeleteGlobalRef(static_cast<jobject>(native.engine));
        env->DeleteGlobalRef(static_cast<jobject>(native.network));
        env->DeleteGlobalRef(static_cast<jobject>(native.plain));
        heap_free(native.records);
    }
    reset_value<TlsClient>(client);
}

} // namespace maicord
