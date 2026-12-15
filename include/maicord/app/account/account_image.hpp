#pragma once

#include "maicord/app/account/account_profile.hpp"
#include "maicord/core/data_path.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/app/shell/startup_shell.hpp"
#include "maicord/model/chat/chat_state.hpp"
#include "maicord/model/chat/read_state.hpp"
#include "maicord/model/chat/private_preview.hpp"
#include "maicord/model/user/private_channel_store.hpp"
#include "maicord/model/user/relationship_store.hpp"
#include "maicord/model/user/store.hpp"
#include "maicord/protocol/gateway/runtime.hpp"

namespace maicord {

struct MessageSnapshotCache;

// The account image (Android's instant start): beside the startup shell, sealed files per
// account hold what the first frame and the first Gateway handshake need, in the stores' own in-memory layout.
//   active.model  the chat state (guilds, channels, roles, overwrites, emojis, names), the unmatched read states, the
//                 conversations, the user cache and the friends list, with the Gateway session and sequence they equal;
//   active.pages  the retained chat pages (MessageSnapshotCache entries and pool) and the screen the user left;
//   active.icons  the encoded icons that screen shows.
// Each file is sealed with the startup shell's per-account key (the shell is read and written first, so the key is
// live): a header (magic, version, kind, profile, layout, save time, nonce, section sizes) authenticated with every
// section, and each section encrypted on its own (AES-256-GCM, nonce = base nonce with the section index) so it can be
// sealed and opened in place. A missing, foreign, stale, altered or other-layout file opens as an error and the start
// is a normal one.
enum class AccountImageKind : u8 { model = 1, pages = 2, icons = 3 };
inline constexpr u32 kAccountImageMaximumSections = 24;
inline constexpr u32 kAccountImageMaximumBytes = 16u << 20;

// A file in memory: the header, then each section's bytes and tag. Plaintext after layout and open, ciphertext after
// seal. Zero initialize; release explicitly.
struct AccountImage {
    u8* data;
    u32 capacity;
    u32 bytes;
    u32 section_count;
    u32 offsets[kAccountImageMaximumSections];
    u32 sizes[kAccountImageMaximumSections];
};

// Commits a file with sections of these sizes (zeroed) in a released image; false past kAccountImageMaximumBytes.
bool account_image_layout(AccountImage* image, ConstSlice<u32> sizes) noexcept;
inline Slice<u8> account_image_section(const AccountImage& image, u32 index) noexcept {
    return index < image.section_count ? Slice<u8>{image.data + image.offsets[index], image.sizes[index]}
                                       : Slice<u8>{};
}
// Erases and returns the pages.
void account_image_release(AccountImage* image) noexcept;
// The path of `kind` beside the account's startup shell (accounts\[slot-N\]active.shell); false when it does not fit.
// Inline: logout removes the files without the rest of the image.
inline bool account_image_path(const wchar_t* shell_path, AccountImageKind kind,
                               wchar_t (&output)[kAccountProfileMaximumPathCharacters]) noexcept {
    static constexpr const wchar_t* kNames[] = {L"model", L"pages", L"icons"};
    const u32 length = wide_length(shell_path, kAccountProfileMaximumPathCharacters);
    // "...active.shell": the five characters after the last dot name the file.
    if (length < 6 || length >= kAccountProfileMaximumPathCharacters || shell_path[length - 6] != L'.')
        return false;
    copy_bytes(output, shell_path, (length + 1) * static_cast<u32>(sizeof(wchar_t)));
    copy_bytes(output + length - 5, kNames[static_cast<u32>(kind) - 1], 5 * static_cast<u32>(sizeof(wchar_t)));
    return true;
}

// Seals a laid-out image in place with the live key and writes it atomically, without a wait on the device (as the
// shell: a file a power loss cut opens as an error). `layout` is the caller's record-layout identity: a build whose
// records differ opens the file as AccountImageError::layout.
bool account_image_save(const wchar_t* path, AccountImage* image, const StartupShellKey& key, AccountImageKind kind,
                        u64 layout, u64 saved_unix_ms) noexcept;

enum class AccountImageError : u8 {
    none,
    absent,  // no file, or unreadable
    format,  // short, oversized or malformed
    account, // saved for another account
    layout,  // another version or record layout
    tamper,  // authentication failed (or another key)
    expired, // older than kStartupShellMaximumAgeMs (or from the future)
};
// Reads the file whole and opens every section in place with the live key of profile_id. On failure the image is
// released.
AccountImageError account_image_load(const wchar_t* path, AccountImageKind kind, u64 profile_id, u64 layout,
                                     u64 now_unix_ms, const StartupShellKey& key, AccountImage* image) noexcept;

// The model image's stores: the chat state (with its bound read states and conversations), the user cache (each user's
// platform status and look with it: server tag, name style, decoration, nameplate), the friends list and the
// conversations' last-message previews (each null without one; both captured only: the app restores them from
// account_model_relationships and account_model_previews). Activities and custom status lines, which are presence,
// are not kept. `notifications` writes the notification settings' bytes (to its output when that is not null) and
// returns their count; null without them (captured only: the app restores them from account_model_notifications).
struct AccountModelStores {
    ChatStateStore* state;
    UserStore* users;
    const RelationshipStore* relationships;
    const PrivatePreviewStore* previews;
    u32 (*notifications)(u8* output) noexcept;
};

// What the model equals: the Gateway session a RESUME from the image continues.
struct AccountModelSession {
    // The Gateway session and, in resume.sequence, the last sequence the stores applied; invalid for a model without
    // a session.
    GatewayResumeState resume;
    // When that sequence was the session's last (Unix ms).
    u64 sequence_unix_ms;
    // The status the session published (GatewayUserStatus + 1), zero when the Gateway did not confirm one: a RESUME
    // continues it without READY's settings.
    u8 self_status;
};
// RESUME from the image: its session is valid and its sequence under 180 s old at now.
inline constexpr u64 kAccountModelResumeMs = 180'000;
constexpr bool account_model_resumable(const AccountModelSession& session, u64 now_unix_ms) noexcept {
    return session.resume.valid && session.resume.sequence && session.sequence_unix_ms <= now_unix_ms &&
           now_unix_ms - session.sequence_unix_ms < kAccountModelResumeMs;
}
// The session an opened model equals and its account, without restoring it (the Gateway's RESUME offer).
bool account_model_session(const AccountImage& image, AccountModelSession* session, u64* self_user_id) noexcept;
// The model's record-layout identity (account_image_save's `layout`).
u64 account_model_layout() noexcept;
// Lays out and fills `image` from the stores (memcpy of their used prefixes); false when the image cannot be committed.
bool account_model_capture(const AccountModelStores& stores, const AccountModelSession& session,
                           AccountImage* image) noexcept;
// Replaces the stores' content with an opened model: commits their backing for its counts, copies each section into
// place and keeps every binding (pointers, capacities, callbacks, committed ranges) of the live stores. Every view
// revision advances. False (stores unchanged) for a model whose counts or sizes do not fit these stores.
bool account_model_restore(const AccountImage& image, const AccountModelStores& stores,
                           AccountModelSession* session) noexcept;
// An opened model's friends list (sorted as the store keeps it): a RESUME from the image replays only what changed
// since, so the list and its presences come from here. Empty without one.
ConstSlice<RelationshipRecord> account_model_relationships(const AccountImage& image) noexcept;
// An opened model's conversation previews (model/chat/private_preview.hpp, in channel order): a resumed start shows
// each conversation's last message in its first frame. Empty without them.
ConstSlice<PrivatePreview> account_model_previews(const AccountImage& image) noexcept;
// An opened model's notification settings, the bytes AccountModelStores::notifications wrote: a RESUME brings no
// READY, so the session's notifications follow them. Empty without them.
ConstSlice<u8> account_model_notifications(const AccountImage& image) noexcept;

// The pages image: the retained chat pages and the screen the user left (the touch shell's page, 0 for Home).
u64 account_pages_layout() noexcept;
bool account_pages_capture(const MessageSnapshotCache& cache, u8 page, AccountImage* image) noexcept;
// Replaces the cache's entries and pool with an opened image's; false (cache emptied) when they do not fit.
bool account_pages_restore(const AccountImage& image, MessageSnapshotCache* cache, u8* page) noexcept;

}
