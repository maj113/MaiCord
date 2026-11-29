#include "maicord/app/account/account_session_store.hpp"
#include "maicord/core/hash.hpp"
#include "maicord/app/account/client_session_metadata.hpp"
#include "maicord/core/byte_order.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/time.hpp"


namespace maicord {
namespace {

inline constexpr u8 kMagic[8] = {'M', 'A', 'I', 'C', 'U', 'S', 'E', 'S'};
inline constexpr u32 kHeaderBytes = 40;
inline constexpr u32 kPayloadHeaderBytes = 40;
inline constexpr u32 kFlagResume = 1u << 0;
inline constexpr u32 kFlagHeartbeat = 1u << 1;
inline constexpr u32 kFlagCookies = 1u << 2;
inline constexpr u32 kKnownFlags = kFlagResume | kFlagHeartbeat | kFlagCookies;
// Created and last-used times, then the UUID, after the resume strings.
inline constexpr u32 kHeartbeatBytes = 16 + kGatewayUserLaunchIdBytes;
// Last, the persistent cookies: their length, then their record.
inline constexpr u32 kPayloadCapacity = kPayloadHeaderBytes + kGatewaySessionIdCapacity - 1 +
                                        kGatewayResumeUrlCapacity - 1 + kHeartbeatBytes + 4 +
                                        kCookieJarPersistentMaximumBytes;

AccountFileResult failure(AccountFileError error) noexcept {
    return AccountFileResult{0, 0, error};
}

bool snapshot_valid(const GatewayUserSessionSnapshot& snapshot) noexcept {
    return snapshot.profile_id != 0 && ((snapshot.has_resume && gateway_resume_validate(snapshot.resume)) ||
                                        (!snapshot.has_resume && !snapshot.resume.valid));
}

// The caller's buffer is zeroed: bytes 24..32 stay zero.
void make_entropy(u64 profile_id, u32 flags, u32 version, u8 (&output)[kAccountFileEntropyBytes]) noexcept {
    copy_bytes(output, kMagic, sizeof(kMagic));
    byte_store_le32(output + 8, version);
    byte_store_le32(output + 12, flags);
    byte_store_le64(output + 16, profile_id);
}

u32 store_flags(const GatewayUserSessionSnapshot& snapshot, const ClientHeartbeatSession* heartbeat,
                bool cookies) noexcept {
    return (snapshot.has_resume ? kFlagResume : 0) | (heartbeat ? kFlagHeartbeat : 0) |
           (cookies ? kFlagCookies : 0);
}

bool encode(const GatewayUserSessionSnapshot& snapshot, const ClientHeartbeatSession* heartbeat,
            CookieJar* cookies, SecureBuffer* payload, u32* flags_output) noexcept {
    if (!secure_buffer_initialize(payload, kPayloadCapacity).ok())
        return false;
    const u32 session_bytes = snapshot.has_resume ? snapshot.resume.session_id_bytes : 0;
    const u32 url_bytes = snapshot.has_resume ? snapshot.resume.resume_url_bytes : 0;
    u32 bytes = kPayloadHeaderBytes + session_bytes + url_bytes + (heartbeat ? kHeartbeatBytes : 0);
    const u32 cookie_bytes =
        cookie_jar_has_persistent(cookies, nullptr)
            ? cookie_jar_encode_persistent(cookies, clock_unix_milliseconds(),
                                           {payload->data + bytes + 4, kCookieJarPersistentMaximumBytes})
            : 0;
    const u32 flags = store_flags(snapshot, heartbeat, cookie_bytes != 0);
    if (cookie_bytes) {
        byte_store_le32(payload->data + bytes, cookie_bytes);
        bytes += 4 + cookie_bytes;
    }
    *flags_output = flags;
    byte_store_le32(payload->data, kUserAccountSessionStoreVersion);
    byte_store_le32(payload->data + 4, flags);
    byte_store_le64(payload->data + 8, snapshot.profile_id);
    byte_store_le64(payload->data + 16, snapshot.has_resume ? snapshot.resume.sequence : 0);
    byte_store_le32(payload->data + 24, session_bytes);
    byte_store_le32(payload->data + 28, url_bytes);
    byte_store_le64(payload->data + 32, snapshot.self_user_id);
    copy_bytes(payload->data + kPayloadHeaderBytes, snapshot.resume.session_id, session_bytes);
    copy_bytes(payload->data + kPayloadHeaderBytes + session_bytes, snapshot.resume.resume_url, url_bytes);
    if (heartbeat) {
        u8* record = payload->data + kPayloadHeaderBytes + session_bytes + url_bytes;
        byte_store_le64(record, heartbeat->created_ms);
        byte_store_le64(record + 8, heartbeat->last_used_ms);
        copy_bytes(record + 16, heartbeat->uuid, kGatewayUserLaunchIdBytes);
    }
    payload->bytes = bytes;
    return true;
}

// Fills the caller's zeroed snapshot and heartbeat. The caller drops them when this fails.
bool decode(const SecureBuffer& payload, u64 expected_profile_id, u32 expected_flags, u32 version,
            GatewayUserSessionSnapshot* snapshot, ClientHeartbeatSession* heartbeat,
            CookieJar* cookies) noexcept {
    const u32 heartbeat_bytes = (expected_flags & kFlagHeartbeat) ? kHeartbeatBytes : 0;
    const bool has_cookies = (expected_flags & kFlagCookies) != 0;
    if (payload.bytes < kPayloadHeaderBytes || byte_load_le32(payload.data) != version ||
        byte_load_le32(payload.data + 4) != expected_flags ||
        byte_load_le64(payload.data + 8) != expected_profile_id || (heartbeat_bytes && version < 3) ||
        (has_cookies && version < 4)) {
        return false;
    }
    const u32 session_bytes = byte_load_le32(payload.data + 24);
    const u32 url_bytes = byte_load_le32(payload.data + 28);
    const u64 cookie_offset = u64{kPayloadHeaderBytes} + session_bytes + url_bytes + heartbeat_bytes;
    const u32 cookie_bytes =
        has_cookies && cookie_offset + 4 <= payload.bytes ? byte_load_le32(payload.data + cookie_offset) : 0;
    if (session_bytes >= kGatewaySessionIdCapacity || url_bytes >= kGatewayResumeUrlCapacity ||
        (has_cookies && (!cookie_bytes || cookie_bytes > kCookieJarPersistentMaximumBytes)) ||
        cookie_offset + (has_cookies ? 4ull + cookie_bytes : 0) != payload.bytes) {
        return false;
    }
    ClientHeartbeatSession& restored = *heartbeat;
    if (heartbeat_bytes) {
        const u8* record = payload.data + kPayloadHeaderBytes + session_bytes + url_bytes;
        restored.created_ms = byte_load_le64(record);
        restored.last_used_ms = byte_load_le64(record + 8);
        copy_bytes(restored.uuid, record + 16, kGatewayUserLaunchIdBytes);
        restored.valid = true;
        if (!client_heartbeat_session_valid(restored))
            return false;
    }
    GatewayUserSessionSnapshot& decoded = *snapshot;
    decoded.profile_id = expected_profile_id;
    decoded.self_user_id = byte_load_le64(payload.data + 32);
    if ((expected_flags & kFlagResume) != 0) {
        if (session_bytes == 0 || url_bytes == 0) {
            return false;
        }
        decoded.resume.valid = true;
        decoded.resume.sequence = byte_load_le64(payload.data + 16);
        decoded.resume.session_id_bytes = static_cast<u16>(session_bytes);
        decoded.resume.resume_url_bytes = static_cast<u16>(url_bytes);
        copy_bytes(decoded.resume.session_id, payload.data + kPayloadHeaderBytes, session_bytes);
        copy_bytes(decoded.resume.resume_url, payload.data + kPayloadHeaderBytes + session_bytes,
                   url_bytes);
        decoded.has_resume = true;
        if (!gateway_resume_validate(decoded.resume)) {
            return false;
        }
    } else if (session_bytes != 0 || url_bytes != 0 || byte_load_le64(payload.data + 16) != 0) {
        return false;
    }
    return !has_cookies || !cookies ||
           cookie_jar_decode_persistent(cookies, {payload.data + cookie_offset + 4, cookie_bytes},
                                        clock_unix_milliseconds());
}

struct HeaderCheck {
    u64 profile_id;
    u32 flags, version;
};

// Version 2 (0.2.0 to 0.4.0) is still read: a saved account untouched since then keeps that file. The profile id is
// at 24, the flags at 32, and 36..40 is zero.
AccountFileError check_header(ConstSlice<u8> file, void* context, u8 (&entropy)[kAccountFileEntropyBytes]) noexcept {
    auto* header = static_cast<HeaderCheck*>(context);
    header->version = byte_load_le32(file.data + 8);
    if (header->version < 2 || header->version > kUserAccountSessionStoreVersion)
        return AccountFileError::version;
    header->flags = byte_load_le32(file.data + 32);
    if (!bytes_equal(file.data, kMagic, sizeof(kMagic)) || byte_load_le64(file.data + 24) != header->profile_id ||
        (header->flags & ~kKnownFlags) != 0 || byte_load_le32(file.data + 36) != 0)
        return AccountFileError::format;
    make_entropy(header->profile_id, header->flags, header->version, entropy);
    return AccountFileError::none;
}

} // namespace

AccountFileResult account_user_session_store_save(
    const wchar_t* path, const GatewayUserSessionSnapshot& snapshot,
    const ClientHeartbeatSession* heartbeat, CookieJar* cookies) noexcept {
    if (!snapshot_valid(snapshot))
        return failure(AccountFileError::invalid_input);
    SecureBuffer payload{};
    u32 flags = 0;
    if (!encode(snapshot, heartbeat, cookies, &payload, &flags)) {
        secure_buffer_release(&payload);
        return failure(AccountFileError::memory);
    }
    u8 entropy[kAccountFileEntropyBytes]{};
    make_entropy(snapshot.profile_id, flags, kUserAccountSessionStoreVersion, entropy);
    u8 header[kHeaderBytes]{};
    copy_bytes(header, kMagic, sizeof(kMagic));
    byte_store_le32(header + 8, kUserAccountSessionStoreVersion);
    byte_store_le32(header + 12, kHeaderBytes);
    byte_store_le64(header + 24, snapshot.profile_id);
    byte_store_le32(header + 32, flags);
    const AccountFileResult saved = account_file_save(path, ConstSlice<u8>{header, kHeaderBytes}, payload, entropy,
                                                      kAccountSessionStoreMaximumFileBytes);
    secure_buffer_release(&payload);
    return saved;
}

AccountFileResult account_user_session_store_load(const wchar_t* path, u64 expected_profile_id,
                                                  GatewayUserSessionSnapshot* snapshot,
                                                  ClientHeartbeatSession* heartbeat, CookieJar* cookies) noexcept {
    if (expected_profile_id == 0)
        return failure(AccountFileError::invalid_input);
    HeaderCheck header{expected_profile_id, 0, 0};
    SecureBuffer payload{};
    AccountFileResult loaded = account_file_load(path, kHeaderBytes, kAccountSessionStoreMaximumFileBytes,
                                                 kPayloadCapacity, check_header, &header, &payload);
    if (!loaded.ok())
        return loaded;
    GatewayUserSessionSnapshot decoded{};
    ClientHeartbeatSession restored{};
    const bool valid =
        decode(payload, expected_profile_id, header.flags, header.version, &decoded, &restored, cookies);
    secure_buffer_release(&payload);
    if (!valid)
        return failure(AccountFileError::format);
    *snapshot = decoded;
    if (heartbeat)
        *heartbeat = restored;
    return loaded;
}

namespace {

template <typename T> u64 hash_value(u64 hash, const T& value) noexcept {
    return hash64_bytes(hash, &value, static_cast<u32>(sizeof(value)));
}

// Everything a save writes except the Resume sequence.
u64 save_fingerprint(const GatewayUserSessionSnapshot& snapshot, const ClientHeartbeatSession* heartbeat,
                     u32 cookie_revision) noexcept {
    u64 hash = hash_value(kHash64Seed, cookie_revision);
    if (heartbeat) {
        hash = hash_value(hash, heartbeat->created_ms);
        hash = hash_value(hash, heartbeat->last_used_ms);
        hash = hash64_bytes(hash, heartbeat->uuid, kGatewayUserLaunchIdBytes);
    }
    hash = hash_value(hash, snapshot.profile_id);
    hash = hash_value(hash, snapshot.self_user_id);
    hash = hash_value(hash, snapshot.has_resume);
    if (snapshot.has_resume) {
        hash = hash_value(hash, snapshot.resume.session_id_bytes);
        hash = hash64_bytes(hash, snapshot.resume.session_id, snapshot.resume.session_id_bytes);
        hash = hash_value(hash, snapshot.resume.resume_url_bytes);
        hash = hash64_bytes(hash, snapshot.resume.resume_url, snapshot.resume.resume_url_bytes);
    }
    return hash;
}

u64 save_sequence(const GatewayUserSessionSnapshot& snapshot) noexcept {
    return snapshot.has_resume ? snapshot.resume.sequence : 0;
}

} // namespace

bool account_session_save_state_current(const AccountSessionSaveState& state,
                                        const GatewayUserSessionSnapshot& snapshot,
                                        const ClientHeartbeatSession* heartbeat, u32 cookie_revision,
                                        bool include_sequence) noexcept {
    return state.known && state.fingerprint == save_fingerprint(snapshot, heartbeat, cookie_revision) &&
           (!include_sequence || state.sequence == save_sequence(snapshot));
}

void account_session_save_state_record(AccountSessionSaveState* state,
                                       const GatewayUserSessionSnapshot& snapshot,
                                       const ClientHeartbeatSession* heartbeat, u32 cookie_revision) noexcept {
    state->fingerprint = save_fingerprint(snapshot, heartbeat, cookie_revision);
    state->sequence = save_sequence(snapshot);
    state->known = true;
}

} // namespace maicord
