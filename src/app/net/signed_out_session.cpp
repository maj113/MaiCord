#include "maicord/app/net/signed_out_session.hpp"

#include "maicord/app/account/account_profile.hpp"
#include "maicord/app/net/file_persistence.hpp"
#include "maicord/core/data_path.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/win32_kernel.hpp"
#include "maicord/protocol/http/rest.hpp"

namespace maicord {
namespace {

struct SignedOutSession {
    CookieJar cookies;
    SrwLock lock;
    // The account that signed in and has not yet adopted the cookies.
    u64 signed_in_profile;
    u32 fingerprint_bytes;
    // The login page's own requests went out (or were attempted) since the last sign-in.
    bool page_loaded;
    // The add-account sign-in shows.
    bool add_account;
    char fingerprint[kRestUserFingerprintMaximumBytes];
};

SignedOutSession g_signed_out;

struct InstallationId {
    SrwLock lock;
    u32 bytes;
    // installation_id_load ran: adoptions are written to the file.
    bool persisted;
    char id[kRestUserInstallationMaximumBytes];
};

InstallationId g_installation;

constexpr const wchar_t* kInstallationIdFile = L"accounts\\installation-id";

bool installation_id_valid(Utf8View id) noexcept {
    if (!id.data || !id.bytes || id.bytes > kRestUserInstallationMaximumBytes)
        return false;
    for (u32 i = 0; i < id.bytes; ++i)
        if (id.data[i] < 0x21 || id.data[i] > 0x7E)
            return false;
    return true;
}

} // namespace

CookieJar* signed_out_cookies() noexcept {
    return &g_signed_out.cookies;
}

u32 signed_out_fingerprint(Slice<char> output) noexcept {
    AcquireSRWLockShared(g_signed_out.lock.native());
    const u32 bytes = output.data && output.count >= g_signed_out.fingerprint_bytes ? g_signed_out.fingerprint_bytes : 0;
    copy_bytes(output.data, g_signed_out.fingerprint, bytes);
    ReleaseSRWLockShared(g_signed_out.lock.native());
    return bytes;
}

bool signed_out_set_fingerprint(Utf8View fingerprint) noexcept {
    if (!fingerprint.data || !fingerprint.bytes || fingerprint.bytes > kRestUserFingerprintMaximumBytes)
        return false;
    AcquireSRWLockExclusive(g_signed_out.lock.native());
    copy_bytes(g_signed_out.fingerprint, fingerprint.data, fingerprint.bytes);
    g_signed_out.fingerprint_bytes = fingerprint.bytes;
    ReleaseSRWLockExclusive(g_signed_out.lock.native());
    return true;
}

bool signed_out_claim_page_load() noexcept {
    AcquireSRWLockExclusive(g_signed_out.lock.native());
    const bool first = !g_signed_out.page_loaded && !g_signed_out.add_account;
    if (first)
        g_signed_out.page_loaded = true;
    ReleaseSRWLockExclusive(g_signed_out.lock.native());
    return first;
}

void signed_out_set_add_account(bool add_account) noexcept {
    AcquireSRWLockExclusive(g_signed_out.lock.native());
    g_signed_out.add_account = add_account;
    ReleaseSRWLockExclusive(g_signed_out.lock.native());
}

bool signed_out_add_account() noexcept {
    AcquireSRWLockShared(g_signed_out.lock.native());
    const bool add_account = g_signed_out.add_account;
    ReleaseSRWLockShared(g_signed_out.lock.native());
    return add_account;
}

void signed_out_signed_in(u64 profile_id) noexcept {
    AcquireSRWLockExclusive(g_signed_out.lock.native());
    secure_clear_bytes(g_signed_out.fingerprint, sizeof(g_signed_out.fingerprint));
    g_signed_out.fingerprint_bytes = 0;
    g_signed_out.page_loaded = false;
    g_signed_out.signed_in_profile = profile_id;
    ReleaseSRWLockExclusive(g_signed_out.lock.native());
}

bool signed_out_adopt_cookies(u64 profile_id, CookieJar* jar) noexcept {
    AcquireSRWLockExclusive(g_signed_out.lock.native());
    const bool adopt = jar && profile_id && g_signed_out.signed_in_profile == profile_id;
    if (adopt)
        g_signed_out.signed_in_profile = 0;
    ReleaseSRWLockExclusive(g_signed_out.lock.native());
    // The browser profile carries on: the signed-out page keeps its cookies too.
    if (adopt)
        cookie_jar_copy(jar, &g_signed_out.cookies);
    return adopt;
}

void installation_id_load() noexcept {
    wchar_t path[kAccountProfileMaximumPathCharacters];
    char stored[kRestUserInstallationMaximumBytes];
    AcquireSRWLockExclusive(g_installation.lock.native());
    if (!g_installation.persisted && data_path(path, kAccountProfileMaximumPathCharacters, kInstallationIdFile).ok()) {
        g_installation.persisted = true;
        const FileReadResult read = file_persistence_read_file(path, {reinterpret_cast<u8*>(stored), sizeof(stored)});
        if (!g_installation.bytes && read.ok() && installation_id_valid({stored, read.bytes})) {
            copy_bytes(g_installation.id, stored, read.bytes);
            g_installation.bytes = read.bytes;
        }
    }
    ReleaseSRWLockExclusive(g_installation.lock.native());
}

u32 installation_id_copy(Slice<char> output) noexcept {
    AcquireSRWLockShared(g_installation.lock.native());
    const u32 bytes = output.data && output.count >= g_installation.bytes ? g_installation.bytes : 0;
    copy_bytes(output.data, g_installation.id, bytes);
    ReleaseSRWLockShared(g_installation.lock.native());
    return bytes;
}

bool installation_id_adopt(Utf8View id) noexcept {
    if (!installation_id_valid(id))
        return false;
    AcquireSRWLockExclusive(g_installation.lock.native());
    const bool adopt = g_installation.bytes == 0;
    if (adopt) {
        copy_bytes(g_installation.id, id.data, id.bytes);
        g_installation.bytes = id.bytes;
    }
    const bool persist = adopt && g_installation.persisted;
    ReleaseSRWLockExclusive(g_installation.lock.native());
    // The ID never changes once held, so the file is written outside the lock.
    wchar_t path[kAccountProfileMaximumPathCharacters];
    const DataPathResult built =
        persist ? data_path(path, kAccountProfileMaximumPathCharacters, kInstallationIdFile, true) : DataPathResult{};
    if (persist && built.ok())
        file_persistence_write_atomic(path, built.length, {reinterpret_cast<const u8*>(id.data), id.bytes});
    return adopt;
}

} // namespace maicord
