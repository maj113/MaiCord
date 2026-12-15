#pragma once
#include "maicord/model/user/relationship_store.hpp"

namespace maicord {
enum class RestMethod : u8;
struct JsonIndexedDocument;
inline constexpr u64 kRelationshipsRouteId = 0x52454C4154494F4Eull;
inline constexpr u32 kRelationshipUsernameMaximumBytes = 32;
// A friend nickname: 1-32 characters (PATCH /users/@me/relationships/{id}).
inline constexpr u32 kRelationshipNicknameMaximumCodepoints = 32;
// A friend request's personal note: up to 120 characters on one line (POST /users/@me/relationships `note`).
inline constexpr u32 kRelationshipNoteMaximumCodepoints = 120;
inline constexpr u32 kRelationshipNoteMaximumBytes = 4 * kRelationshipNoteMaximumCodepoints;
// A request's text argument: the username, then optionally a line feed and the note.
inline constexpr u32 kRelationshipRequestTextMaximumBytes =
    kRelationshipUsernameMaximumBytes + 1 + kRelationshipNoteMaximumBytes;
// The largest body a relationship operation writes (a request whose note is all escaped quotes).
inline constexpr u32 kRelationshipBodyMaximumBytes = 2 * kRelationshipNoteMaximumBytes + 96;
inline constexpr u32 kRelationshipsMaximumBytes = 4u * 1024u * 1024u;
// `request` sends the text argument's username and note; `nickname` sets a friend's nickname from it (empty text
// clears it).
enum class RelationshipOperation : u8 { list, request, accept, remove, block, accept_stranger,
    ignore, unignore, clear_incoming, clear_hidden, nickname };
enum class RelationshipEvent : u8 { add, remove, update };
enum class RelationshipWriteError : u8 { none, invalid_input, output_too_small };
using RelationshipWriteResult = ByteResult<RelationshipWriteError>;
RestMethod relationship_method(RelationshipOperation operation) noexcept;
RelationshipWriteResult write_relationship_target(RelationshipOperation operation, u64 user_id, Slice<u8> output) noexcept;
RelationshipWriteResult write_relationship_body(RelationshipOperation operation, Utf8View username, Slice<u8> output) noexcept;
// The place in the client where a relationship change starts. The official client names it in the
// X-Context-Properties header (base64 JSON {"location":...}). It sends "Friends" when a Friends row accepts,
// declines, cancels or removes, and "Spam requests modal" when the spam requests dialog accepts or declines.
enum class RelationshipLocation : u8 { none, friends, spam_requests };
// Writes the X-Context-Properties header line of `location`; none writes nothing.
RelationshipWriteResult write_relationship_context(RelationshipLocation location, Slice<u8> output) noexcept;
struct RelationshipUser {
    u64 id;
    u16 username_bytes, display_name_bytes;
    u8 avatar_bytes;
    bool avatar_seen;
    char username[kUserDisplayNameMaximumBytes];
    char display_name[kUserDisplayNameMaximumBytes];
    char avatar[kUserAvatarHashMaximumBytes];
};
static_assert(sizeof(RelationshipUser) == 304);
static_assert(offsetof(RelationshipUser, avatar_seen) == 13);
struct RelationshipMutation {
    RelationshipRecord record;
    RelationshipUser user;
    bool preserve_nickname;
#if defined(MAICORD_TOUCH_SHELL)
    // RELATIONSHIP_ADD's should_notify: Android tells the user of the new relationship (a request, an accept).
    bool should_notify;
#endif
};
static_assert(sizeof(RelationshipMutation) == 464);
static_assert(offsetof(RelationshipMutation, record) == 0);
static_assert(offsetof(RelationshipMutation, user) == 152);
static_assert(offsetof(RelationshipMutation, preserve_nickname) == 456);
#if defined(MAICORD_TOUCH_SHELL)
static_assert(offsetof(RelationshipMutation, should_notify) == 457);
#endif
enum class RelationshipsDecodeError : u8 { none, invalid_input, scan, json, record, capacity, duplicate, store };
struct RelationshipsDecodeResult {
    RelationshipsDecodeError error;
    constexpr bool ok() const noexcept { return error == RelationshipsDecodeError::none; }
};
RelationshipsDecodeResult relationship_decode_record(Utf8View input,
    Slice<u32> structural_scratch, RelationshipEvent event, RelationshipMutation* output) noexcept;
RelationshipStoreResult relationship_apply_decoded(RelationshipStore* store,
    RelationshipEvent event, const RelationshipMutation& mutation) noexcept;
// Optional storage hook: called with the array's record count for the candidate
// rows (active=false), then after full validation with max(new count, previous
// count) for the active rows, so a shrinking snapshot can clear its old tail. It may
// grow storage but must not change pointers, counts or row data. If it rejects, the
// active rows, count and revision are unchanged.
struct RelationshipsAdmission {
    void* context;
    bool (*admit)(void* context, u32 record_count, bool active) noexcept;
};
// Parses a complete REST/READY relationships array into caller scratch, sorts,
// rejects duplicate IDs and only then replaces the active rows. Every embedded user is validated; user
// names reach the user store through relationships_hydrate. On success `indexed` (when not null) receives the
// validated array's index in the scratch.
RelationshipsDecodeResult relationships_replace(RelationshipStore* store, Utf8View input,
    Slice<u32> structural_scratch, Slice<RelationshipRecord> candidate,
    RelationshipsAdmission admission = {}, JsonIndexedDocument* indexed = nullptr) noexcept;
// Apply only after successful decode. Reports the first user-store error;
// relationship decode never silently drops rows on name capacity.
struct RelationshipUserApplyResult {
    UserStoreError error;
    constexpr bool ok() const noexcept { return error == UserStoreError::none; }
};
RelationshipUserApplyResult relationship_users_apply(UserStore* users, ConstSlice<RelationshipUser> snapshots) noexcept;
// Takes the index that relationships_replace gave for the same array, while its scratch is unchanged.
// Streams one user snapshot at a time instead of duplicating every cached name.
RelationshipUserApplyResult relationships_hydrate(UserStore* users, const JsonIndexedDocument& indexed) noexcept;
} // namespace maicord
