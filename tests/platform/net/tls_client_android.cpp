// tls_client.hpp on Android (src/platform/net/android/tls_client.cpp) over a blocking socket, against the TLS servers
// that tests/platform/crypto/run_crypto_tests_android.py runs on the host and forwards with `adb reverse`, so the result
// does not depend on the internet: a handshake with a certificate the platform trusts (the app's network security
// configuration adds the test CA), ALPN, a GET, each certificate fault refused with the platform's reason, a refused
// connection kept apart from a certificate check, and the cost of the records (MB/s, Java objects per record). Part of
// tests/platform/crypto/crypto_tests_android.cpp.
#include "maicord/platform/net/tls_client.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/time.hpp"
#include "maicord/sys/linux/calls.hpp"
#include "maicord/sys/linux/libc.hpp"
#include "../../../src/platform/crypto/android/java.hpp"
#include "../../support/test_output.hpp"

namespace maicord {
namespace {
using Check = void (*)(bool, const char*) noexcept;

constexpr int kSoReceiveTimeout = 20; // SO_RCVTIMEO

struct TimeValue {
    long seconds;
    long microseconds;
};

struct Session {
    int socket = -1;
    TlsClient tls{};
    u32 queued = 0;
    u8 queue[96 * 1024];
    u8 out[24 * 1024];
    i32 status = 0; // of the last handshake step
};

// The runner's servers on 127.0.0.1 (see its table) and the name every valid certificate carries.
constexpr u16 kGoodPort = 8441;
constexpr u16 kClosedPort = 8449;
constexpr const wchar_t* kServerName = L"maicord.test";

bool tcp_connect(u16 port, Session& session) noexcept {
    const long opened = sys_socket(kAfInet, kSockStream, 0);
    if (syscall_failed(opened)) return false;
    session.socket = static_cast<int>(opened);
    const SockAddrIn address{static_cast<u16>(kAfInet), static_cast<u16>((port >> 8) | (port << 8)), {127, 0, 0, 1},
                             {}};
    const TimeValue timeout{10, 0};
    sys_setsockopt(session.socket, kSolSocket, kSoReceiveTimeout, &timeout, sizeof(timeout));
    return !syscall_failed(sys_connect(session.socket, &address, sizeof(address)));
}

bool send_all(Session& session, const u8* data, u32 bytes) noexcept {
    for (u32 sent = 0; sent != bytes;) {
        const long wrote = sys_send(session.socket, data + sent, bytes - sent, 0);
        if (syscall_failed(wrote) || wrote == 0) return false;
        sent += static_cast<u32>(wrote);
    }
    return true;
}

// Appends what the socket has to the queue; false at the end of the stream or on an error.
bool receive(Session& session) noexcept {
    const long got =
        sys_recv(session.socket, session.queue + session.queued, sizeof(session.queue) - session.queued, 0);
    if (syscall_failed(got) || got == 0) return false;
    session.queued += static_cast<u32>(got);
    return true;
}

void drop(Session& session, u32 bytes) noexcept {
    memmove(session.queue, session.queue + bytes, session.queued - bytes);
    session.queued -= bytes;
}

// How a connection attempt ended. Only `refused` is a certificate check (or another TLS failure) of the client; the
// two network outcomes say nothing about the certificate.
enum class Outcome : u8 {
    no_connection,   // the TCP connection failed: no server
    connection_lost, // the stream ended or failed before the handshake did
    refused,         // the handshake failed (Session::status)
    completed,
};

// Connects to the runner's server on `port` and runs the handshake to its end.
Outcome open(Session& session, u16 port) noexcept {
    session.status = 0;
    if (!tcp_connect(port, session)) return Outcome::no_connection;
    if (!tls_client_initialize(&session.tls, kServerName).ok()) return Outcome::refused;
    for (;;) {
        const auto step = tls_client_handshake(&session.tls, {session.queue, session.queued},
                                               {session.out, sizeof(session.out)});
        drop(session, step.consumed);
        session.status = step.native_status;
        if (step.state == TlsHandshakeState::failed) return Outcome::refused;
        if (step.produced && !send_all(session, session.out, step.produced))
            return Outcome::connection_lost;
        if (step.state == TlsHandshakeState::complete || step.state == TlsHandshakeState::complete_and_send)
            return Outcome::completed;
        if (!receive(session)) return Outcome::connection_lost;
    }
}

void close(Session& session) noexcept {
    tls_client_release(&session.tls);
    if (session.socket >= 0) sys_close(session.socket);
    session.socket = -1;
    session.queued = 0;
}

bool send_text(Session& session, const char* text) noexcept {
    const ConstSlice<u8> plaintext{reinterpret_cast<const u8*>(text), c_string_length(text)};
    u32 produced = 0;
    return tls_client_encrypt(&session.tls, plaintext, {session.out, sizeof(session.out)}, &produced)
               .ok() &&
           send_all(session, session.out, produced);
}

// Java objects this thread allocated while counting is on (android.os.Debug).
struct Allocations {
    JNIEnv* env;
    jclass debug;
    jmethodID start, stop, reset, count;

