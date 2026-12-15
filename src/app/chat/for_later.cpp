// Only the touch shell shows For Later; the Linux application library compiles every unit of src/app, so without the
// switch this unit is empty.
#if defined(MAICORD_TOUCH_SHELL)
#include "for_later.hpp"
#include "inbox.hpp"

#include "../account/account_access.hpp"
#include "../account/account_presentation.hpp"
#include "../shell/content_input.hpp"
#include "../shell/state.hpp"
#include "../shell/toast.hpp"
#include "composer/composer.hpp"
#include "messages/history.hpp"
#include "messages/history_decode.hpp"
#include "messages/interaction.hpp"
#include "maicord/app/account/account_module_api.hpp"
#include "maicord/app/gateway/client_event.hpp"
#include "maicord/core/decimal.hpp"
#include "maicord/core/log.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "maicord/core/time.hpp"
#include "maicord/core/utf.hpp"
#include "maicord/model/chat/saved_messages.hpp"
#include "maicord/os/date_format.hpp"
#include "maicord/os/local_time.hpp"
#include "maicord/os/text.hpp"
#include "maicord/protocol/messages/card_excerpt.hpp"
#include "maicord/protocol/messages/saved.hpp"
#include "maicord/ui/chat/messages/markdown.hpp"
#include "maicord/ui/chat/messages/system_text.hpp"
#include "maicord/ui/chat/private_channel_rows.hpp"
#include "maicord/ui/chat/private_channel_title.hpp"
#include "maicord/ui/shell/popup_scene.hpp"
#include "maicord/ui/widgets/menu_row.hpp"

