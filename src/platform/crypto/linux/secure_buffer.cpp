// secure_buffer.hpp on Linux.
//
// Storage: a zeroed block of the C library's heap, cleared on release (secure_buffer_shared.inc). It is not locked
// in memory and not kept out of a core dump. A core dump goes to the same user, who can read the master key too
// (the key file or the Secret Service). The process never forks: xdg-open starts through posix_spawnp, which glibc
// and musl run as a CLONE_VM | CLONE_VFORK child, and the update relaunch is an exec.
//
// User-bound protection: there is no DPAPI. A blob is sealed with XChaCha20-Poly1305 under a 32-byte master key. The
// key lives in the freedesktop Secret Service (GNOME Keyring, KWallet, KeePassXC) when one is running and unlocked
// (attributes application=maicord, purpose=master-key); an earlier 0600 key file is moved into it and deleted. Without a
// usable Secret Service (none running, a locked keyring that holds no key yet and would need a prompt,
// MAICORD_SECRET_SERVICE=off) the key is kept in a file of the data directory with mode 0600 (written once, atomically,
// next to the secrets it protects), and the first use logs that. A locked keyring that holds the key gets no file in its
// place: protect and unprotect fail until it is unlocked. The file protects against another user and against a backup
// or a copied data directory that leaves the key file behind, and nothing else: unlike DPAPI the key is not bound to a
// login session, so any process of the same user can read it. Blob layout:
//     0x01 | nonce (24) | ciphertext (the plaintext's length) | tag (16)
// with the version byte followed by the caller's `entropy` as the authenticated data, so a blob opens only for the
// entropy it was sealed with, as with DPAPI.
//
// Android has the same storage and blob layout. The key file (no Secret Service there) holds the master key sealed
// by the app's Android Keystore key (src/platform/crypto/android/keystore.hpp), and the opened key stays in a secure
// buffer for the life of the process: each Keystore call crosses to the keystore service (on a phone, to its TEE).
#include "maicord/platform/crypto/secure_buffer.hpp"
#include "maicord/platform/crypto/random.hpp"
#include "maicord/platform/crypto/xchacha20_poly1305.hpp"
#include "maicord/core/data_path.hpp"
#include "maicord/core/decimal.hpp"
#include "maicord/core/heap.hpp"
#include "maicord/core/log.hpp"
#include "maicord/core/memory.hpp"
#if defined(__ANDROID__)
#include "../android/keystore.hpp"
#else
#include "maicord/platform/dbus/secret_service.hpp"
#endif
#include "maicord/os/linux/srwlock.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "maicord/sys/linux/calls.hpp"
#include "maicord/sys/linux/path.hpp"
#include "maicord/sys/linux/process.hpp"

#include "../secure_buffer_shared.inc"

