#include "maicord/ui/chat/messages/context_menu.hpp"

#include "maicord/core/decimal.hpp"
#include "maicord/core/text_bank.hpp"
#include "maicord/model/chat/message_store.hpp"
#include "maicord/model/chat/reaction_preferences.hpp"
#include "maicord/ui/text/emoji_catalog.hpp"

namespace maicord {
namespace {

inline constexpr Utf8View kQuickReactionFallbackNames[] = {
    utf8_literal("hundred_points"),
    utf8_literal("thumbs_up"),
    utf8_literal("thumbs_down"),
    utf8_literal("red_heart"),
#if defined(MAICORD_TOUCH_SHELL)
    utf8_literal("loudly_crying_face"), // the fifth reaction tile of a touch sheet
#endif
};
constexpr u32 kQuickReactionFallbackCount = sizeof(kQuickReactionFallbackNames) / sizeof(kQuickReactionFallbackNames[0]);
// Each fallback's catalog index plus one, 0 until a lookup finds it: a name lookup scans the whole catalog, and the
// catalog is the same for the life of the process.
u16 g_quick_reaction_fallbacks[kQuickReactionFallbackCount];

u32 quick_reaction_fallback(u32 fallback) noexcept {
    if (!g_quick_reaction_fallbacks[fallback]) {
        const u32 index = emoji_catalog_find_name(kQuickReactionFallbackNames[fallback]);
        if (index > 0xFFFEu) return ~0u;
        g_quick_reaction_fallbacks[fallback] = static_cast<u16>(index + 1);
    }
    return g_quick_reaction_fallbacks[fallback] - 1u;
}

constexpr u32 action(MessageContextAction value) noexcept { return static_cast<u32>(value); }

void decorate_context_actions(MessageContextMenuModel* model) noexcept {
    // Indexed by MessageContextAction; UiIcon::count keeps the row's own presentation.
    static constexpr UiIcon icons[] = {
        UiIcon::count,        UiIcon::count,   UiIcon::count,       UiIcon::count,  UiIcon::count,
        UiIcon::add_reaction, UiIcon::emoji,   UiIcon::edit,        UiIcon::reply,  UiIcon::copy,
        UiIcon::link,         UiIcon::trash,   UiIcon::identifier,  UiIcon::retry,  UiIcon::trash,
        UiIcon::user,         UiIcon::pin,     UiIcon::unpin,       UiIcon::forwarded,
        UiIcon::direct_message, // mark unread: every row of the menu keeps an icon
        UiIcon::thread,       UiIcon::count,   UiIcon::eye_off,     UiIcon::speaker, UiIcon::flags};
    static_assert(sizeof(icons) / sizeof(icons[0]) == static_cast<u32>(kMessageContextLastAction) + 1);
    for (u32 index = 0; index < model->count; ++index) {
        auto& item = model->items[index];
        if (item.action < sizeof(icons) / sizeof(icons[0]) && icons[item.action] != UiIcon::count)
            item.presentation = ui_menu_row_presentation(icons[item.action]);
        else if (item.action == action(MessageContextAction::apps_menu))
            item.presentation =
                ui_menu_row_presentation(UiIcon::chevron_right, false, UiMenuIconPlacement::trailing);
    }
}

// The 64-byte row is mostly zero and padded: one out-of-line copy of its stores, so
// each call site passes only the label, the action and the flags.
__declspec(noinline) void push(MessageContextMenuModel* model, const Utf8View& label, MessageContextAction value,
                               u32 flags) noexcept {
    model->items[model->count++] = PopupItem{label, action(value), static_cast<u16>(flags), 0};
}

bool already_selected(const u16* selected, u32 count, u16 value) noexcept {
    for (u32 index = 0; index < count; ++index) {
        if (selected[index] == value) return true;
    }
    return false;
}

bool append_quick_reactions(MessageContextMenuModel* model,
                            const ReactionPreferenceStore* preferences) noexcept {
    const ConstSlice<EmojiCatalogEntry> catalog = unicode_emoji_catalog();
    u32 selected = 0;
    if (preferences) {
        const ConstSlice<ReactionEmojiRef> frequently = reaction_preferences_frequently(*preferences);
        for (u32 index = 0; index < frequently.count && selected < kMessageContextQuickReactionSlots;
             ++index) {
            const u16 catalog_index = frequently[index].catalog_index;
            if (frequently[index].custom() || catalog_index >= catalog.count ||
                already_selected(model->quick_catalog_indices, selected, catalog_index))
                continue;
            model->quick_catalog_indices[selected++] = catalog_index;
        }
    }
    for (u32 fallback = 0; fallback < kQuickReactionFallbackCount && selected < kMessageContextQuickReactionSlots;
         ++fallback) {
        // Catalog names are unique; an absent one is ~0u.
        const u32 index = quick_reaction_fallback(fallback);
        if (index <= 0xFFFEu && !already_selected(model->quick_catalog_indices, selected, static_cast<u16>(index)))
            model->quick_catalog_indices[selected++] = static_cast<u16>(index);
    }
    if (selected != kMessageContextQuickReactionSlots) return false;
    for (u32 index = 0; index < kMessageContextQuickReactionCount; ++index) {
        const u16 catalog_index = model->quick_catalog_indices[index];
        push(model, catalog[catalog_index].glyph(),
             static_cast<MessageContextAction>(action(MessageContextAction::quick_reaction_0) + index),
             popup_item_enabled | popup_item_emoji | popup_item_quick_reaction);
    }
    return true;
}
} // namespace

MessageContextMenuResult message_context_menu_build(MessageContextMenuModel* model,
                                                    const MessageRecord& message,
                                                    bool can_edit_authoritative,
                                                    bool can_delete_authoritative, bool has_reactions,
                                                    const ReactionPreferenceStore* preferences,
                                                    bool can_message_author, bool can_pin_authoritative,
                                                    bool can_forward_authoritative,
                                                    bool can_mark_unread_authoritative,
                                                    bool reply_target_deleted,
                                                    bool can_create_thread_authoritative,
                                                    bool developer_mode, MessageContextMenuExtras extras) noexcept {
    if (message.id == 0 || message.channel_id == 0)
        return MessageContextMenuResult{0, MessageContextMenuError::invalid_input};
    const bool failed = message.delivery == MessageDeliveryState::failed;
    // A local send in flight and a kept deleted message can only be copied.
    const bool pending = message.delivery == MessageDeliveryState::pending || message.delivery == MessageDeliveryState::retained;
    can_message_author = can_message_author && message.author_id != 0;
    const bool can_reply = message.type == 0 || message.type == 19 || message.type == 20 || message.type == 23;
    const u32 required = failed ? 3u
                         : pending
                             ? 1u
                             : 8u + (can_reply ? 1u : 0u) + (has_reactions ? 1u : 0u) + (can_edit_authoritative ? 1u : 0u) +
                                   (can_delete_authoritative ? 1u : 0u) + (can_message_author ? 1u : 0u) +
                                   (can_pin_authoritative ? 1u : 0u) + (can_forward_authoritative ? 1u : 0u) +
                                   (can_mark_unread_authoritative ? 1u : 0u) +
                                   (can_create_thread_authoritative ? 1u : 0u) + (extras.apps ? 1u : 0u) +
                                   (extras.remove_embeds ? 1u : 0u) + (extras.speak ? 1u : 0u) +
                                   (extras.report ? 1u : 0u);
    if (required > kMessageContextMaximumItems)
        return MessageContextMenuResult{0, MessageContextMenuError::capacity};

    reset_value(model);
    if (failed) {
        push(model,
             reply_target_deleted ? utf8_literal("The original message is deleted") : utf8_literal("Retry send"),
             MessageContextAction::retry_send, reply_target_deleted ? 0 : popup_item_enabled);
        push(model, utf8_literal("Copy text"), MessageContextAction::copy_text, popup_item_enabled);
        push(model, utf8_literal("Delete message"), MessageContextAction::discard_failed,
             popup_item_enabled | popup_item_danger | popup_item_separator_before);
        decorate_context_actions(model);
        return MessageContextMenuResult{model->count, MessageContextMenuError::none};
    }
    if (pending) {
        push(model, utf8_literal("Copy text"), MessageContextAction::copy_text, popup_item_enabled);
        decorate_context_actions(model);
        return MessageContextMenuResult{model->count, MessageContextMenuError::none};
    }

    if (!append_quick_reactions(model, preferences))
        return MessageContextMenuResult{0, MessageContextMenuError::invalid_input};
    push(model, utf8_literal("Add reaction"), MessageContextAction::add_reaction, popup_item_enabled);
    if (has_reactions)
        push(model, utf8_literal("View reactions"), MessageContextAction::view_reactions, popup_item_enabled);

    if (can_edit_authoritative)
        push(model, utf8_literal("Edit message"), MessageContextAction::edit_message,
             popup_item_enabled | popup_item_separator_before);
    if (can_message_author)
        push(model, utf8_literal("Message author"), MessageContextAction::message_author, popup_item_enabled);
    if (can_reply)
        push(model, utf8_literal("Reply"), MessageContextAction::reply,
             popup_item_enabled | (!can_edit_authoritative ? popup_item_separator_before : 0));
    if (can_forward_authoritative)
        push(model, utf8_literal("Forward"), MessageContextAction::forward_message, popup_item_enabled);
    if (can_create_thread_authoritative)
        push(model, utf8_literal("Create thread"), MessageContextAction::create_thread, popup_item_enabled);
    if (can_pin_authoritative) {
        const bool pinned = (message.presentation_flags & message_presentation_pinned) != 0;
        push(model, pinned ? utf8_literal("Unpin message") : utf8_literal("Pin message"),
             pinned ? MessageContextAction::unpin_message : MessageContextAction::pin_message, popup_item_enabled);
    }
    if (can_mark_unread_authoritative)
        push(model, utf8_literal("Mark unread"), MessageContextAction::mark_unread, popup_item_enabled);
    if (extras.remove_embeds)
        push(model, utf8_literal("Remove embeds"), MessageContextAction::remove_embeds, popup_item_enabled);
    if (extras.apps) push(model, utf8_literal("Apps"), MessageContextAction::apps_menu, popup_item_enabled);
    push(model, utf8_literal("Copy text"), MessageContextAction::copy_text,
         popup_item_enabled | popup_item_separator_before);
    push(model, utf8_literal("Copy message link"), MessageContextAction::copy_message_link,
         popup_item_enabled);
    if (extras.speak)
        push(model, utf8_literal("Speak message"), MessageContextAction::speak_message, popup_item_enabled);
    if (can_delete_authoritative)
        push(model, utf8_literal("Delete message"), MessageContextAction::delete_message,
             popup_item_enabled | popup_item_danger | popup_item_separator_before);
    if (extras.report)
        push(model, utf8_literal("Report message"), MessageContextAction::report_message,
             popup_item_enabled | popup_item_danger | (can_delete_authoritative ? 0 : popup_item_separator_before));
    if (developer_mode)
        push(model, utf8_literal("Copy message ID"), MessageContextAction::copy_id,
             popup_item_enabled | popup_item_separator_before);
    decorate_context_actions(model);
    return MessageContextMenuResult{model->count, MessageContextMenuError::none};
}

bool message_context_menu_resolve_quick_reaction(const MessageContextMenuModel& model, u32 value,
                                                 MessageContextQuickReaction* reaction) noexcept {
    const u32 first = action(MessageContextAction::quick_reaction_0);
#if defined(MAICORD_TOUCH_SHELL)
    // A touch sheet's fifth tile has its own action, after the others.
    const u32 slot = value == action(MessageContextAction::quick_reaction_4) ? kMessageContextQuickReactionCount
                     : value >= first && value < first + kMessageContextQuickReactionCount ? value - first
                                                                                          : ~0u;
    if (!reaction || model.count < kMessageContextQuickReactionCount || slot == ~0u) return false;
#else
    if (!reaction || model.count < kMessageContextQuickReactionCount || value < first ||
        value >= first + kMessageContextQuickReactionCount)
        return false;
    const u32 slot = value - first;
#endif
    const u32 catalog_index = model.quick_catalog_indices[slot];
    const ConstSlice<EmojiCatalogEntry> catalog = unicode_emoji_catalog();
    if (catalog_index >= catalog.count) return false;
    *reaction = MessageContextQuickReaction{catalog[catalog_index].glyph(), catalog_index};
    return true;
}

u32 message_context_format_snowflake(u64 value, const Slice<char>& output) noexcept {
    if (value == 0 || output.count == 0) return 0;
    if (decimal_digits(value) > output.count) return 0;
    return decimal_write(output.data, value);
}

u32 message_context_format_link(u64 guild_id, u64 channel_id, u64 message_id, const Slice<char>& output) noexcept {
    if (channel_id == 0 || message_id == 0) return 0;
    TextWriter writer{output};
    writer.add("https://discord.com/channels/");
    if (guild_id == 0) writer.add("@me");
    else writer.number(guild_id);
    writer.add("/");
    writer.number(channel_id);
    writer.add("/");
    writer.number(message_id);
    return writer.finish();
}

#if defined(MAICORD_TOUCH_SHELL)
namespace {
// Each MessageContextAction's place in the sheet: its card in the high four bits (0 the reaction tiles and the nudge,
// 3 the dangerous rows), its rank in the low four; 0x27 is the media and plugin rows' place.
constexpr u8 kSheetPlace[] = {0x27, 0x00, 0x01, 0x02, 0x03, 0x05, 0x23, 0x10, 0x11, 0x20, 0x28, 0x30, 0x2B, 0x11, 0x30,
                              0x26, 0x24, 0x24, 0x12, 0x22, 0x13, 0x25, 0x29, 0x2A, 0x31, 0x21, 0x04, 0x06, 0x24, 0x24};
static_assert(sizeof(kSheetPlace) == action(MessageContextAction::create_reminder) + 1);
u8 sheet_place(const PopupItem& item) noexcept {
    return item.action < sizeof(kSheetPlace) ? kSheetPlace[item.action] : u8{0x27};
}
// The nudge's label: "Double tap a message to " and the double tap's reaction.
char g_nudge[64];
} // namespace

u32 message_context_sheet_order(Slice<PopupItem> items, u32 count, const MessageContextMenuModel& menu,
                                 const MessageContextMenuExtras& extras) noexcept {
    const auto add = [&](Utf8View label, MessageContextAction value, u32 flags) noexcept {
        popup_item_set(&items[count], label, action(value), static_cast<u16>(flags));
        return &items[count++];
    };
    for (u32 index = 0; index < count && count < items.count; ++index)
        if (items[index].action == action(MessageContextAction::copy_text)) {
            add(utf8_literal("Select text"), MessageContextAction::select_text, popup_item_enabled)->presentation =
                ui_menu_row_presentation(UiIcon::select_all);
            break;
        }
    // Apps opens its own sheet: its glyph leads and its chevron trails (Discord's "Apps ›").
    for (u32 index = 0; index < count; ++index)
        if (items[index].action == action(MessageContextAction::apps_menu)) {
            items[index].presentation = ui_menu_row_presentation(UiIcon::command);
            items[index].media_flags |= kPopupItemSheetChevron;
        }
#if defined(__ANDROID__)
    // Android reads no messages aloud.
    for (u32 index = 0; index < count; ++index)
        if (items[index].action == action(MessageContextAction::speak_message)) {
            for (--count; index < count; ++index) items[index] = items[index + 1];
            break;
        }
#endif
    // The reaction tiles: the fifth quick reaction joins the four, and Add reaction becomes the sixth tile, a smiley.
    // Under them the nudge: "Double tap a message to {the double tap's reaction}" and its Edit; a server emoji shows
    // its picture.
    PopupItem* add_reaction = nullptr;
    for (u32 index = 0; index < count; ++index)
        if (items[index].action == action(MessageContextAction::add_reaction)) add_reaction = &items[index];
    const ConstSlice<EmojiCatalogEntry> catalog = unicode_emoji_catalog();
    const u16 fifth = menu.quick_catalog_indices[kMessageContextQuickReactionCount];
    if (add_reaction && count + 2 <= items.count && fifth < catalog.count && menu.count) {
        add_reaction->flags = static_cast<u16>(popup_item_enabled | popup_item_quick_reaction);
        add_reaction->presentation = ui_menu_row_presentation(UiIcon::emoji);
        add(catalog[fifth].glyph(), MessageContextAction::quick_reaction_4,
            popup_item_enabled | popup_item_emoji | popup_item_quick_reaction);
        const bool custom = extras.double_tap_id != 0;
        TextWriter nudge{{g_nudge, sizeof(g_nudge)}};
        nudge.add("Double tap a message to");
        if (!custom) {
            nudge.add(" ");
            nudge.add(extras.double_tap_name.bytes ? extras.double_tap_name : menu.items[0].label);
        }
        PopupItem* row = add({g_nudge, nudge.finish()}, MessageContextAction::double_tap_reaction,
                             popup_item_enabled | popup_item_group_title |
                                 (custom ? popup_item_emoji_preview : popup_item_emoji));
        row->detail = utf8_literal("Edit");
        if (custom) {
            row->media_id = extras.double_tap_id;
            row->media_flags = extras.double_tap_animated ? 1 : 0;
        }
    }
    // For Later after Pin (Discord's sheet; this sheet's sentence case): Bookmark message or Remove bookmark, then
    // Create or Edit reminder, which opens Remind Me.
    if (extras.for_later && count + 2 <= items.count) {
        add(extras.bookmarked ? utf8_literal("Remove bookmark") : utf8_literal("Bookmark message"),
            MessageContextAction::bookmark_message, popup_item_enabled)
            ->presentation = ui_menu_row_presentation(UiIcon::bookmark);
        PopupItem* remind = add(extras.reminder ? utf8_literal("Edit reminder") : utf8_literal("Create reminder"),
                                MessageContextAction::create_reminder, popup_item_enabled);
        remind->presentation = ui_menu_row_presentation(UiIcon::recent);
        remind->media_flags |= kPopupItemSheetChevron;
    }
    popup_items_sheet_cards(items, count, sheet_place);
    return count;
}
#endif

} // namespace maicord