namespace maicord::app_detail {
namespace {

// A refused or failed request waits this long when the answer names no Retry-After.
constexpr u64 kRetryMs = 5'000;
// Discord's TOO_MANY_SAVED_MESSAGES.
constexpr u32 kTooManySavedMessages = 30'074;
// The sheets' rows: the Remind Me times, Custom... and Mark Complete; a custom day; a custom time; a card's options.
constexpr u32 kActionBase = 0x464C'0000u; // "FL"
constexpr u32 kCustom = kActionBase + kSavedReminderPresets, kComplete = kCustom + 1;
constexpr u32 kDayBase = kActionBase + 0x100, kTimeBase = kActionBase + 0x200;
constexpr u32 kJump = kActionBase + 0x300, kEdit = kJump + 1, kRemove = kJump + 2;
// A custom reminder's days (today and the next 13) and its times (every half hour).
constexpr u32 kCustomDays = 14, kCustomTimes = 48;
constexpr u32 kSheetItems = 1 + kCustomTimes, kLabelBytes = 40;
constexpr u32 kQueue = 16;
constexpr float kSheetWidth = 280;

// What a request asked: the list, a bookmarks page, or a save or unsave and the toast its success shows.
enum class Intent : u8 { list, page, bookmark_add, bookmark_remove, reminder_add, reminder_update, reminder_remove };

struct Card {
    u64 channel_id, message_id, guild_id, author_id, saved_at_ms, due_at_ms, timestamp_ms;
    char author[96], detail[160], excerpt[400], cursor[kSavedMessageCursorBytes], time[24], status[64];
    char avatar[kGatewayMessageAvatarHashMaximumBytes];
    u16 author_bytes, detail_bytes, excerpt_bytes;
    u8 avatar_bytes, cursor_bytes, time_bytes, status_bytes;
    bool overdue;
};

struct Store {
    u64 scope, profile;
    SavedMessageMarks marks;
    Card reminders[kSavedRemindersMaximum];
    u32 reminder_count;
    // The bookmarks list's pages: committed while the list is open.
    Card* bookmarks;
    u32 bookmark_count;
    char cursor[kSavedMessageCursorBytes];
    u8 cursor_bytes;
    bool bookmarks_open, bookmarks_loaded, bookmarks_more, bookmarks_failed, listed, list_failed;
    // A list shows on the Notifications page: its times follow the clock.
    bool shown;
    // Requests in the user's order, then the one in flight.
    SavedMessagesRequest queue[kQueue];
    Intent intents[kQueue];
    u32 queued;
    SavedMessagesRequest active;
    Intent active_intent;
    u64 request_id, retry_at;
    u32 revision;
    // The minute the cards' times were written in, and the due time up to which reminders showed their toast.
    u64 minute, notified_ms;
    u64 sheet_channel, sheet_message;
    // The sheet came from a For Later card, not the message's sheet.
    bool from_card;
    u32 custom_day;
    PopupItem items[kSheetItems];
    char labels[kSheetItems][kLabelBytes];
    // A gateway event's message text decodes here: the event's payload holds the shared scratch.
    char text[32 * 1024];
    GatewayMessageNamedUser mentions[kGatewayMessageMentionUserMaximum];
};
Store* g_store;

void release_bookmarks() noexcept {
    if (g_store->bookmarks) pages_release(g_store->bookmarks, usize{kSavedBookmarksMaximum} * sizeof(Card));
    g_store->bookmarks = nullptr;
    g_store->bookmark_count = 0;
    g_store->cursor_bytes = 0;
    g_store->bookmarks_loaded = g_store->bookmarks_more = g_store->bookmarks_failed = false;
}

// The store of the current account, created on first use; null without an account.
Store* store() noexcept {
    const u64 scope = g_app.plugin_account_scope_serial, profile = g_app.account.status.profile_id;
    if (g_store && (g_store->scope != scope || g_store->profile != profile))
        application_for_later_release();
    if (!scope || !profile || !g_app.account_ui || !g_app.account.instance) return nullptr;
    if (!g_store && (g_store = commit_pages<Store>()) != nullptr) {
        g_store->scope = scope;
        g_store->profile = profile;
    }
    return g_store;
}

void append(char* output, u32 capacity, u32& used, Utf8View text) noexcept {
    used += utf8_copy_truncated(output + used, capacity - used, text);
}

void write_times(Card& card, u64 now_ms) noexcept {
    const u64 now = now_ms / 1000;
    const Utf8View age =
        card.timestamp_ms ? ui_compact_age(now - minimum(now, card.timestamp_ms / 1000), {card.time, sizeof(card.time)})
                          : Utf8View{};
    card.time_bytes = static_cast<u8>(age.bytes);
    card.status_bytes = 0;
    card.overdue = card.due_at_ms && card.due_at_ms <= now_ms;
    if (!card.due_at_ms) return;
    char duration[32];
    const u32 bytes = message_system_duration(card.overdue ? now_ms - card.due_at_ms : card.due_at_ms - now_ms,
                                              {duration, sizeof(duration)});
    u32 used = 0;
    append(card.status, sizeof(card.status), used, utf8_literal("Reminder due "));
    if (!card.overdue) append(card.status, sizeof(card.status), used, utf8_literal("in "));
    append(card.status, sizeof(card.status), used, {duration, bytes});
    if (card.overdue) append(card.status, sizeof(card.status), used, utf8_literal(" ago"));
    card.status_bytes = static_cast<u8>(used);
}

void fill(Card& card, const SavedMessageInput& input) noexcept {
    auto& ui = *g_app.account_ui;
    reset_value(&card);
    card.channel_id = input.channel_id;
    card.message_id = input.message_id;
    card.guild_id = input.guild_id;
    card.author_id = input.author_id;
    card.saved_at_ms = input.saved_at_ms;
    card.due_at_ms = input.due_at_ms;
    card.cursor_bytes = static_cast<u8>(utf8_copy_truncated(card.cursor, sizeof(card.cursor), input.saved_at));
    const auto* channel = chat_state_store_find_channel(ui.chat_state, input.channel_id);
    u32 used = 0;
    if (channel) {
        if (!channel_is_private(channel->type))
            append(card.detail, sizeof(card.detail), used, utf8_literal("#"));
        char storage[160];
        append(card.detail, sizeof(card.detail), used,
               channel_is_private(channel->type)
                   ? private_channel_title(ui.chat_state, &ui.user_store, *channel, {storage, sizeof(storage)})
                   : chat_state_store_channel_name(ui.chat_state, *channel));
        if (const auto* guild =
                channel->guild_id ? chat_state_store_find_guild(ui.chat_state, channel->guild_id) : nullptr) {
            append(card.detail, sizeof(card.detail), used, utf8_literal(" · "));
            append(card.detail, sizeof(card.detail), used, chat_state_store_guild_name(ui.chat_state, *guild));
        }
        if (!card.guild_id) card.guild_id = channel->guild_id;
    } else append(card.detail, sizeof(card.detail), used, utf8_literal("Unavailable channel"));
    card.detail_bytes = static_cast<u16>(used);
    const GatewayMessageEvent* message = input.message;
    if (!message) {
        used = 0;
        append(card.excerpt, sizeof(card.excerpt), used,
               input.due_at_ms ? utf8_literal("This reminder's message is gone.")
                               : utf8_literal("The saved message is gone."));
        card.excerpt_bytes = static_cast<u16>(used);
        used = 0;
        append(card.author, sizeof(card.author), used, utf8_literal("Message"));
        card.author_bytes = static_cast<u16>(used);
        write_times(card, clock_unix_milliseconds());
        return;
    }
    card.author_id = message->author_id;
    card.timestamp_ms = message->timestamp_ms;
    const auto* user = user_store_find(ui.user_store, message->author_id);
    const Utf8View hash = user && user->avatar_hash_bytes ? user_store_avatar_hash(*user) : message->author_avatar_hash;
    if (hash.bytes <= sizeof(card.avatar) && user_avatar_variant(hash)) {
        copy_bytes(card.avatar, hash.data, hash.bytes);
        card.avatar_bytes = static_cast<u8>(hash.bytes);
    }
    used = 0;
    const Utf8View author = user ? user_store_name(ui.user_store, *user) : message->author_name;
    append(card.author, sizeof(card.author), used, author.bytes ? author : utf8_literal("Unknown user"));
    card.author_bytes = static_cast<u16>(used);
    char raw[kMessageCardExcerptMaximumBytes];
    const auto excerpt = message_card_excerpt(
        {message->content, message->snapshot.present ? message->snapshot.content : Utf8View{},
         message->snapshot.present, true, message->attachments.count, message->embeds.count, message->stickers.count,
         message->components.count},
        {raw, sizeof(raw)});
    MentionScope scope{message, card.guild_id};
    card.excerpt_bytes = static_cast<u16>(message_markdown_mention_text({raw, excerpt.bytes}, application_mention_name, &scope,
                                                                        {card.excerpt, sizeof(card.excerpt)}));
    write_times(card, clock_unix_milliseconds());
}

void changed() noexcept {
    ++g_store->revision;
    application_request_frame();
}

// The reminders' cards keep the soonest due first.
void sort_reminders() noexcept {
    Card* cards = g_store->reminders;
    for (u32 i = 1; i < g_store->reminder_count; ++i)
        for (u32 at = i; at && cards[at - 1].due_at_ms > cards[at].due_at_ms; --at) {
            Card swap = cards[at];
            cards[at] = cards[at - 1];
            cards[at - 1] = swap;
        }
}

void drop_card(Card* cards, u32& count, u64 message_id) noexcept {
    for (u32 i = 0; i < count; ++i)
        if (cards[i].message_id == message_id) {
            for (--count; i < count; ++i) cards[i] = cards[i + 1];
            return;
        }
}

// A saved message, from an answer or the gateway: its mark, and its card in the list of its kind (a new bookmark leads
// its list, as the newest saved).
bool note(void*, const SavedMessageInput& input) noexcept {
    auto& s = *g_store;
    saved_marks_note(&s.marks, input.channel_id, input.message_id, input.due_at_ms);
    if (input.due_at_ms) {
        if (s.bookmarks) drop_card(s.bookmarks, s.bookmark_count, input.message_id);
        drop_card(s.reminders, s.reminder_count, input.message_id);
        if (s.reminder_count < kSavedRemindersMaximum) {
            fill(s.reminders[s.reminder_count++], input);
            sort_reminders();
        }
    } else {
        drop_card(s.reminders, s.reminder_count, input.message_id);
        if (s.bookmarks && s.bookmarks_loaded) {
            drop_card(s.bookmarks, s.bookmark_count, input.message_id);
            if (s.bookmark_count == kSavedBookmarksMaximum) --s.bookmark_count;
            for (u32 i = s.bookmark_count; i; --i) s.bookmarks[i] = s.bookmarks[i - 1];
            fill(s.bookmarks[0], input);
            ++s.bookmark_count;
        }
    }
    return true;
}

void forget(u64 message_id) noexcept {
    auto& s = *g_store;
    saved_marks_forget(&s.marks, message_id);
    drop_card(s.reminders, s.reminder_count, message_id);
    if (s.bookmarks) drop_card(s.bookmarks, s.bookmark_count, message_id);
}

bool listed_bookmark(void*, u64 message_id) noexcept {
    saved_marks_note(&g_store->marks, 0, message_id, 0);
    return true;
}

// A bookmarks page's card joins the end of the list unless it is there.
bool paged(void*, const SavedMessageInput& input) noexcept {
    auto& s = *g_store;
    if (input.due_at_ms || !s.bookmarks) return true;
    for (u32 i = 0; i < s.bookmark_count; ++i)
        if (s.bookmarks[i].message_id == input.message_id) return true;
    if (s.bookmark_count < kSavedBookmarksMaximum) {
        fill(s.bookmarks[s.bookmark_count++], input);
        saved_marks_note(&s.marks, input.channel_id, input.message_id, 0);
    }
    s.cursor_bytes = static_cast<u8>(utf8_copy_truncated(s.cursor, sizeof(s.cursor), input.saved_at));
    return true;
}

bool enqueue(const SavedMessagesRequest& request, Intent intent) noexcept {
    auto& s = *g_store;
    if (s.queued == kQueue) return false;
    s.queue[s.queued] = request;
    s.intents[s.queued++] = intent;
    pump_message_history();
    return true;
}

void ask_list() noexcept {
    SavedMessagesRequest request{};
    request.operation = SavedMessagesOperation::list;
    enqueue(request, Intent::list);
}

void ask_page() noexcept {
    auto& s = *g_store;
    SavedMessagesRequest request{};
    request.operation = SavedMessagesOperation::bookmarks;
    copy_bytes(request.before, s.cursor, s.cursor_bytes);
    request.before_bytes = s.cursor_bytes;
    s.bookmarks_failed = false;
    enqueue(request, Intent::page);
}

void save(u64 channel_id, u64 message_id, u64 due_at_ms, Intent intent, SavedMessageSource source) noexcept {
    SavedMessagesRequest request{};
    request.operation = intent == Intent::bookmark_remove || intent == Intent::reminder_remove
                            ? SavedMessagesOperation::unsave
                            : SavedMessagesOperation::save;
    request.source = source;
    request.channel_id = channel_id;
    request.message_id = message_id;
    request.due_at_ms = due_at_ms;
    if (!enqueue(request, intent))
        application_toast_show(UiToastKind::failure, utf8_literal("That did not work. Try again."));
}

void remind(u64 due_ms) noexcept {
    auto& s = *g_store;
    save(s.sheet_channel, s.sheet_message, due_ms,
         saved_marks_reminder(s.marks, s.sheet_message) ? Intent::reminder_update : Intent::reminder_add,
         s.from_card ? SavedMessageSource::for_later_list : SavedMessageSource::long_press_action_sheet);
}

u64 unix_of(const CalendarTime& local) noexcept {
    i64 unix = 0;
    return local_time_to_unix(local, &unix) && unix > 0 ? static_cast<u64>(unix) * 1000 : 0;
}

// A custom reminder's day `day` after today: Today, Tomorrow, then its date ("Fri, Jan 9") into row `index`'s label.
Utf8View day_label(u32 index, u32 day, const CalendarTime& now) noexcept {
    if (day < 2) return day ? utf8_literal("Tomorrow") : utf8_literal("Today");
    const CivilDate date = civil_date_from_days(civil_days_from_date(now.wYear, now.wMonth, now.wDay) + day);
    CalendarTime reading{};
    reading.wYear = static_cast<u16>(date.year);
    reading.wMonth = static_cast<u16>(date.month);
    reading.wDay = static_cast<u16>(date.day);
    wchar_t wide[32];
    const int units = format_date(LOCALE_NAME_USER_DEFAULT, 0, &reading, L"ddd, MMM d", wide, 32);
    const u32 written =
        units > 1 ? utf16_to_utf8(wide, static_cast<u32>(units - 1), g_store->labels[index], kLabelBytes, false) : 0;
    return {g_store->labels[index], written};
}

PopupItem& row(u32 index, Utf8View text, u32 action, u16 flags) noexcept {
    PopupItem& item = g_store->items[index];
    reset_value(&item);
    item.label = text;
    item.action = action;
    item.flags = flags;
    return item;
}

bool open_sheet(u32 count, const UiRect& anchor) noexcept {
    if (!popup_scene_open(&g_app.popup_scene, PopupKind::context_menu, g_store->sheet_message,
                          {g_store->items, count}, anchor, application_viewport_dips(), kSheetWidth)
             .ok())
        return false;
    set_popup_owner(PopupOwnerKind::for_later);
    return refresh_popup_text();
}

bool open_remind(const UiRect& anchor) noexcept {
    auto& s = *g_store;
    const SavedReminderMark* reminder = saved_marks_reminder(s.marks, s.sheet_message);
    const bool overdue = reminder && reminder->due_at_ms <= clock_unix_milliseconds();
    CalendarTime now{};
    local_time_now(&now);
    u32 count = 0;
    row(count++, overdue ? utf8_literal("Snooze Reminder") : utf8_literal("Remind Me"), 0,
        popup_item_enabled | popup_item_group_title);
    for (u32 i = 0; i < kSavedReminderPresets; ++i)
        row(count++, saved_reminder_label(static_cast<SavedReminderPreset>(i), now), kActionBase + i,
            popup_item_enabled);
    row(count++, utf8_literal("Custom..."), kCustom, popup_item_enabled).media_flags = kPopupItemSheetChevron;
    if (reminder)
        row(count++, utf8_literal("Mark Complete"), kComplete, popup_item_enabled).presentation =
            ui_menu_row_presentation(UiIcon::circle_check);
    return open_sheet(count, anchor);
}

bool open_days(const UiRect& anchor) noexcept {
    u32 count = 0;
    row(count++, utf8_literal("Set Custom Reminder"), 0, popup_item_enabled | popup_item_group_title);
    CalendarTime now{};
    local_time_now(&now);
    for (u32 day = 0; day < kCustomDays; ++day, ++count)
        row(count, day_label(count, day, now), kDayBase + day, popup_item_enabled).media_flags =
            kPopupItemSheetChevron;
    return open_sheet(count, anchor);
}

// The picked day's times, every half hour (today's from the next one on), under the day's name.
bool open_times(const UiRect& anchor) noexcept {
    auto& s = *g_store;
    CalendarTime now{};
    local_time_now(&now);
    u32 count = 0;
    row(count, day_label(count, s.custom_day, now), 0, popup_item_enabled | popup_item_group_title);
    ++count;
    const u32 first = s.custom_day ? 0 : (now.wHour * 60u + now.wMinute) / 30u + 1;
    for (u32 slot = first; slot < kCustomTimes; ++slot, ++count) {
        CalendarTime time{};
        time.wYear = 2026;
        time.wMonth = 1;
        time.wDay = 1;
        time.wHour = static_cast<u16>(slot / 2);
        time.wMinute = static_cast<u16>(slot % 2 * 30);
        wchar_t wide[24];
        const int units = format_time(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &time, nullptr, wide, 24);
        const u32 written =
            units > 1 ? utf16_to_utf8(wide, static_cast<u32>(units - 1), s.labels[count], kLabelBytes, false) : 0;
        row(count, {s.labels[count], written}, kTimeBase + slot, popup_item_enabled);
    }
    // Today has no half hour left: the days again.
    return count == 1 ? open_days(anchor) : open_sheet(count, anchor);
}

// Discord's limit dialog (TOO_MANY_SAVED_MESSAGES), as a toast.
Utf8View limit_text(bool reminder) noexcept {
    return reminder ? utf8_literal("You have 50 reminders, the most you can have. Delete some to add more.")
                    : utf8_literal("You have 500 saved messages, the most you can have. Delete some to save more.");
}

}

bool application_for_later_bookmarked(u64 message_id) noexcept {
    return g_store && saved_marks_bookmarked(g_store->marks, message_id);
}

u64 application_for_later_due(u64 message_id) noexcept {
    const SavedReminderMark* reminder = g_store ? saved_marks_reminder(g_store->marks, message_id) : nullptr;
    return reminder ? reminder->due_at_ms : 0;
}

void application_for_later_bookmark(u64 channel_id, u64 message_id) noexcept {
    if (!store() || !channel_id || !message_id) return;
    const bool bookmarked = saved_marks_bookmarked(g_store->marks, message_id);
    save(channel_id, message_id, 0, bookmarked ? Intent::bookmark_remove : Intent::bookmark_add,
         SavedMessageSource::long_press_action_sheet);
}

bool application_for_later_remind(u64 channel_id, u64 message_id, const UiRect& anchor) noexcept {
    if (!store() || !channel_id || !message_id) return false;
    g_store->sheet_channel = channel_id;
    g_store->sheet_message = message_id;
    g_store->from_card = false;
    return open_remind(anchor);
}

bool application_for_later_options(u64 channel_id, u64 message_id, const UiRect& anchor) noexcept {
    if (!store()) return false;
    auto& s = *g_store;
    s.sheet_channel = channel_id;
    s.sheet_message = message_id;
    s.from_card = true;
    const SavedReminderMark* reminder = saved_marks_reminder(s.marks, message_id);
    u32 count = 0;
    row(count++, utf8_literal("Jump to Message"), kJump, popup_item_enabled).presentation =
        ui_menu_row_presentation(UiIcon::arrow_right);
    if (reminder)
        row(count++, reminder->due_at_ms <= clock_unix_milliseconds() ? utf8_literal("Snooze Reminder")
                                                                      : utf8_literal("Edit Reminder"),
            kEdit, popup_item_enabled)
            .presentation = ui_menu_row_presentation(UiIcon::recent);
    row(count++, reminder ? utf8_literal("Remove Reminder") : utf8_literal("Remove Bookmark"), kRemove,
        popup_item_enabled | popup_item_danger);
    return open_sheet(count, anchor);
}

bool application_for_later_popup_action(u32 action) noexcept {
    if (!g_store || g_app.popup_owner_kind != PopupOwnerKind::for_later) return false;
    auto& s = *g_store;
    const UiRect anchor = g_app.popup_scene.rectangle;
    if (action == kCustom) return open_days(anchor);
    if (action >= kDayBase && action < kDayBase + kCustomDays) {
        s.custom_day = action - kDayBase;
        return open_times(anchor);
    }
    dismiss_popup();
    const u64 now = clock_unix_milliseconds();
    if (action < kActionBase + kSavedReminderPresets && action >= kActionBase) {
        CalendarTime local{};
        local_time_now(&local);
        const SavedReminderDue due = saved_reminder_due(static_cast<SavedReminderPreset>(action - kActionBase), local);
        const u64 at = due.offset_ms ? now + due.offset_ms : unix_of(due.local);
        if (at) remind(at);
    } else if (action >= kTimeBase && action < kTimeBase + kCustomTimes) {
        CalendarTime local{};
        local_time_now(&local);
        const u32 slot = action - kTimeBase;
        const CivilDate date =
            civil_date_from_days(civil_days_from_date(local.wYear, local.wMonth, local.wDay) + s.custom_day);
        CalendarTime at{};
        at.wYear = static_cast<u16>(date.year);
        at.wMonth = static_cast<u16>(date.month);
        at.wDay = static_cast<u16>(date.day);
        at.wHour = static_cast<u16>(slot / 2);
        at.wMinute = static_cast<u16>(slot % 2 * 30);
        if (const u64 due = unix_of(at); due > now) remind(due);
    } else if (action == kComplete || action == kRemove) {
        const bool reminder = saved_marks_reminder(s.marks, s.sheet_message) != nullptr;
        save(s.sheet_channel, s.sheet_message, 0, reminder ? Intent::reminder_remove : Intent::bookmark_remove,
             SavedMessageSource::for_later_list);
    } else if (action == kEdit) {
        return open_remind(anchor);
    } else if (action == kJump) {
        return application_navigate_known_message(s.sheet_channel, s.sheet_message);
    }
    return true;
}

void application_for_later_list(bool open, bool bookmarks) noexcept {
    if (!store()) return;
    auto& s = *g_store;
    s.shown = open;
    if (!open || !bookmarks) {
        if (s.bookmarks_open && !s.queued && !s.request_id) release_bookmarks();
        s.bookmarks_open = false;
        return;
    }
    s.bookmarks_open = true;
    if (!s.bookmarks && !(s.bookmarks = static_cast<Card*>(commit_pages(usize{kSavedBookmarksMaximum} * sizeof(Card)))))
        return;
    if (!s.bookmarks_loaded && !s.bookmark_count && !s.cursor_bytes) {
        for (u32 i = 0; i < s.queued; ++i)
            if (s.intents[i] == Intent::page) return;
        if (s.request_id && s.active_intent == Intent::page) return;
        ask_page();
    }
}

u32 application_for_later_count(bool bookmarks) noexcept {
    return !g_store ? 0 : bookmarks ? (g_store->bookmarks ? g_store->bookmark_count : 0) : g_store->reminder_count;
}

bool application_for_later_row(bool bookmarks, u32 index, UiInboxRow* output) noexcept {
    if (!g_store || index >= application_for_later_count(bookmarks)) return false;
    const Card& card = bookmarks ? g_store->bookmarks[index] : g_store->reminders[index];
    *output = {UiInboxRowKind::saved,
               card.message_id,
               card.channel_id,
               card.guild_id,
               {card.author, card.author_bytes},
               {card.detail, card.detail_bytes},
               {card.excerpt, card.excerpt_bytes},
               {card.time, card.time_bytes}};
    output->author_id = card.author_id;
    output->avatar_hash = {card.avatar, card.avatar_bytes};
    output->status = {card.status, card.status_bytes};
    output->overdue = card.overdue;
    return true;
}

u32 application_for_later_revision() noexcept { return g_store ? g_store->revision : 0; }

UiInboxPhase application_for_later_phase(bool bookmarks) noexcept {
    if (!g_store) return UiInboxPhase::loading;
    if (bookmarks)
        return g_store->bookmarks_failed ? UiInboxPhase::failed
               : g_store->bookmarks_loaded ? UiInboxPhase::ready
                                           : UiInboxPhase::loading;
    return g_store->list_failed ? UiInboxPhase::failed : g_store->listed ? UiInboxPhase::ready : UiInboxPhase::loading;
}

bool application_for_later_has_more() noexcept {
    return g_store && g_store->bookmarks && g_store->bookmarks_more;
}

bool application_for_later_loading_more() noexcept {
    if (!g_store || !g_store->bookmark_count) return false;
    for (u32 i = 0; i < g_store->queued; ++i)
        if (g_store->intents[i] == Intent::page) return true;
    return g_store->request_id && g_store->active_intent == Intent::page;
}

void application_for_later_load_more() noexcept {
    if (!store() || !g_store->bookmarks || application_for_later_loading_more()) return;
    auto& s = *g_store;
    if (s.bookmarks_failed && !s.bookmark_count) {
        s.cursor_bytes = 0;
        ask_page();
    } else if (s.bookmarks_more || s.bookmarks_failed) {
        ask_page();
    }
    changed();
}

void application_for_later_tick(u64 now_ms) noexcept {
    if (!g_store) return;
    auto& s = *g_store;
    // A reminder that came due since the last tick shows Discord's in-app "Message Reminder", once.
    if (!s.notified_ms) s.notified_ms = now_ms;
    for (u32 i = 0; i < s.reminder_count; ++i) {
        const Card& card = s.reminders[i];
        if (card.due_at_ms > s.notified_ms && card.due_at_ms <= now_ms) {
            char text[160];
            u32 used = 0;
            append(text, sizeof(text), used, utf8_literal("Message Reminder: "));
            append(text, sizeof(text), used, {card.excerpt, card.excerpt_bytes});
            application_toast_show(UiToastKind::message, {text, used});
        }
    }
    s.notified_ms = now_ms;
    const u64 minute = now_ms / 60'000;
    if (!s.shown || minute == s.minute) return;
    s.minute = minute;
    for (u32 i = 0; i < s.reminder_count; ++i) write_times(s.reminders[i], now_ms);
    if (s.bookmarks)
        for (u32 i = 0; i < s.bookmark_count; ++i)
            write_times(s.bookmarks[i], now_ms);
    changed();
}

void application_for_later_gateway(const GatewayClientEvent& event, ConstSlice<u8> payload) noexcept {
    if (event.kind == GatewayClientEventKind::ready) {
        // The client lists the saved messages after each connection.
        if (store()) {
            g_store->listed = g_store->list_failed = false;
            ask_list();
        }
        return;
    }
    if (event.kind != GatewayClientEventKind::dispatch ||
        (event.dispatch_kind != GatewayClientDispatchKind::saved_message_create &&
         event.dispatch_kind != GatewayClientDispatchKind::saved_message_delete) ||
        !store() || payload.count != event.dispatch_payload_bytes)
        return;
    auto& ui = *g_app.account_ui;
    const Utf8View body{reinterpret_cast<const char*>(payload.data), static_cast<u32>(payload.count)};
    const Slice<u32> structurals{ui.message_history_page_structurals, kMessageHistoryPageStructuralCount};
    if (event.dispatch_kind == GatewayClientDispatchKind::saved_message_delete) {
        u64 channel = 0, message = 0;
        if (saved_message_delete_decode(body, structurals, &channel, &message)) {
            forget(message);
            changed();
        }
        return;
    }
    bool more = false;
    if (saved_messages_decode(body, SavedMessagesShape::saved,
                              {structurals, {g_store->text, sizeof(g_store->text)},
                               {g_store->mentions, kGatewayMessageMentionUserMaximum}},
                              {nullptr, note, listed_bookmark}, &more))
        changed();
}

bool application_for_later_pending(u64 now_ms) noexcept {
    return g_store && g_store->queued && !g_store->request_id && g_store->retry_at <= now_ms &&
           application_account_connected() && store();
}

bool application_for_later_submit(u64 request_id, u64 now_ms) noexcept {
    if (!request_id || !application_for_later_pending(now_ms)) return false;
    auto& s = *g_store;
    const RestClientSubmitResult submitted =
        account_module_saved_messages(g_app.account.instance, &s.queue[0], request_id);
    if (submit_busy(submitted, s.retry_at, now_ms, 50)) return false;
    s.active = s.queue[0];
    s.active_intent = s.intents[0];
    for (u32 i = 1; i < s.queued; ++i) {
        s.queue[i - 1] = s.queue[i];
        s.intents[i - 1] = s.intents[i];
    }
    --s.queued;
    if (!submitted.ok()) {
        log_u64(LogLevel::warning, "for_later", "submit_failed", static_cast<u64>(submitted.error));
        if (s.active_intent == Intent::list) s.list_failed = true;
        else if (s.active_intent == Intent::page) s.bookmarks_failed = true;
        else application_toast_show(UiToastKind::failure, utf8_literal("That did not work. Try again."));
        changed();
        return false;
    }
    s.request_id = request_id;
    return true;
}

bool application_for_later_response(const RestClientResponse& response, Utf8View body) noexcept {
    if (!g_store || !g_store->request_id || response.request_id != g_store->request_id) return true;
    auto& s = *g_store;
    s.request_id = 0;
    if (!store()) return true;
    const Intent intent = s.active_intent;
    if (!response.succeeded()) {
        log_u64(LogLevel::warning, "for_later", "http_status", response.status_code);
        const bool again = !response.transport_ok() || response.rate_limited || response.status_code == 429 ||
                           response.status_code >= 500;
        if (again && (intent == Intent::list || intent == Intent::page) && s.queued < kQueue) {
            // The list and the pages ask again after Retry-After (else 5 s); a save the user asked fails at once.
            for (u32 i = s.queued; i; --i) {
                s.queue[i] = s.queue[i - 1];
                s.intents[i] = s.intents[i - 1];
            }
            s.queue[0] = s.active;
            s.intents[0] = intent;
            ++s.queued;
            const u64 now = clock_monotonic_milliseconds();
            s.retry_at = maximum(response.retry_at_ms, now + maximum(response.rate.retry_after_ms, kRetryMs));
            return true;
        }
        if (intent == Intent::list) s.list_failed = true;
        else if (intent == Intent::page) s.bookmarks_failed = true;
        else
            application_toast_show(UiToastKind::failure,
                                   response.rejection.has_code && response.rejection.code == kTooManySavedMessages
                                       ? limit_text(s.active.due_at_ms != 0)
                                       : utf8_literal("That did not work. Try again."));
        changed();
        return true;
    }
    if (intent == Intent::bookmark_remove || intent == Intent::reminder_remove) {
        forget(s.active.message_id);
        application_toast_show(UiToastKind::success, intent == Intent::reminder_remove
                                                         ? utf8_literal("Reminder removed.")
                                                         : utf8_literal("Bookmark removed."));
        changed();
        return true;
    }
    MessageHistoryDecodeScratch scratch;
    const bool scratched = application_message_decode_scratch(*g_app.account_ui, &scratch, body);
    const SavedMessagesScratch decode{scratch.page_structurals, scratch.content, scratch.mention_users};
    bool more = false, ok = scratched;
    if (intent == Intent::list) {
        if (ok) {
            // The answer is the account's whole set: the marks and reminders it replaces go first.
            reset_value(&s.marks);
            s.reminder_count = 0;
            ok = saved_messages_decode(body, SavedMessagesShape::list, decode,
                                       {nullptr, note, listed_bookmark}, &more);
        }
        s.listed = ok;
        s.list_failed = !ok;
    } else if (intent == Intent::page) {
        ok = ok && saved_messages_decode(body, SavedMessagesShape::bookmarks, decode,
                                         {nullptr, paged, listed_bookmark}, &more);
        s.bookmarks_failed = !ok;
        if (ok) {
            s.bookmarks_loaded = true;
            s.bookmarks_more = more && s.bookmark_count < kSavedBookmarksMaximum;
        }
    } else {
        // A save answers the saved message; SAVED_MESSAGE_CREATE brings it too.
        if (!ok ||
            !saved_messages_decode(body, SavedMessagesShape::saved, decode, {nullptr, note, listed_bookmark}, &more))
            saved_marks_note(&s.marks, s.active.channel_id, s.active.message_id, s.active.due_at_ms);
        application_toast_show(UiToastKind::success, intent == Intent::bookmark_add   ? utf8_literal("Bookmark added.")
                                                     : intent == Intent::reminder_add ? utf8_literal("Reminder added.")
                                                                                      : utf8_literal("Reminder updated."));
    }
    if (scratched) application_message_decode_release_large(*g_app.account_ui);
    if (!ok && (intent == Intent::list || intent == Intent::page))
        log_write(LogLevel::warning, "for_later", "decode_failed");
    if (!s.bookmarks_open && s.bookmarks && !s.queued) release_bookmarks();
    changed();
    return true;
}

u64 application_for_later_next_wake() noexcept {
    return g_store && g_store->queued && !g_store->request_id && application_account_connected()
               ? (g_store->retry_at ? g_store->retry_at : 1)
               : 0;
}

u64 application_for_later_clock_wake() noexcept {
    if (!g_store) return 0;
    const auto& s = *g_store;
    const u64 now = clock_unix_milliseconds();
    u64 next = s.shown ? (now / 60'000 + 1) * 60'000 : 0;
    for (u32 i = 0; i < s.reminder_count; ++i)
        if (s.reminders[i].due_at_ms > now && (!next || s.reminders[i].due_at_ms < next))
            next = s.reminders[i].due_at_ms;
    return next ? clock_monotonic_milliseconds() + (next - now) : 0;
}

void application_for_later_release() noexcept {
    if (!g_store) return;
    if (g_store->request_id) application_cancel_request(account_module_saved_messages, g_store->request_id);
    release_bookmarks();
    pages_release(g_store, sizeof(Store));
    g_store = nullptr;
}

}
#endif