namespace maicord {
namespace {

// Constants this file needs beyond sys/linux/calls.hpp.
constexpr unsigned kRenameNoReplace = 1;
constexpr u32 kErrorInvalidData = 13; // ERROR_INVALID_DATA, the Win32 number the callers log for a malformed blob

constexpr u8 kBlobVersion = 1;
constexpr u32 kNonceBytes = 24;
constexpr u32 kTagBytes = 16;
constexpr u32 kBlobOverheadBytes = 1 + kNonceBytes + kTagBytes;
constexpr u32 kMaximumEntropyBytes = 512;
#if defined(__ANDROID__)
constexpr u32 kKeyFileBytes = 4 + kKeystoreSealedBytes;
constexpr char kKeyFileMagic[4] = {'M', 'C', 'K', 'A'};
#else
constexpr u32 kKeyFileBytes = 4 + 32;
constexpr char kKeyFileMagic[4] = {'M', 'C', 'K', '1'};
#endif
constexpr u32 kPathCapacity = 1024;

SecureBufferResult invalid_input() noexcept {
    return failure(SecureBufferError::invalid_input, static_cast<u32>(kErrorInvalid));
}

SecureBufferResult no_memory() noexcept {
    return failure(SecureBufferError::allocation_failed, static_cast<u32>(kErrorNoMemory));
}

u32 error_number(long result) noexcept { return static_cast<u32>(-result); }

volatile u32 g_key_file_noted;

// Where the key lives, as UTF-8; `create` also creates the directories above it.
bool key_path(char (&path)[kPathCapacity], u32* native_error, bool create) noexcept {
    wchar_t wide[kPathCapacity];
    const DataPathResult located = data_path(wide, kPathCapacity, L"account-secret.key", create);
    if (!located.ok()) {
        *native_error = located.native_error ? located.native_error : static_cast<u32>(kErrorInvalid);
        return false;
    }
    if (path_to_utf8(wide, path, kPathCapacity) == 0) {
        *native_error = static_cast<u32>(kErrorInvalid);
        return false;
    }
    return true;
}

// Reads the key from an open file; the file holds exactly the magic and the 32 key bytes (on Android, the key sealed by
// the Keystore).
bool read_key(int file, u8 (&key)[32]) noexcept {
    u8 bytes[kKeyFileBytes + 1];
    u32 done = 0;
    for (;;) {
        const long got = sys_read(file, bytes + done, sizeof(bytes) - done);
        if (got == -kErrorInterrupted) continue;
        if (syscall_failed(got) || got == 0) break;
        done += static_cast<u32>(got);
        if (done == sizeof(bytes)) break;
    }
#if defined(__ANDROID__)
    u32 ignored = 0;
    const bool valid =
        done == kKeyFileBytes && bytes_equal(bytes, kKeyFileMagic, 4) && keystore_open(bytes + 4, key, &ignored);
#else
    const bool valid = done == kKeyFileBytes && bytes_equal(bytes, kKeyFileMagic, 4);
    if (valid) copy_bytes(key, bytes + 4, 32);
#endif
    secure_clear_bytes(bytes, sizeof(bytes));
    return valid;
}

// Writes the new key file without a window in which a reader sees a partial one: a private temporary file, then a
// link (or a no-replace rename) to the final name, which fails when another process created the key first.
// Returns 0 when this call installed `payload` (the key, or on Android the sealed key), kErrorExists when another file
// is already there, or an errno.
long install_key(const char* path, const u8 (&payload)[kKeyFileBytes - 4]) noexcept {
    char temporary[kPathCapacity + 24];
    u32 length = 0;
    while (path[length] && length < kPathCapacity) temporary[length] = path[length], ++length;
    const char suffix[] = ".tmp.";
    copy_bytes(temporary + length, suffix, sizeof(suffix) - 1);
    length += sizeof(suffix) - 1;
    length += decimal_write(temporary + length, process_id());
    temporary[length] = 0;

    // An existing temporary file is one that a crash of an earlier process with this id left (a sandbox gives the
    // same id each start): it is replaced, else no later start with that id could make the key.
    const int flags = kOpenWriteOnly | kOpenCreate | kOpenExclusive | kOpenNoFollow | kOpenCloseOnExec;
    long opened = sys_openat(kAtCurrentDirectory, temporary, flags, 0600);
    if (opened == -kErrorExists && !syscall_failed(sys_unlink(temporary)))
        opened = sys_openat(kAtCurrentDirectory, temporary, flags, 0600);
    if (syscall_failed(opened)) return -opened;
    const int file = static_cast<int>(opened);
    // The umask could only narrow the mode, but a fixed mode is not left to it.
    syscall2(kSysFchmod, file, 0600);
    u8 bytes[kKeyFileBytes];
    copy_bytes(bytes, kKeyFileMagic, 4);
    copy_bytes(bytes + 4, payload, sizeof(payload));
    u32 done = 0;
    long error = 0;
    while (done != sizeof(bytes) && !error) {
        const long wrote = sys_write(file, bytes + done, sizeof(bytes) - done);
        if (wrote == -kErrorInterrupted) continue;
        if (syscall_failed(wrote) || wrote == 0) error = syscall_failed(wrote) ? -wrote : kErrorAgain;
        else done += static_cast<u32>(wrote);
    }
    secure_clear_bytes(bytes, sizeof(bytes));
    if (!error) {
        const long synced = syscall1(kSysFsync, file);
        if (syscall_failed(synced)) error = -synced;
    }
    sys_close(file);
    if (!error) {
        long linked = syscall5(kSysLinkat, kAtCurrentDirectory, reinterpret_cast<long>(temporary), kAtCurrentDirectory,
                               reinterpret_cast<long>(path), 0);
        if (syscall_failed(linked) && -linked != kErrorExists) {
            // No hard links here (some network and mount filesystems): rename without replacing.
            linked = syscall5(kSysRenameat2, kAtCurrentDirectory, reinterpret_cast<long>(temporary),
                              kAtCurrentDirectory, reinterpret_cast<long>(path), kRenameNoReplace);
            if (!syscall_failed(linked)) return 0;
        }
        error = syscall_failed(linked) ? -linked : 0;
    }
    sys_unlink(temporary);
    return error;
}

// The master key from the key file; with `create` a missing one is made (protecting a secret), without it a missing one is
// an error (opening one, which cannot succeed under a key that did not exist). *native_error receives the errno of a
// failure.
bool file_master_key(u8 (&key)[32], u32* native_error, bool create) noexcept {
    char path[kPathCapacity];
    if (!key_path(path, native_error, create)) return false;
#if defined(__ANDROID__)
    if (__atomic_exchange_n(&g_key_file_noted, 1u, __ATOMIC_RELAXED) == 0)
        log_write(LogLevel::info, "secure_buffer", "user-bound secrets use a master key the Android Keystore seals");
#else
    if (__atomic_exchange_n(&g_key_file_noted, 1u, __ATOMIC_RELAXED) == 0) {
        log_write(LogLevel::info, "secure_buffer",
                  "user-bound secrets use a 0600 key file in the data directory: no usable Secret Service keyring");
    }
#endif
    for (u32 attempt = 0; attempt != 3; ++attempt) {
        const long opened = sys_openat(kAtCurrentDirectory, path, kOpenReadOnly | kOpenNoFollow | kOpenCloseOnExec);
        if (!syscall_failed(opened)) {
            const bool valid = read_key(static_cast<int>(opened), key);
            sys_close(static_cast<int>(opened));
            if (valid) return true;
            *native_error = kErrorInvalidData;
            return false;
        }
        if (-opened != kErrorNoEntry || !create) {
            *native_error = error_number(opened);
            return false;
        }
        const auto random = secure_random_fill({key, 32});
        if (!random.ok()) {
            *native_error = static_cast<u32>(-random.platform_status);
            return false;
        }
#if defined(__ANDROID__)
        u8 sealed[kKeystoreSealedBytes];
        if (!keystore_seal(key, sealed, native_error)) {
            secure_clear_bytes(key, 32);
            return false;
        }
        const long installed = install_key(path, sealed);
#else
        const long installed = install_key(path, key);
#endif
        if (installed == 0) {
            log_write(LogLevel::info, "secure_buffer", "created the user-bound secrets key file");
            return true;
        }
        if (installed != kErrorExists) {
            secure_clear_bytes(key, 32);
            *native_error = static_cast<u32>(installed);
            return false;
        }
        // Another process won the race: read its key.
    }
    secure_clear_bytes(key, 32);
    *native_error = static_cast<u32>(kErrorAgain);
    return false;
}

#if defined(__ANDROID__)
// The opened master key, kept for the process (see the top of the file). One thread at a time opens or makes it.
SRWLOCK g_master_lock{};
SecureBuffer g_master;

bool master_key(u8 (&key)[32], u32* native_error, bool create) noexcept {
    AcquireSRWLockExclusive(&g_master_lock);
    bool good = g_master.bytes == 32;
    if (good) copy_bytes(key, g_master.data, 32);
    else if ((good = file_master_key(key, native_error, create)) && secure_buffer_initialize(&g_master, 32).ok())
        secure_buffer_assign(&g_master, {key, 32});
    ReleaseSRWLockExclusive(&g_master_lock);
    return good;
}
#else

constexpr const char* kServiceKeyLabel = "MaiCord master key";
SRWLOCK g_service_lock{};
volatile u32 g_service_noted;

// MAICORD_SECRET_SERVICE=off keeps the key in the file (the tests, and a user who wants no keyring).
bool service_enabled() noexcept {
    const char* value = environment_get("MAICORD_SECRET_SERVICE");
    return !(value && value[0] == 'o' && value[1] == 'f' && value[2] == 'f' && value[3] == 0);
}

enum class ServiceKey : u8 {
    used,     // `key` holds the master key from the Secret Service
    none,     // the service cannot be used: the key file is the store
    missing,  // the service has no key that this call can use, and the key file must not stand in for it
};

void note_service(const char* message) noexcept {
    if (__atomic_exchange_n(&g_service_noted, 1u, __ATOMIC_RELAXED) == 0)
        log_write(LogLevel::info, "secure_buffer", message);
}

const dbus::SecretAttribute kServiceAttributes[2] = {{"application", "maicord"}, {"purpose", "master-key"}};

// Looks the key up in the Secret Service; the first-ever use stores one (a key file of the earlier version moves in
// first, so blobs sealed under it stay readable). One thread at a time, so two do not both make a key.
ServiceKey service_master_key(u8 (&key)[32], u32* native_error, bool create) noexcept {
    if (!service_enabled()) return ServiceKey::none;
    u32 length = 0;
    const dbus::SecretStatus looked = dbus::secret_lookup(kServiceAttributes, 2, key, 32, &length);
    if (looked == dbus::SecretStatus::ok && length == 32) {
        note_service("user-bound secrets use a master key in the Secret Service");
        return ServiceKey::used;
    }
    if (looked == dbus::SecretStatus::ok) {
        secure_clear_bytes(key, 32);
        log_u64(LogLevel::warning, "secure_buffer", "the Secret Service's master key has an unexpected size", length);
        return ServiceKey::none;
    }
    // A locked keyring reports the key's item as locked: the key exists. A key file would seal blobs under another key,
    // and a later start with the keyring open uses the keyring's key, so those blobs would not open.
    if (looked == dbus::SecretStatus::locked) {
        secure_clear_bytes(key, 32);
        note_service("the Secret Service is locked: user-bound secrets wait until it is unlocked");
        *native_error = static_cast<u32>(kErrorAccess);
        return ServiceKey::missing;
    }
    if (looked != dbus::SecretStatus::not_found) {
        secure_clear_bytes(key, 32);
        if (looked != dbus::SecretStatus::unavailable)
            note_service("the Secret Service cannot be used (failing): the key file is used");
        return ServiceKey::none;
    }

    // The service is there and holds no key. An earlier key file moves in.
    char path[kPathCapacity];
    u32 ignored = 0;
    if (key_path(path, &ignored, false)) {
        const long opened = sys_openat(kAtCurrentDirectory, path, kOpenReadOnly | kOpenNoFollow | kOpenCloseOnExec);
        if (!syscall_failed(opened)) {
            const bool valid = read_key(static_cast<int>(opened), key);
            sys_close(static_cast<int>(opened));
            if (!valid)
                return ServiceKey::none;  // the file path reports it
            if (dbus::secret_store(kServiceKeyLabel, kServiceAttributes, 2, key, 32) != dbus::SecretStatus::ok) {
                secure_clear_bytes(key, 32);
                return ServiceKey::none;  // the service refuses: the file stays the key
            }
            if (syscall_failed(sys_unlink(path)))
                log_write(LogLevel::warning, "secure_buffer", "the key file could not be removed after the move");
            log_write(LogLevel::info, "secure_buffer", "moved the master key from the key file into the Secret Service");
            return ServiceKey::used;
        }
    }
    if (!create) {
        *native_error = static_cast<u32>(kErrorNoEntry);
        return ServiceKey::missing;
    }
    const auto random = secure_random_fill({key, 32});
    if (!random.ok()) {
        *native_error = static_cast<u32>(-random.platform_status);
        secure_clear_bytes(key, 32);
        return ServiceKey::missing;
    }
    if (dbus::secret_store(kServiceKeyLabel, kServiceAttributes, 2, key, 32) != dbus::SecretStatus::ok) {
        secure_clear_bytes(key, 32);
        return ServiceKey::none;
    }
    // What the service holds is the key, whichever of two first launches stored last.
    u8 stored[32];
    if (dbus::secret_lookup(kServiceAttributes, 2, stored, 32, &length) == dbus::SecretStatus::ok && length == 32)
        copy_bytes(key, stored, 32);
    secure_clear_bytes(stored, sizeof(stored));
    log_write(LogLevel::info, "secure_buffer", "created the master key in the Secret Service");
    return ServiceKey::used;
}

// The master key: the Secret Service's when there is one, else the key file's.
bool master_key(u8 (&key)[32], u32* native_error, bool create) noexcept {
    AcquireSRWLockExclusive(&g_service_lock);
    const ServiceKey service = service_master_key(key, native_error, create);
    ReleaseSRWLockExclusive(&g_service_lock);
    if (service == ServiceKey::used) return true;
    if (service == ServiceKey::missing) return false;
    return file_master_key(key, native_error, create);
}
#endif

// The version byte and the entropy as one authenticated-data slice.
struct Binding {
    u8 bytes[1 + kMaximumEntropyBytes];
    u32 count;
};

bool bind(ConstSlice<u8> entropy, Binding* binding) noexcept {
    if (entropy.count > kMaximumEntropyBytes) return false;
    binding->bytes[0] = kBlobVersion;
    copy_bytes(binding->bytes + 1, entropy.data, entropy.count);
    binding->count = 1 + entropy.count;
    return true;
}

// An XChaCha key for the master key, wiped by the owner's release.
bool open_cipher(XChaChaKey* cipher, u32* native_error, bool create) noexcept {
    u8 key[32];
    if (!master_key(key, native_error, create)) return false;
    const AeadResult initialized = xchacha_initialize(cipher, {key, 32});
    secure_clear_bytes(key, sizeof(key));
    if (!initialized.ok()) {
        *native_error = static_cast<u32>(initialized.native_status);
        return false;
    }
    return true;
}

} // namespace

// The callers (plugin secrets, the startup shell key and the _block callers) give a filled plaintext and arrays of
// their own.
SecureBufferResult secure_buffer_protect_user_bound(const SecureBuffer& plaintext, ConstSlice<u8> entropy,
                                                    Slice<u8> protected_output) noexcept {
    Binding binding;
    if (!bind(entropy, &binding)) return invalid_input();
    const u32 required = plaintext.bytes + kBlobOverheadBytes;
    if (required > protected_output.count) return failure(SecureBufferError::output_too_small, 0, required);
    u32 native_error = 0;
    XChaChaKey cipher{};
    if (!open_cipher(&cipher, &native_error, true))
        return failure(SecureBufferError::protect_failed, native_error);
    u8* out = protected_output.data;
    u8* nonce = out + 1;
    u8* ciphertext = nonce + kNonceBytes;
    u8* tag = ciphertext + plaintext.bytes;
    SecureBufferResult result = success(required);
    const auto random = secure_random_fill({nonce, kNonceBytes});
    if (!random.ok()) {
        result = failure(SecureBufferError::protect_failed, static_cast<u32>(-random.platform_status));
    } else {
        const AeadResult sealed =
            xchacha_encrypt(cipher, {nonce, kNonceBytes}, {binding.bytes, binding.count},
                            {plaintext.data, plaintext.bytes}, {ciphertext, plaintext.bytes}, {tag, kTagBytes});
        if (sealed.ok()) {
            out[0] = kBlobVersion;
        } else {
            result = failure(SecureBufferError::protect_failed, static_cast<u32>(sealed.native_status));
        }
    }
    xchacha_release(&cipher);
    if (!result.ok()) secure_clear_bytes(out, required);
    return result;
}

// The callers (account profile and session store) give their own outputs and a constant header below the maximum.
SecureBufferResult secure_buffer_protect_user_bound_block(const SecureBuffer& plaintext, ConstSlice<u8> entropy,
                                                          u32 header_bytes, u32 maximum_bytes, u8** block,
                                                          u32* block_bytes) noexcept {
    *block = nullptr;
    *block_bytes = 0;
    // The blob's size is known exactly, unlike a DPAPI blob's: one allocation, one call.
    if (plaintext.bytes + kBlobOverheadBytes > maximum_bytes - header_bytes)
        return failure(SecureBufferError::output_too_small, 0, plaintext.bytes + kBlobOverheadBytes);
    const u32 capacity = plaintext.bytes + kBlobOverheadBytes;
    const u32 total = header_bytes + capacity;
    auto* bytes = static_cast<u8*>(commit_pages(total));
    if (!bytes) return failure(SecureBufferError::allocation_failed, static_cast<u32>(kErrorNoMemory));
    const SecureBufferResult result =
        secure_buffer_protect_user_bound(plaintext, entropy, Slice<u8>{bytes + header_bytes, capacity});
    if (result.ok() && result.bytes != 0) {
        *block = bytes;
        *block_bytes = total;
        return result;
    }
    secure_clear_bytes(bytes, total);
    pages_release(bytes, total);
    return result.ok() ? failure(SecureBufferError::protect_failed) : result;
}

// Every caller initializes the plaintext first and gives an entropy array. The size check below covers an empty input.
SecureBufferResult secure_buffer_unprotect_user_bound(ConstSlice<u8> protected_input, ConstSlice<u8> entropy,
                                                      SecureBuffer* plaintext) noexcept {
    Binding binding;
    if (!bind(entropy, &binding)) return invalid_input();
    if (protected_input.count <= kBlobOverheadBytes || protected_input.data[0] != kBlobVersion)
        return failure(SecureBufferError::unprotect_failed, kErrorInvalidData);
    const u32 plain_bytes = protected_input.count - kBlobOverheadBytes;
    const u8* nonce = protected_input.data + 1;
    const u8* ciphertext = nonce + kNonceBytes;
    const u8* tag = ciphertext + plain_bytes;
    u32 native_error = 0;
    XChaChaKey cipher{};
    if (!open_cipher(&cipher, &native_error, false))
        return failure(SecureBufferError::unprotect_failed, native_error);
    // Decrypted in a buffer of its own, so a wrong key, entropy or tampered blob leaves the caller's buffer as it
    // was, as DPAPI's separate output does.
    SecureBuffer opened{};
    SecureBufferResult result = secure_buffer_initialize(&opened, plain_bytes);
    if (result.ok()) {
        const AeadResult unsealed =
            xchacha_decrypt(cipher, {nonce, kNonceBytes}, {binding.bytes, binding.count}, {ciphertext, plain_bytes},
                            {tag, kTagBytes}, {opened.data, plain_bytes});
        if (unsealed.ok()) {
            opened.bytes = plain_bytes;
            result = secure_buffer_assign(plaintext, secure_buffer_view(opened));
        } else {
            result = failure(SecureBufferError::unprotect_failed,
                             unsealed.error == AeadError::authentication_failed ? kErrorInvalidData
                                                                                : static_cast<u32>(unsealed.native_status));
        }
    }
    secure_buffer_release(&opened);
    xchacha_release(&cipher);
    return result;
}

} // namespace maicord