    bool open() noexcept {
        env = jni_env();
        debug = jni_class(env, "android/os/Debug");
        const JniMethod methods[]{{"startAllocCounting", "()V", true},
                                  {"stopAllocCounting", "()V", true},
                                  {"resetThreadAllocCount", "()V", true},
                                  {"getThreadAllocCount", "()I", true}};
        return debug && jni_methods(env, debug, methods, 4, &start);
    }
    void begin() noexcept {
        env->CallStaticVoidMethod(debug, reset);
        env->CallStaticVoidMethod(debug, start);
    }
    u32 end() noexcept {
        env->CallStaticVoidMethod(debug, stop);
        return static_cast<u32>(env->CallStaticIntMethod(debug, count));
    }
};

// The plaintext of the response, as far as `limit` bytes (or the end of the stream), into `body`; the time
// spent in tls_client_decrypt and the records it took into *decrypt_us and *records.
u32 read_response(Session& session, u8* body, u32 capacity, u64 limit, u64* decrypt_us, u32* records,
                  u64* total) noexcept {
    u32 kept = 0;
    *total = 0;
    for (;;) {
        bool waiting = false;
        while (session.queued && !waiting) {
            const u64 start = clock_now_microseconds();
            const auto result = tls_client_decrypt(&session.tls, {session.queue, session.queued});
            *decrypt_us += clock_now_microseconds() - start;
            if (result.state == TlsDecryptState::need_receive) {
                waiting = true;
                break;
            }
            if (result.state != TlsDecryptState::plaintext) return kept;
            ++*records;
            const u32 room = minimum(capacity - kept, result.plaintext.count);
            copy_bytes(body + kept, result.plaintext.data, room);
            kept += room;
            *total += result.plaintext.count;
            drop(session, result.consumed);
        }
        if (*total >= limit || !receive(session)) return kept;
    }
}

const char* outcome_name(Outcome outcome) noexcept {
    constexpr const char* names[]{"no connection", "connection lost", "refused", "ACCEPTED"};
    return names[static_cast<u8>(outcome)];
}

// The application protocol the server chose (SSLEngine.getApplicationProtocol), into `name`.
void application_protocol(Session& session, char (&name)[16]) noexcept {
    JNIEnv* env = jni_env();
    jclass type = jni_class(env, "javax/net/ssl/SSLEngine");
    const JniMethod method{"getApplicationProtocol", "()Ljava/lang/String;", false};
    jmethodID get = nullptr;
    name[0] = 0;
    if (!type || !jni_methods(env, type, &method, 1, &get)) return;
    auto* text =
        static_cast<jstring>(env->CallObjectMethod(static_cast<jobject>(session.tls.native.engine), get));
    if (!jni_exception_clear(env) && text) {
        const jsize length = env->GetStringUTFLength(text);
        if (length < 16) {
            env->GetStringUTFRegion(text, 0, env->GetStringLength(text), name);
            name[length] = 0;
        }
        env->DeleteLocalRef(text);
    }
    env->DeleteGlobalRef(type);
}

} // namespace

void test_tls_client_android(Check check) noexcept {
    static Session session;
    static u8 body[8192];
    u64 decrypt_us = 0, total = 0;
    u32 records = 0;

    // A handshake with a certificate the platform trusts, ALPN http/1.1 and a GET. Without it the runner's servers are
    // not there, and no other result of this test means anything.
    const u64 start = clock_now_microseconds();
    const Outcome good = open(session, kGoodPort);
    test_write_metric("handshake_us=", clock_now_microseconds() - start);
    test_write_text("good certificate: ");
    test_write_line(outcome_name(good));
    check(good == Outcome::completed, "TLS handshake with the runner's server (run_crypto_tests_android.py)");
    if (good != Outcome::completed) {
        close(session);
        return;
    }
    char protocol[16];
    application_protocol(session, protocol);
    test_write_text("alpn=");
    test_write_line(protocol);
    check(bytes_equal(protocol, "http/1.1", 9), "the server chose ALPN http/1.1");
    check(send_text(session, "GET / HTTP/1.1\r\nHost: maicord.test\r\n\r\n"), "GET / sent");
    const u32 kept = read_response(session, body, sizeof(body), ~0ull, &decrypt_us, &records, &total);
    check(kept > 12 && bytes_equal(body, "HTTP/1.1 200", 12), "the server answers over TLS");
    close(session);

    // Encrypt throughput and Java objects per record (the records are made, not sent).
    check(open(session, kGoodPort) == Outcome::completed, "second TLS handshake");
    Allocations allocations{};
    const bool counting = allocations.open();
    static u8 plaintext[16384];
    static u8 sealed[16384 + 13 + 529];
    u32 produced = 0;
    if (counting) allocations.begin();
    const u64 encrypt_start = clock_now_microseconds();
    bool encrypted = true;
    for (u32 i = 0; i != 256 && encrypted; ++i)
        encrypted =
            tls_client_encrypt(&session.tls, {plaintext, sizeof(plaintext)}, {sealed, sizeof(sealed)}, &produced)
                .ok();
    const u64 encrypt_us = clock_now_microseconds() - encrypt_start;
    check(encrypted && produced > sizeof(plaintext), "16 KiB records encrypt");
    test_write_metric("encrypt_MBps=", encrypt_us ? 256ull * sizeof(plaintext) / encrypt_us : 0);
    if (counting)
        test_write_metric("encrypt_java_objects_per_record_x100=", allocations.end() * 100ull / 256);
    close(session);

    // Each certificate fault fails the handshake with a Java exception (its text, the platform's reason, is in the
    // log under "tls"). A certificate that is accepted, or a server that does not answer, fails the check.
    struct Fault {
        u16 port;
        const char* name;
    };
    constexpr Fault faults[]{{8442, "expired"}, {8443, "wrong host"}, {8444, "self-signed"}, {8445, "untrusted root"}};
    for (const Fault& fault : faults) {
        const Outcome outcome = open(session, fault.port);
        test_write_text(fault.name);
        test_write_text(" certificate: ");
        test_write_line(outcome_name(outcome));
        check(outcome == Outcome::refused && session.status == java::kStatusException,
              "a bad certificate fails the handshake with the platform's reason");
        close(session);
    }

    // A port without a server is a connection failure: the client never starts.
    const Outcome closed = open(session, kClosedPort);
    test_write_text("closed port: ");
    test_write_line(outcome_name(closed));
    check(closed == Outcome::no_connection && !session.tls.credentials_valid,
          "a refused connection is a connection failure, not a certificate result");
    close(session);

    // Decrypt throughput: 8,000,000 bytes (time in tls_client_decrypt, and the wall clock) and the Java objects per
    // record.
    constexpr u32 kDownload = 8000000;
    decrypt_us = records = 0;
    check(open(session, kGoodPort) == Outcome::completed &&
              send_text(session, "GET /bulk HTTP/1.1\r\nHost: maicord.test\r\n\r\n"),
          "download request sent");
    if (counting) allocations.begin();
    const u64 wall = clock_now_microseconds();
    read_response(session, body, sizeof(body), ~0ull, &decrypt_us, &records, &total);
    const u64 wall_us = clock_now_microseconds() - wall;
    const u32 objects = counting ? allocations.end() : 0;
    check(total >= kDownload && bytes_equal(body, "HTTP/1.1 200", 12), "8 MB downloaded over TLS");
    test_write_metric("download_bytes=", total);
    test_write_metric("download_records=", records);
    test_write_metric("decrypt_MBps=", decrypt_us ? total / decrypt_us : 0);
    test_write_metric("download_wall_MBps_x100=", wall_us ? total * 100 / wall_us : 0);
    if (counting && records)
        test_write_metric("decrypt_java_objects_per_record_x100=", objects * 100ull / records);
    close(session);
}

} // namespace maicord
