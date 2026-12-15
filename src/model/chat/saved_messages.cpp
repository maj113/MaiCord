#include "maicord/model/chat/saved_messages.hpp"

#include "maicord/core/time.hpp"

namespace maicord {
namespace {

// The bookmark's place in the sorted list: its index when listed, else where it goes.
u32 bookmark_at(const SavedMessageMarks& marks, u64 message_id) noexcept {
    u32 low = 0, high = marks.bookmark_count;
    while (low < high) {
        const u32 middle = low + (high - low) / 2;
        if (marks.bookmarks[middle] < message_id) low = middle + 1;
        else high = middle;
    }
    return low;
}

void unbookmark(SavedMessageMarks* marks, u64 message_id) noexcept {
    const u32 at = bookmark_at(*marks, message_id);
    if (at == marks->bookmark_count || marks->bookmarks[at] != message_id) return;
    for (u32 i = at + 1; i < marks->bookmark_count; ++i) marks->bookmarks[i - 1] = marks->bookmarks[i];
    --marks->bookmark_count;
}

void unremind(SavedMessageMarks* marks, u64 message_id) noexcept {
    for (u32 i = 0; i < marks->reminder_count; ++i)
        if (marks->reminders[i].message_id == message_id) {
            marks->reminders[i] = marks->reminders[--marks->reminder_count];
            return;
        }
}

// The local reading `days` after `now`'s date at 9:00.
CalendarTime nine_am(const CalendarTime& now, u32 days) noexcept {
    const CivilDate date = civil_date_from_days(civil_days_from_date(now.wYear, now.wMonth, now.wDay) + days);
    CalendarTime result{};
    result.wYear = static_cast<u16>(date.year);
    result.wMonth = static_cast<u16>(date.month);
    result.wDay = static_cast<u16>(date.day);
    result.wHour = 9;
    return result;
}

} // namespace

bool saved_marks_note(SavedMessageMarks* marks, u64 channel_id, u64 message_id, u64 due_at_ms) noexcept {
    if (!due_at_ms) {
        const u32 at = bookmark_at(*marks, message_id);
        if (at < marks->bookmark_count && marks->bookmarks[at] == message_id) return true;
        if (marks->bookmark_count == kSavedBookmarksMaximum) return false;
        unremind(marks, message_id);
        for (u32 i = marks->bookmark_count; i > at; --i) marks->bookmarks[i] = marks->bookmarks[i - 1];
        marks->bookmarks[at] = message_id;
        ++marks->bookmark_count;
        return true;
    }
    for (u32 i = 0; i < marks->reminder_count; ++i)
        if (marks->reminders[i].message_id == message_id) {
            marks->reminders[i] = {channel_id, message_id, due_at_ms};
            return true;
        }
    if (marks->reminder_count == kSavedRemindersMaximum) return false;
    unbookmark(marks, message_id);
    marks->reminders[marks->reminder_count++] = {channel_id, message_id, due_at_ms};
    return true;
}

void saved_marks_forget(SavedMessageMarks* marks, u64 message_id) noexcept {
    unbookmark(marks, message_id);
    unremind(marks, message_id);
}

bool saved_marks_bookmarked(const SavedMessageMarks& marks, u64 message_id) noexcept {
    const u32 at = bookmark_at(marks, message_id);
    return at < marks.bookmark_count && marks.bookmarks[at] == message_id;
}

const SavedReminderMark* saved_marks_reminder(const SavedMessageMarks& marks, u64 message_id) noexcept {
    for (u32 i = 0; i < marks.reminder_count; ++i)
        if (marks.reminders[i].message_id == message_id) return &marks.reminders[i];
    return nullptr;
}

SavedReminderDue saved_reminder_due(SavedReminderPreset preset, const CalendarTime& now) noexcept {
    switch (preset) {
    case SavedReminderPreset::in_30_minutes: return {30 * 60'000, {}};
    case SavedReminderPreset::in_1_hour: return {60 * 60'000, {}};
    case SavedReminderPreset::in_4_hours: return {4 * 60 * 60'000, {}};
    case SavedReminderPreset::nine_am: return {0, nine_am(now, now.wHour >= 9 ? 1 : 0)};
    case SavedReminderPreset::monday: {
        // 1970-01-01 was a Thursday: Sunday is 0.
        const u32 weekday =
            static_cast<u32>((civil_days_from_date(now.wYear, now.wMonth, now.wDay) % 7 + 11) % 7);
        const u32 days = weekday == 0 ? 1 : weekday == 1 && now.wHour < 9 ? 0 : 8 - weekday;
        return {0, nine_am(now, days)};
    }
    }
    return {};
}

Utf8View saved_reminder_label(SavedReminderPreset preset, const CalendarTime& now) noexcept {
    switch (preset) {
    case SavedReminderPreset::in_30_minutes: return utf8_literal("in 30m");
    case SavedReminderPreset::in_1_hour: return utf8_literal("in 1h");
    case SavedReminderPreset::in_4_hours: return utf8_literal("in 4h");
    case SavedReminderPreset::nine_am:
        return now.wHour >= 9 ? utf8_literal("Tomorrow at 9:00am") : utf8_literal("Today at 9:00am");
    case SavedReminderPreset::monday: return utf8_literal("Monday at 9:00am");
    }
    return {};
}

} // namespace maicord
