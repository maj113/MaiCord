#pragma once

#include "maicord/ui/shell/popup_scene.hpp"

namespace maicord {
struct MessageRecord;
struct ReactionPreferenceStore;

inline constexpr u32 kMessageContextQuickReactionCount = 4;
#if defined(MAICORD_TOUCH_SHELL)
// A touch sheet's reaction tiles: five quick reactions, then Add reaction (capture 01).
inline constexpr u32 kMessageContextQuickReactionSlots = 5;
#else
inline constexpr u32 kMessageContextQuickReactionSlots = kMessageContextQuickReactionCount;
#endif
inline constexpr u32 kMessageContextMaximumItems = 21;
inline constexpr u32 kMessageContextMaximumLinkBytes = 128;

enum class MessageContextAction : u32 {
    none,
    quick_reaction_0,
    quick_reaction_1,
    quick_reaction_2,
    quick_reaction_3,
    add_reaction,
    view_reactions,
    edit_message,
    reply,
    copy_text,
    copy_message_link,
    delete_message,
    copy_id,
    retry_send,
    discard_failed,
    message_author,
    pin_message,
    unpin_message,
    forward_message,
    mark_unread,
    create_thread,
    apps_menu,
    remove_embeds,
    speak_message,
    report_message,
    // The touch sheet's own rows (message_context_sheet_order): Select text, the fifth quick reaction, the Edit of
    // the nudge under the reactions (the double tap's setting), and For Later's Bookmark Message and Create Reminder.
    select_text,
    quick_reaction_4,
    double_tap_reaction,
    bookmark_message,
    create_reminder,
};
inline constexpr MessageContextAction kMessageContextLastAction = MessageContextAction::report_message;

// Rows gated by facts the menu cannot see: loaded message commands, embed
// suppression authority (own message or Manage Messages with embeds shown),
// text-to-speech availability and report eligibility (others' messages).
struct MessageContextMenuExtras {
    bool apps, remove_embeds, speak, report;
#if defined(MAICORD_TOUCH_SHELL)
    // The double tap's reaction the touch sheet's nudge names (Discord's synced setting): a Unicode glyph, or a server
    // emoji's name with its ID. Empty names the sheet's first quick reaction.
    Utf8View double_tap_name;
    u64 double_tap_id;
    bool double_tap_animated;
    // For Later (app/chat/for_later.hpp): the message can be saved, and is a bookmark or a reminder.
    bool for_later, bookmarked, reminder;
#endif
};

enum class MessageContextMenuError : u8 { none, invalid_input, capacity };

struct MessageContextMenuResult {
    u32 count;
    MessageContextMenuError error;

    constexpr bool ok() const noexcept { return error == MessageContextMenuError::none; }
};

struct MessageContextMenuModel {
    PopupItem items[kMessageContextMaximumItems];
    u16 quick_catalog_indices[kMessageContextQuickReactionSlots];
    u32 count;
};

struct MessageContextQuickReaction {
    Utf8View glyph;
    u32 catalog_index;
};

// Pin authority includes the caller's permission and mutation-in-flight gates.
// Only authoritative messages expose pin actions; the retained pinned flag selects
// one semantic Pin or Unpin action. Revalidate that state before dispatch.
// A valid request resets `model` and builds into it: callers declare it without `{}`.
MessageContextMenuResult message_context_menu_build(
    MessageContextMenuModel* model,
    const MessageRecord& message, bool can_edit_authoritative,
    bool can_delete_authoritative, bool has_reactions,
    const ReactionPreferenceStore* preferences = nullptr, bool can_message_author = false,
    bool can_pin_authoritative = false, bool can_forward_authoritative = false,
    bool can_mark_unread_authoritative = false, bool reply_target_deleted = false,
    bool can_create_thread_authoritative = false, bool developer_mode = true,
    MessageContextMenuExtras extras = {}) noexcept;
bool message_context_menu_resolve_quick_reaction(
    const MessageContextMenuModel& model, u32 action,
    MessageContextQuickReaction* reaction) noexcept;
u32 message_context_format_snowflake(u64 value, const Slice<char>& output) noexcept;
u32 message_context_format_link(u64 guild_id, u64 channel_id, u64 message_id,
                                const Slice<char>& output) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// The message sheet of a touch screen (Discord's long-press message sheet): the popup rows of
// message_context_controller_open in the mobile order. Six reaction tiles lead (the five quick reactions of `menu`,
// then Add reaction), then the double-tap reaction nudge with its Edit; the cards follow, Delete and Report last.
// `items` holds `count` rows and room for more; returns the new count.
u32 message_context_sheet_order(Slice<PopupItem> items, u32 count, const MessageContextMenuModel& menu,
                                 const MessageContextMenuExtras& extras) noexcept;
#endif

} // namespace maicord
