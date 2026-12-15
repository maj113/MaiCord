// The platform crypto of the Android build, run on a device or the emulator as one NativeActivity
// (libmaicord_crypto_tests.so, rules/android.txt): the vectors tests/platform/crypto shares
// with the Windows and Linux suites, the remote-auth key against Conscrypt as the sender, the user-bound
// blobs under the Android Keystore and the TLS client against the local servers of run_crypto_tests_android.py
// (tests/platform/net/tls_client_android.cpp). The test runs on a thread of its own, as the network workers do;
// its output goes to files/test.log and then to logcat (tag MaiCord, component "test"), and it ends the process
// with its status. A blob sealed by one run is opened by the next (files/sealed.bin): the runner starts the test
// twice, so the second run proves that the Keystore opens the master key of an earlier process.
#include "maicord/core/android/jni.hpp"
#include "maicord/core/data_path.hpp"
#include "maicord/core/log.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/os/thread.hpp"
#include "maicord/platform/crypto/random.hpp"
#include "maicord/platform/crypto/secure_buffer.hpp"
#include "maicord/sys/android/native_activity.hpp"
#include "../../../src/platform/crypto/android/keystore.hpp"
#include "../../support/test_check.hpp"

namespace maicord {

using Check = void (*)(bool, const char*) noexcept;

void test_aes_gcm(Check check) noexcept;
void test_aes_gcm64(Check check) noexcept;
void test_xchacha20_poly1305(Check check) noexcept;
void test_p256(Check check) noexcept;
void test_kdf_sha256(Check check) noexcept;
void test_secure_random(Check check) noexcept;
void test_hash_stream(Check check) noexcept;
void test_remote_auth_crypto(Check check) noexcept;
void test_tls_client_android(Check check) noexcept;

namespace {

constexpr long kCallDup3 = 24; // AArch64
const char* g_files; // the activity's internal data directory

// <directory>/<name> as a path.
void file_path(const char* directory, const char* name, char (&path)[320]) noexcept {
    u32 length = 0;
    for (; *directory && length + 2 < sizeof(path); ++directory) path[length++] = *directory;
    path[length++] = '/';
    for (; *name && length + 1 < sizeof(path); ++name) path[length++] = *name;
    path[length] = 0;
}

ConstSlice<u8> text(const char* value) noexcept {
    return {reinterpret_cast<const u8*>(value), c_string_length(value)};
}

// The user-bound blobs: a round trip, the entropy binding, tampering, the key file, the Keystore seal
// itself, and the blob of the previous run.
void test_user_bound() noexcept {
    SecureBuffer plaintext{}, opened{};
    check(secure_buffer_initialize(&plaintext, 64).ok() &&
              secure_buffer_assign(&plaintext, text("account token")).ok() &&
              secure_buffer_initialize(&opened, 64).ok(),
          "secure buffers for the user-bound blobs");
    u8 blob[128];
    const auto sealed = secure_buffer_protect_user_bound(plaintext, text("entropy"), {blob, sizeof(blob)});
    check(sealed.ok() && sealed.bytes == 13 + 41 && blob[0] == 1,
          "a user-bound blob is the version, nonce, text, tag");
    const auto unsealed =
        secure_buffer_unprotect_user_bound({blob, sealed.bytes}, text("entropy"), &opened);
    check(unsealed.ok() && bytes_equal(opened.data, "account token", 13) && opened.bytes == 13,
          "the blob opens with its entropy");
    check(!secure_buffer_unprotect_user_bound({blob, sealed.bytes}, text("other"), &opened).ok(),
          "the blob does not open with other entropy");
    blob[20] ^= 1;
    check(!secure_buffer_unprotect_user_bound({blob, sealed.bytes}, text("entropy"), &opened).ok(),
          "a changed blob does not open");
    blob[20] ^= 1;

    // The key file holds the magic and the Keystore-sealed key, never the key itself.
    char path[320];
    file_path(g_files, "maicord/account-secret.key", path);
    u8 file[128];
    const long opened_file = sys_openat(kAtCurrentDirectory, path, kOpenReadOnly);
    const long read =
        syscall_failed(opened_file) ? 0 : sys_read(static_cast<int>(opened_file), file, sizeof(file));
    if (!syscall_failed(opened_file)) sys_close(static_cast<int>(opened_file));
    check(read == 4 + kKeystoreSealedBytes && bytes_equal(file, "MCKA", 4),
          "the key file is the Keystore-sealed key");

    u8 key[32], reopened[32], sealed_key[kKeystoreSealedBytes];
    u32 error = 0;
    secure_random_fill({key, 32});
    const bool seal_good = keystore_seal(key, sealed_key, &error);
    const bool open_good = keystore_open(sealed_key, reopened, &error);
    check(seal_good && open_good && bytes_equal(key, reopened, 32), "the Keystore seals and opens a key");
    sealed_key[30] ^= 1;
    check(!keystore_open(sealed_key, reopened, &error), "the Keystore refuses a changed sealed key");

    // The blob of the previous run (a new process: its master key came through keystore_open).
    file_path(g_files, "sealed.bin", path);
    const long previous = sys_openat(kAtCurrentDirectory, path, kOpenReadOnly);
    if (!syscall_failed(previous)) {
        u8 old[128];
        const long bytes = sys_read(static_cast<int>(previous), old, sizeof(old));
        sys_close(static_cast<int>(previous));
        check(
            bytes > 0 &&
                secure_buffer_unprotect_user_bound({old, static_cast<u32>(bytes)}, text("entropy"), &opened)
                    .ok() &&
                bytes_equal(opened.data, "account token", 13),
            "the blob of the previous run opens");
        test_write_line("previous_run_blob=opened");
    }
    const long written =
        sys_openat(kAtCurrentDirectory, path, kOpenWriteOnly | kOpenCreate | kOpenTruncate, 0600);
    if (!syscall_failed(written)) {
        sys_write(static_cast<int>(written), blob, sealed.bytes);
        sys_close(static_cast<int>(written));
    }
    secure_buffer_release(&plaintext);
    secure_buffer_release(&opened);
}

// Copies files/test.log to logcat line by line (an app's files are not readable through adb without run-as,
// which needs a debuggable package).
void log_output() noexcept {
    char path[320];
    file_path(g_files, "test.log", path);
    static char text[65536];
    const long opened = sys_openat(kAtCurrentDirectory, path, kOpenReadOnly);
    const long bytes =
        syscall_failed(opened) ? 0 : sys_read(static_cast<int>(opened), text, sizeof(text) - 1);
    if (!syscall_failed(opened)) sys_close(static_cast<int>(opened));
    char* line = text;
    for (long at = 0; at < bytes; ++at) {
        if (text[at] == '\n') {
            text[at] = 0;
            log_write(LogLevel::info, "test", line);
            line = text + at + 1;
        }
    }
    log_write(LogLevel::info, "test",
              g_failures ? "FAIL maicord_crypto_android" : "PASS maicord_crypto_android");
}

u32 run(void*) noexcept {
    test_aes_gcm(check);
    test_aes_gcm64(check);
    test_xchacha20_poly1305(check);
    test_p256(check);
    test_kdf_sha256(check);
    test_secure_random(check);
    test_hash_stream(check);
    test_remote_auth_crypto(check);
    test_user_bound();
    test_tls_client_android(check);
    log_output();
    test_exit(g_failures, "maicord_crypto_android");
}

} // namespace
} // namespace maicord

// The activity hands over its VM and data directory, then the test runs on its own thread and ends the
// process.
extern "C" [[gnu::visibility("default")]] void ANativeActivity_onCreate(ANativeActivity* activity, void*,
                                                                        size_t) {
    using namespace maicord;
    jni_initialize(activity);
    data_path_set_roots(activity->internalDataPath, nullptr);
    g_files = activity->internalDataPath;
    char path[320];
    file_path(g_files, "test.log", path);
    const long log =
        sys_openat(kAtCurrentDirectory, path, kOpenWriteOnly | kOpenCreate | kOpenTruncate, 0600);
    if (!syscall_failed(log)) syscall3(kCallDup3, log, 1, 0);
    u32 error = 0;
    thread_start(run, nullptr, 1u << 20, &error);
}
