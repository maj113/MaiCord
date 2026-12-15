#pragma once

#include "maicord/protocol/gateway/message_events.hpp"
#include "maicord/protocol/http/rest.hpp"

namespace maicord {

// Discord's For Later: bookmarks and reminders (Userdoccers: https://docs.discord.food/resources/user
// #list-saved-messages; the mobile client's SavedMessagesActions). A saved message is a bookmark without a due time
// and a reminder with one.
// - List: GET /users/@me/saved-messages?bookmark_ids=true answers {"reminders":[saved message],"bookmark_ids":[id]}.
//   Discord's client asks it after each connection.
// - Bookmarks: GET /users/@me/saved-messages/bookmarks?before=<saved_at>&limit=25 answers {"results":[saved
//   message],"has_more":bool}, newest first. before is the last result's saved_at, left out on the first page.
// - Save: PUT /users/@me/saved-messages/{channel}/{message} {"due_at":"<ISO 8601>","source":"<source>"}, without
//   due_at for a bookmark; it answers the saved message. Unsave: DELETE of the same path (204).
// - Gateway: SAVED_MESSAGE_CREATE carries a saved message, SAVED_MESSAGE_DELETE {"channel_id","message_id"}.
// A saved message is {"message":message object or null,"save_data":{"channel_id","message_id","guild_id","saved_at",
// "author_id","due_at",...}}.
enum class SavedMessagesOperation : u8 { list, bookmarks, save, unsave };
// Where a save came from (Discord's SavedMessageSources): the message's sheet, or a For Later card.
enum class SavedMessageSource : u8 { long_press_action_sheet, for_later_list };
inline constexpr u32 kSavedBookmarksPageLimit = 25;
inline constexpr u32 kSavedMessageCursorBytes = 40;
// The longest target is the bookmarks page after a cursor, each of its bytes percent-encoded; the longest body a
// reminder's: {"due_at":"YYYY-MM-DDTHH:MM:SS.mmmZ","source":"long_press_action_sheet"}.
inline constexpr u32 kSavedMessagesTargetBytes = 64 + 3 * kSavedMessageCursorBytes, kSavedMessagesBodyBytes = 72;
struct SavedMessagesRequest {
    SavedMessagesOperation operation;
    SavedMessageSource source;
    // bookmarks: the last page's last saved_at, empty for the first page.
    u8 before_bytes;
    char before[kSavedMessageCursorBytes];
    u64 channel_id, message_id;
    // save: the reminder's due time in Unix milliseconds; 0 saves a bookmark.
    u64 due_at_ms;
};
struct SavedMessagesWriteResult {
    u32 target_bytes, body_bytes;
    bool ok;
};
// False (nothing written) for a save or unsave without both IDs, a cursor that is not a timestamp, or too little
// room. A list, bookmarks page or unsave has no body.
SavedMessagesWriteResult saved_messages_write(const SavedMessagesRequest& request, Slice<u8> target,
                                              Slice<u8> body) noexcept;
RestRouteKey saved_messages_route(SavedMessagesOperation operation) noexcept;

// One saved message of an answer or a gateway event, valid during the visit only.
struct SavedMessageInput {
    u64 channel_id, message_id, guild_id, author_id;
    // A bookmark's due_at_ms is 0.
    u64 saved_at_ms, due_at_ms;
    // saved_at as Discord wrote it: the bookmarks page's cursor.
    Utf8View saved_at;
    // Null when Discord sent no message (deleted, or no longer readable).
    const GatewayMessageEvent* message;
};
struct SavedMessagesVisitor {
    void* context;
    bool (*saved)(void* context, const SavedMessageInput& saved) noexcept;
    // The list's bookmark_ids: the message IDs of every bookmark.
    bool (*bookmark)(void* context, u64 message_id) noexcept;
};
// What an answer holds: the list ({"reminders","bookmark_ids"}), a bookmarks page ({"results","has_more"}), or one
// saved message (a save's answer, SAVED_MESSAGE_CREATE).
enum class SavedMessagesShape : u8 { list, bookmarks, saved };
struct SavedMessagesScratch {
    Slice<u32> structurals;
    // Each message's text decodes here in turn.
    Slice<char> text;
    Slice<GatewayMessageNamedUser> mention_users;
};
// Visits each saved message in order; a saved message without its channel, message ID or saved_at, or whose message
// does not decode, is left out. has_more is a bookmarks page's. False for a body of another shape or a visit that
// refuses.
bool saved_messages_decode(Utf8View body, SavedMessagesShape shape, const SavedMessagesScratch& scratch,
                           const SavedMessagesVisitor& visitor, bool* has_more) noexcept;
// SAVED_MESSAGE_DELETE's {"channel_id","message_id"}.
bool saved_message_delete_decode(Utf8View body, Slice<u32> structurals, u64* channel_id, u64* message_id) noexcept;

} // namespace maicord
