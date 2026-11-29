#include "maicord/core/time.hpp"
#include "maicord/protocol/http/cookie_jar.hpp"
#include "maicord/app/account/account_session_store.hpp"
#include "maicord/app/account/client_session_metadata.hpp"
#include "maicord/core/byte_order.hpp"
#include "maicord/core/memory.hpp"

#include "maicord/core/win32_kernel.hpp"

namespace maicord {
namespace {
bool rewrite_version(const wchar_t* path, u32 version) noexcept {
    HANDLE handle =
        CreateFileW(path, GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return false;
    LARGE_INTEGER offset{};
    offset.QuadPart = 8;
    u8 bytes[4]{};
    byte_store_le32(bytes, version);
    DWORD written = 0;
    const bool ok = SetFilePointerEx(handle, offset, nullptr, FILE_BEGIN) &&
                    WriteFile(handle, bytes, sizeof(bytes), &written, nullptr) && written == sizeof(bytes);
    CloseHandle(handle);
    return ok;
}
} // namespace

void test_account_session_identity(void (*check)(bool, const char*) noexcept) noexcept {
    wchar_t directory[MAX_PATH]{}, path[MAX_PATH]{};
    const DWORD directory_bytes = GetTempPathW(MAX_PATH, directory);
    const bool temporary =
        directory_bytes && directory_bytes < MAX_PATH && GetTempFileNameW(directory, L"mci", 0, path);
    check(temporary, "identity fixture creates an isolated temporary file");
    if (!temporary)
        return;
    constexpr u64 profile_id = 0x123456789abcdef0ull;
    constexpr auto session = utf8_literal("synthetic-legacy-session");
    constexpr auto url = utf8_literal("wss://127.0.0.1:1");
    // A resume state whose authenticated user is not known yet.
    GatewayUserSessionSnapshot legacy{};
    legacy.profile_id = profile_id;
    legacy.has_resume = true;
    legacy.resume.valid = true;
    legacy.resume.sequence = 42;
    legacy.resume.session_id_bytes = static_cast<u16>(session.bytes);
    legacy.resume.resume_url_bytes = static_cast<u16>(url.bytes);
    copy_bytes(legacy.resume.session_id, session.data, session.bytes);
    copy_bytes(legacy.resume.resume_url, url.data, url.bytes);
    GatewayUserSessionSnapshot unknown{};
    check(account_user_session_store_save(path, legacy).ok() &&
              account_user_session_store_load(path, profile_id, &unknown).ok() &&
              unknown.has_resume && !unknown.self_user_id && unknown.resume.sequence == 42,
          "a session can preserve an unknown identity without inventing one");
    if (!unknown.has_resume) {
        DeleteFileW(path);
        return;
    }
    GatewayUserSessionSnapshot current = legacy;
    current.self_user_id = ~u64{0};
    check(account_user_session_store_save(path, current).ok(),
          "session can be upgraded with an authenticated identity");
    GatewayUserSessionSnapshot restored{};
    check(account_user_session_store_load(path, profile_id, &restored).ok() &&
              restored.self_user_id == current.self_user_id && restored.profile_id == profile_id &&
              restored.resume.sequence == 42 && restored.has_resume,
          "v2 protected session round-trips a full-width user ID separately from the profile key");
    GatewayUserSessionSnapshot unchanged = restored;
    check(account_user_session_store_load(path, profile_id + 1, &unchanged).error ==
                  AccountSessionStoreError::format &&
              unchanged.self_user_id == restored.self_user_id &&
              unchanged.profile_id == restored.profile_id,
          "identity-bearing session retains cross-profile rejection and output atomicity");
    check(rewrite_version(path, 2) &&
              account_user_session_store_load(path, profile_id, &unchanged).error ==
                  AccountSessionStoreError::unprotect &&
              unchanged.self_user_id == restored.self_user_id,
          "changing a v4 header to v2 cannot bypass the version-bound DPAPI protection");
    check(rewrite_version(path, 1) &&
              account_user_session_store_load(path, profile_id, &unchanged).error ==
                  AccountSessionStoreError::version &&
              unchanged.self_user_id == restored.self_user_id,
          "v1 sessions, which no release wrote, fail without publishing an identity");
    check(rewrite_version(path, 99) &&
              account_user_session_store_load(path, profile_id, &unchanged).error ==
                  AccountSessionStoreError::version &&
              unchanged.self_user_id == restored.self_user_id,
          "future session formats fail without publishing an identity");
    check(account_user_session_store_save(path, current).ok(), "restore v2 fixture after tamper checks");
    GatewayUserSessionSnapshot empty{};
    empty.profile_id = profile_id;
    check(account_user_session_store_save(path, empty).ok() &&
              account_user_session_store_load(path, profile_id, &restored).ok() && !restored.has_resume &&
              !restored.self_user_id,
          "empty protected sessions do not retain an earlier authenticated identity");
    // The analytics heartbeat session persists beside (or without) resume state.
    ClientHeartbeatSession heartbeat{1'700'000'000'000ull, 1'700'000'060'000ull, {}, true};
    copy_bytes(heartbeat.uuid, "0123abcd-4567-4890-a123-456789abcdef", kGatewayUserLaunchIdBytes);
    ClientHeartbeatSession loaded{};
    check(account_user_session_store_save(path, empty, &heartbeat).ok() &&
              account_user_session_store_load(path, profile_id, &restored, &loaded).ok() &&
              !restored.has_resume && loaded.valid && loaded.created_ms == heartbeat.created_ms &&
              loaded.last_used_ms == heartbeat.last_used_ms &&
              bytes_equal(loaded.uuid, heartbeat.uuid, kGatewayUserLaunchIdBytes),
          "v3 session round-trips the heartbeat session without resume state");
    check(account_user_session_store_save(path, current, &heartbeat).ok() &&
              account_user_session_store_load(path, profile_id, &restored, &loaded).ok() &&
              restored.has_resume && restored.resume.sequence == 42 && loaded.valid &&
              account_user_session_store_load(path, profile_id, &restored).ok(),
          "the heartbeat session follows resume state and is optional to read");
    check(account_user_session_store_save(path, empty).ok() &&
              account_user_session_store_load(path, profile_id, &restored, &loaded).ok() && !loaded.valid,
          "a session saved without a heartbeat session loads none");
    // Persistent cookies are saved with the session; session cookies are not.
    static CookieJar jar, reloaded;
    const u64 now = clock_unix_milliseconds();
    const CookieRequest api{utf8_literal("discord.com"), utf8_literal("/api/v9/users/@me"), true};
    u8 cookie[kCookieHeaderMaximumBytes];
    constexpr char visitor[] = "__sdcfduid=visitor3";
    const char cookie_head[] =
        "HTTP/1.1 200 OK\r\n"
        "Set-Cookie: __sdcfduid=visitor3; Max-Age=3600; Secure; Domain=discord.com; Path=/\r\n"
        "Set-Cookie: _cfuvid=session3; Secure; SameSite=None; Path=/\r\n\r\n";
    check(cookie_jar_store_response(&jar, api, {reinterpret_cast<const u8*>(cookie_head), sizeof(cookie_head) - 1},
                                    now) == 2 &&
              account_user_session_store_save(path, current, &heartbeat, &jar).ok() &&
              account_user_session_store_load(path, profile_id, &restored, &loaded, &reloaded).ok() &&
              restored.has_resume && loaded.valid &&
              cookie_jar_header(&reloaded, api, now, {cookie, sizeof(cookie)}) == sizeof(visitor) - 1 &&
              bytes_equal(cookie, visitor, sizeof(visitor) - 1) &&
              account_user_session_store_save(path, empty, nullptr, &jar).ok() &&
              account_user_session_store_load(path, profile_id, &restored, &loaded, &reloaded).ok() &&
              !restored.has_resume && reloaded.count == 1 &&
              account_user_session_store_load(path, profile_id, &restored).ok(),
          "v4 session keeps persistent cookies encrypted beside or without resume state");
    // The periodic autosave ignores the Resume sequence (it advances with
    // every dispatch and a persisted resume is never replayed); the final
    // save at shutdown still writes it.
    AccountSessionSaveState save_state{};
    GatewayUserSessionSnapshot advanced = current;
    advanced.resume.sequence = current.resume.sequence + 100;
    GatewayUserSessionSnapshot other_identity = current;
    other_identity.self_user_id = current.self_user_id - 1;
    check(!account_session_save_state_current(save_state, current, &heartbeat, 0, false) &&
              !account_session_save_state_current(save_state, current, &heartbeat, 0, true),
          "a save state that never recorded a save is never current");
    account_session_save_state_record(&save_state, current, &heartbeat, 0);
    check(account_session_save_state_current(save_state, current, &heartbeat, 0, false) &&
              account_session_save_state_current(save_state, current, &heartbeat, 0, true) &&
              account_session_save_state_current(save_state, advanced, &heartbeat, 0, false) &&
              !account_session_save_state_current(save_state, advanced, &heartbeat, 0, true),
          "a sequence-only change skips the periodic autosave but not the final save");
    check(!account_session_save_state_current(save_state, other_identity, &heartbeat, 0, false) &&
              !account_session_save_state_current(save_state, current, nullptr, 0, false) &&
              !account_session_save_state_current(save_state, current, &heartbeat, 1, false),
          "identity, heartbeat and cookie changes still trigger the periodic autosave");
    account_session_save_state_record(&save_state, advanced, &heartbeat, 0);
    check(account_session_save_state_current(save_state, advanced, &heartbeat, 0, true) &&
              !account_session_save_state_current(save_state, current, &heartbeat, 0, true),
          "recording the final save makes the same sequence current");
    reset_value(&jar);
    reset_value(&reloaded);
    secure_clear_bytes(cookie, sizeof(cookie));
    SecureZeroMemory(&legacy, sizeof(legacy));
    SecureZeroMemory(&current, sizeof(current));
    SecureZeroMemory(&restored, sizeof(restored));
    SecureZeroMemory(&unchanged, sizeof(unchanged));
    SecureZeroMemory(&unknown, sizeof(unknown));
    check(DeleteFileW(path) != FALSE, "identity fixture cleanup removes only its temporary file");
}
} // namespace maicord
