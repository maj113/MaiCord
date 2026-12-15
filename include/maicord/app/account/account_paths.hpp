#pragma once

#include "maicord/app/account/account_profile.hpp"
#include "maicord/core/data_path.hpp"
#include "maicord/core/memory.hpp"

namespace maicord {

struct AccountPaths {
    wchar_t application_directory[kAccountProfileMaximumPathCharacters];
    wchar_t account_directory[kAccountProfileMaximumPathCharacters];
    wchar_t profile[kAccountProfileMaximumPathCharacters];
    wchar_t session[kAccountProfileMaximumPathCharacters];
    wchar_t drafts[kAccountProfileMaximumPathCharacters];
    wchar_t shell[kAccountProfileMaximumPathCharacters];
};

enum class AccountPathsError : u8 { none, invalid_input, environment, capacity, directory };

struct AccountPathsResult {
    u32 native_error;
    AccountPathsError error;

    constexpr bool ok() const noexcept { return error == AccountPathsError::none; }
};

// Saved accounts live in slots. Slot 0 is the original single-account layout
// (accounts\active.*), so an existing profile keeps working unmoved; slot N
// is accounts\slot-N\active.*. Every slot has the same canonical file names.
inline constexpr u32 kAccountPathsSlotCount = 8;

// Builds the canonical per-user paths for slot without touching the filesystem.
AccountPathsResult account_paths_build_slot(const wchar_t* local_application_data, u32 slot,
                                            AccountPaths* paths) noexcept;
// Resolves the process's selected slot (0 until the account inventory selects one).
AccountPathsResult account_paths_resolve(AccountPaths* paths) noexcept;
AccountPathsResult account_paths_resolve_slot(u32 slot, AccountPaths* paths) noexcept;
// Main-thread selection of a valid slot; resolve() follows it.
void account_paths_select_slot(u32 slot) noexcept;
u32 account_paths_selected_slot() noexcept;

// Login/logout owns directory creation. Startup does not create account state
// before the user reaches the in-process login flow.
AccountPathsResult account_paths_ensure_directories(const AccountPaths& paths) noexcept;

// The account's settings-proto/2 copy beside its startup shell (accounts\[slot-N\]active.frecency; settings_proto.hpp's
// frecency_copy_encode). Logout and the removal of a saved account delete it with the account's files. False when
// the path does not fit.
inline bool account_paths_frecency(const AccountPaths& paths,
                                   wchar_t (&output)[kAccountProfileMaximumPathCharacters]) noexcept {
    static constexpr wchar_t kName[] = L"frecency";
    constexpr u32 kNameCharacters = sizeof(kName) / sizeof(wchar_t);
    const u32 length = wide_length(paths.shell, kAccountProfileMaximumPathCharacters);
    // "...active.shell": the name after the last dot is the file's (an unended shell path does not fit).
    if (length < 6 || paths.shell[length - 6] != L'.' ||
        length - 5 + kNameCharacters > kAccountProfileMaximumPathCharacters)
        return false;
    copy_bytes(output, paths.shell, (length - 5) * static_cast<u32>(sizeof(wchar_t)));
    copy_bytes(output + length - 5, kName, static_cast<u32>(sizeof(kName)));
    return true;
}

}
