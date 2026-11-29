#pragma once

#include "maicord/platform/crypto/secure_buffer.hpp"

namespace maicord {

inline constexpr u32 kAccountProfileVersion = 2;
inline constexpr u32 kAccountProfileMaximumCredentialBytes = 2 * 1024;
inline constexpr u32 kAccountProfileMaximumFileBytes = 64 * 1024;
inline constexpr u32 kAccountProfileMaximumPathCharacters = 1024;

struct AccountProfileMetadata {
    u64 profile_id;
};

struct AccountProfile {
    SecureBuffer credential;
    AccountProfileMetadata metadata;
};

// The result of saving or loading one of the account's sealed files (the profile and the session).
enum class AccountFileError : u8 {
    none,
    invalid_input,
    memory,
    open,
    size,
    read,
    format,
    version,
    protect,
    unprotect,
    write,
    flush,
    commit,
};

struct AccountFileResult {
    u32 bytes;
    u32 native_error;
    AccountFileError error;

    constexpr bool ok() const noexcept {
        return error == AccountFileError::none;
    }
};

// A sealed file is the format's header, then the plaintext sealed by secure_buffer_protect_user_bound under
// kAccountFileEntropyBytes of entropy taken from the header. Every header starts with the 8-byte magic, the version
// (bytes 8..12), the header's size (12..16), the file's size (16..20) and the sealed part's size (20..24).
inline constexpr u32 kAccountFileEntropyBytes = 32;
// Seals plaintext behind a copy of header, fills in the two sizes and replaces path through a sibling `.new` file
// (file_persistence_write_atomic). A file over maximum_bytes fails with protect.
AccountFileResult account_file_save(const wchar_t* path, ConstSlice<u8> header, const SecureBuffer& plaintext,
                                    const u8 (&entropy)[kAccountFileEntropyBytes], u32 maximum_bytes) noexcept;
// Checks a header read whole: the version first (version), then the format's own fields (format); writes the entropy
// into the zeroed array. The file holds at least header_bytes.
using AccountFileCheck = AccountFileError (*)(ConstSlice<u8> file, void* context,
                                              u8 (&entropy)[kAccountFileEntropyBytes]) noexcept;
// Reads path (header_bytes to maximum_bytes), checks its header and opens the sealed part into plaintext, which this
// initializes with capacity bytes; on failure plaintext holds nothing.
AccountFileResult account_file_load(const wchar_t* path, u32 header_bytes, u32 maximum_bytes, u32 capacity,
                                    AccountFileCheck check, void* context, SecureBuffer* plaintext) noexcept;

// The caller-supplied path is the only persistence target; the save is atomic. Version and profile ID are the
// sealing entropy. Version 2 is normal-user-only and rejects the application-token envelope.
AccountFileResult account_profile_save(const wchar_t* path, const AccountProfileMetadata& metadata,
                                       const SecureBuffer& credential) noexcept;
AccountFileResult account_profile_load(const wchar_t* path, AccountProfile* profile) noexcept;
void account_profile_release(AccountProfile* profile) noexcept;

} // namespace maicord
