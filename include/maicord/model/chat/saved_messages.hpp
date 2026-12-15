#pragma once

#include "maicord/core/utf.hpp"
#include "maicord/os/calendar.hpp"

namespace maicord {

// For Later's limits (Discord's SavedMessagesConstants): 500 bookmarks and 50 reminders.
inline constexpr u32 kSavedBookmarksMaximum = 500, kSavedRemindersMaximum = 50;

// What the client knows of the account's saved messages (protocol/messages/saved.hpp): each bookmark's message, as
// the list's bookmark_ids name them, and each reminder with its due time. A saved message is one or the other: a save
// with a due time makes a bookmark a reminder, one without makes a reminder a bookmark. The message sheet reads them
// to offer Remove Bookmark and Edit Reminder.
struct SavedReminderMark {
    u64 channel_id, message_id, due_at_ms;
};
struct SavedMessageMarks {
    u64 bookmarks[kSavedBookmarksMaximum]; // sorted
    SavedReminderMark reminders[kSavedRemindersMaximum];
    u32 bookmark_count, reminder_count;
};
// A save: the message's mark becomes a bookmark (due_at_ms 0) or a reminder. False when its kind is full.
bool saved_marks_note(SavedMessageMarks* marks, u64 channel_id, u64 message_id, u64 due_at_ms) noexcept;
// An unsave: the message is neither.
void saved_marks_forget(SavedMessageMarks* marks, u64 message_id) noexcept;
bool saved_marks_bookmarked(const SavedMessageMarks& marks, u64 message_id) noexcept;
// The message's reminder, null without one.
const SavedReminderMark* saved_marks_reminder(const SavedMessageMarks& marks, u64 message_id) noexcept;

// The Remind Me sheet's times (Discord's MESSAGE_REMINDER_DURATION_ITEMS): in 30 minutes, an hour and four hours; at
// 9:00 today (before 9:00) or tomorrow; and the next Monday at 9:00 (today's while it is Monday before 9:00).
enum class SavedReminderPreset : u8 { in_30_minutes, in_1_hour, in_4_hours, nine_am, monday };
inline constexpr u32 kSavedReminderPresets = 5;
// A preset's due time from the local reading `now`: offset_ms after now for the first three, else the local reading
// `local` (offset_ms 0).
struct SavedReminderDue {
    u64 offset_ms;
    CalendarTime local;
};
SavedReminderDue saved_reminder_due(SavedReminderPreset preset, const CalendarTime& now) noexcept;
// The preset's row: "in 30m", "in 1h", "in 4h", "Today at 9:00am" or "Tomorrow at 9:00am", "Monday at 9:00am".
Utf8View saved_reminder_label(SavedReminderPreset preset, const CalendarTime& now) noexcept;

} // namespace maicord
