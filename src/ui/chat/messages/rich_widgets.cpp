
#include "maicord/ui/chat/messages/scene.hpp"
#include "maicord/ui/chat/messages/component_layout.hpp"
// Not machine-outlined (see scene.cpp).
#pragma clang attribute push([[clang::no_outline]], apply_to = function)

namespace maicord {
namespace {

UiLayoutStyle region_style(float height, UiLayoutFlow flow) noexcept {
    UiLayoutStyle style = ui_layout_style();
    style.flow = flow;
    style.width = ui_layout_fill();
    style.height = ui_layout_fixed(height);
    style.horizontal_alignment = UiLayoutAlignment::stretch;
    style.flags = static_cast<u16>(ui_layout_node_visible | ui_layout_node_allow_zero_size);
    return style;
}

UiLayoutStyle reaction_region_style(float height) noexcept {
    UiLayoutStyle style =
        region_style(height, height > 0.0f ? UiLayoutFlow::horizontal_wrap : UiLayoutFlow::overlay);
    if (height > 0.0f) style.gap = message_reaction_metrics().gap;
    return style;
}

UiLayoutStyle item_style(float height) noexcept { return region_style(height, UiLayoutFlow::overlay); }

inline UiLayoutStyle reaction_button_style(float width) noexcept {
    UiLayoutStyle style = ui_layout_style();
    style.width = ui_layout_fixed(width);
    const MessageReactionLayoutMetrics& metrics = message_reaction_metrics();
    style.height = ui_layout_fixed(metrics.button_height);
    style.padding = UiInsets{metrics.content_left_padding, metrics.content_top_padding, metrics.content_right_padding,
                             metrics.content_top_padding};
    return style;
}

// A group exists only while its row has something to put in it; an absent
// group is the invalid handle and counts as built.
constexpr UiWidgetResult kAbsentWidget{UiWidgetError::none, {kInvalidUiWidgetSlot, 0}};

UiWidgetResult add_group(UiWidgetManager* manager, UiWidgetHandle parent, u32 id, const char* name,
                         float height, bool present, bool reactions, float gap = 0.0f) noexcept {
    if (!present) return kAbsentWidget;
    UiLayoutStyle style = reactions ? reaction_region_style(height) : region_style(height, UiLayoutFlow::vertical);
    if (!reactions) style.gap = gap;
    return ui_widget_manager_add_prevalidated(
        manager, parent,
        UiWidgetDesc{id, UiWidgetKind::container, ui_widget_enabled,
                     UiLayoutNodeDesc{Utf8View{name, c_string_length(name)}, style, UiSize{}}});
}

UiWidgetResult add_item(UiWidgetManager* manager, UiWidgetHandle parent, u32 id, const char* name,
                        UiWidgetKind kind, u16 flags, float height) noexcept {
    return ui_widget_manager_add_prevalidated(
        manager, parent,
        UiWidgetDesc{id, kind, flags,
                     UiLayoutNodeDesc{Utf8View{name, c_string_length(name)}, item_style(height), UiSize{}}});
}

UiWidgetResult add_reaction(UiWidgetManager* manager, UiWidgetHandle parent, u32 id, float width) noexcept {
    return ui_widget_manager_add_prevalidated(
        manager, parent,
        UiWidgetDesc{id, UiWidgetKind::button,
                     static_cast<u16>(ui_widget_enabled | ui_widget_hit_test | ui_widget_focusable),
                     {utf8_literal("ReactionButton"), reaction_button_style(width)}});
}

bool set_fixed_height(UiWidgetManager* manager, UiWidgetHandle handle, float height) noexcept {
    if (!ui_extent_valid(height)) return false;
    UiLayoutNode* node = ui_widget_manager_layout_node(manager, handle);
    if (!node) return false;
    node->spec.style.height = ui_layout_fixed(height);
    return true;
}

// Absent groups (structure_matches proves the row has no such items) take no height.
bool set_group_height(UiWidgetManager* manager, UiWidgetHandle handle, float height) noexcept {
    return handle.slot == kInvalidUiWidgetSlot ? ui_extent_valid(height) : set_fixed_height(manager, handle, height);
}

inline bool set_fixed_width(UiWidgetManager* manager, UiWidgetHandle handle, float width) noexcept {
    if (!ui_extent_valid(width) || width <= 0.0f) return false;
    UiLayoutNode* node = ui_widget_manager_layout_node(manager, handle);
    if (!node) return false;
    node->spec.style.width = ui_layout_fixed(width);
    return true;
}

bool set_interaction(UiWidgetManager* manager, UiWidgetHandle handle, bool interactive) noexcept {
    UiWidget* widget = ui_widget_manager_resolve(manager, handle);
    if (!widget) return false;
    widget->kind = interactive ? UiWidgetKind::button : UiWidgetKind::container;
    widget->flags =
        static_cast<u16>(ui_widget_enabled | (interactive ? ui_widget_hit_test | ui_widget_focusable : 0));
    return true;
}

// The rich store admits no more items than the gateway maxima and no component before its parent; the scene finds
// at most kMessageInviteCardMaximum invites.
bool build_preflight(UiWidgetManager& manager, UiWidgetHandle parent, u32 row_widget_id,
                     const MessageRichRecord* rich, bool poll, u32 invites, bool edited) noexcept {
    const u32 reaction_count = rich ? rich->reaction_count : 0;
    const u32 attachment_count = rich ? rich->attachment_count : 0;
    const u32 embed_count = rich ? rich->embed_count : 0;
    const u32 sticker_count = rich ? rich->sticker_count : 0;
    const u32 component_count = rich ? rich->component_count : 0;
    const u32 notice_count = rich && rich->truncations != 0 ? 1u : 0u;
    if (row_widget_id > ~0u - (kMessageSceneWidgetsPerRow - 1u)) return false;
    const UiLayoutNode* parent_node = ui_widget_manager_layout_node(manager, parent);
    const u32 child_count =
        reaction_count + attachment_count + embed_count + sticker_count + component_count + notice_count + invites +
        (rich && message_rich_reaction_add(*rich) ? 1u : 0u);
    const u32 required = 1u + (reaction_count != 0 ? 1u : 0u) + (attachment_count != 0 ? 1u : 0u) +
                         (embed_count != 0 ? 1u : 0u) + (sticker_count != 0 ? 1u : 0u) +
                         (component_count != 0 ? 1u : 0u) + (invites != 0 ? 1u : 0u) + (edited ? 1u : 0u) +
                         (rich && message_rich_has_thread_card(*rich) ? 1u : 0u) + child_count + (poll ? 1u : 0u);
    u32 extra_depth = child_count != 0 ? 2u : 1u;
    u8 component_depth[kGatewayMessageComponentMaximum]{};
    for (u32 i = 0; i < component_count; ++i) {
        const u16 component_parent = rich->components[i].parent;
        component_depth[i] =
            component_parent == 0xFFFFu ? 2 : static_cast<u8>(component_depth[component_parent] + 1);
        extra_depth = maximum(extra_depth, static_cast<u32>(component_depth[i]));
    }
    return parent_node && static_cast<u32>(parent_node->depth) + extra_depth < kMaximumUiLayoutDepth &&
           required <= kInvalidUiWidgetSlot - manager.count &&
           ui_widget_manager_reserve(&manager, manager.count + required);
}

} // namespace

static void message_rich_widgets_reset_handles(MessageSceneRowWidget* row) noexcept {
    row->attachments = ui_widget_invalid_handle();
    row->embeds = ui_widget_invalid_handle();
    row->stickers = ui_widget_invalid_handle();
    row->components = ui_widget_invalid_handle();
    row->reactions = ui_widget_invalid_handle();
    row->notice = ui_widget_invalid_handle();
    row->edited = ui_widget_invalid_handle();
    row->poll = ui_widget_invalid_handle();
    row->thread = ui_widget_invalid_handle();
    row->invites = ui_widget_invalid_handle();
    row->reaction_first = ui_widget_invalid_handle();
    row->item_first = ui_widget_invalid_handle();
#if defined(MAICORD_TOUCH_SHELL)
    row->reaction_add = false;
#endif
    row->reaction_button_count = 0;
    row->attachment_item_count = 0;
    row->embed_item_count = 0;
    row->sticker_item_count = 0;
    row->component_item_count = 0;
    row->notice_item_count = 0;
    row->invite_item_count = 0;
}

bool message_rich_widgets_structure_matches(const MessageSceneRowWidget& row, const MessageRichRecord* rich,
                                            bool poll, u32 invites, bool edited) noexcept {
    const u8 reaction_count = rich ? rich->reaction_count : 0;
    const u8 attachment_count = rich ? rich->attachment_count : 0;
    const u8 embed_count = rich ? rich->embed_count : 0;
    const u8 sticker_count = rich ? rich->sticker_count : 0;
    const u8 component_count = rich ? rich->component_count : 0;
    const u8 notice_count = rich && rich->truncations != 0 ? 1 : 0;
    return (row.poll_content_revision != 0) == poll && (!poll || row.poll.slot != kInvalidUiWidgetSlot) &&
           (row.thread.slot != kInvalidUiWidgetSlot) == (rich && message_rich_has_thread_card(*rich)) &&
           row.reaction_button_count == reaction_count && row.attachment_item_count == attachment_count &&
           row.embed_item_count == embed_count && row.sticker_item_count == sticker_count &&
           row.component_item_count == component_count && row.notice_item_count == notice_count &&
           row.invite_item_count == invites && row.component_structure == message_component_structure(rich) &&
           (row.edited.slot != kInvalidUiWidgetSlot) == edited
#if defined(MAICORD_TOUCH_SHELL)
           // The touch shell's add pill: the button after the reactions.
           && (rich && message_rich_reaction_add(*rich)) == row.reaction_add
#endif
        ;
}

bool message_rich_widgets_build(UiWidgetManager* manager, UiWidgetHandle parent, u32 row_widget_id,
                                const MessageRichRecord* rich, MessageSceneRowWidget* row, u32 invites,
                                bool edited) noexcept {
    if (!build_preflight(*manager, parent, row_widget_id, rich, row->poll_content_revision != 0, invites, edited))
        return false;
    message_rich_widgets_reset_handles(row);
    row->reaction_button_count = rich ? rich->reaction_count : 0;
    row->attachment_item_count = rich ? rich->attachment_count : 0;
    row->embed_item_count = rich ? rich->embed_count : 0;
    row->sticker_item_count = rich ? rich->sticker_count : 0;
    row->component_item_count = rich ? rich->component_count : 0;
    row->notice_item_count = rich && rich->truncations != 0 ? 1 : 0;
    row->invite_item_count = static_cast<u8>(invites);
    if (row->poll_content_revision) {
        const auto poll =
            add_item(manager, parent, row_widget_id + kMessageSceneWidgetsPerContent - 1u, "Poll",
                     row->poll_unavailable ? UiWidgetKind::container : UiWidgetKind::button,
                     static_cast<u16>(ui_widget_enabled |
                                      (row->poll_unavailable ? ui_widget_block_input
                                                             : ui_widget_hit_test | ui_widget_focusable)),
                     row->poll_height);
        if (!poll.ok()) return false;
        row->poll = poll.handle;
    }
    const UiWidgetResult attachments = add_group(manager, parent, row_widget_id + 6u, "Attachments",
                                                 row->rich_layout.attachments, row->attachment_item_count != 0, false);
    const UiWidgetResult embeds = add_group(manager, parent, row_widget_id + 7u, "Embeds", row->rich_layout.embeds,
                                            row->embed_item_count != 0, false);
    const UiWidgetResult stickers =
        add_group(manager, parent, row_widget_id + 8u, "Stickers", row->rich_layout.stickers,
                  row->sticker_item_count != 0, false, kDefaultMessageStickerLayoutMetrics.gap);
    const UiWidgetResult components =
        add_group(manager, parent, row_widget_id + 9u, "Components", row->rich_layout.components,
                  row->component_item_count != 0, false, message_component_root_gap(rich));
    const UiWidgetResult invite_group =
        add_group(manager, parent, row_widget_id + 13u, "Invites", row->rich_layout.invites, invites != 0, false,
                  kMessageInviteCardGap);
    // The "(edited)" line of a message without text: after the accessories, before the reactions.
    const UiWidgetResult edited_group = add_group(manager, parent, row_widget_id + 14u, "Edited",
                                                  row->rich_layout.edited, edited, false);
    const UiWidgetResult reactions = add_group(manager, parent, row_widget_id + 10u, "Reactions",
                                               row->rich_layout.reactions, row->reaction_button_count != 0, true);
    const UiWidgetResult notice =
        add_group(manager, parent, row_widget_id + 11u, "Notice", row->rich_layout.notice, true, false);
    const bool thread_card = row->rich_layout.thread > 0.0f;
    const UiWidgetResult thread =
        rich && message_rich_has_thread_card(*rich)
            ? add_item(manager, parent, row_widget_id + 12u, "ThreadCard",
                       thread_card ? UiWidgetKind::button : UiWidgetKind::container,
                       static_cast<u16>(ui_widget_enabled |
                                        (thread_card ? ui_widget_hit_test | ui_widget_focusable : 0)),
                       row->rich_layout.thread)
            : kAbsentWidget;
    if (!attachments.ok() || !embeds.ok() || !stickers.ok() || !components.ok() || !reactions.ok() ||
        !notice.ok() || !thread.ok() || !invite_group.ok() || !edited_group.ok())
        return false;
    row->invites = invite_group.handle;
    row->edited = edited_group.handle;
    row->thread = thread.handle;
    row->attachments = attachments.handle;
    row->embeds = embeds.handle;
    row->stickers = stickers.handle;
    row->components = components.handle;
    row->reactions = reactions.handle;
    row->notice = notice.handle;
    row->component_structure = message_component_structure(rich);

    // Each widget below takes the next slot: the buttons are consecutive from reaction_first, the items in build
    // order from item_first (message_scene_reaction_widget, message_scene_rich_item_widget).
    if (row->reaction_button_count) row->reaction_first = {static_cast<u16>(manager->count), manager->generation};
    for (u32 index = 0; index < row->reaction_button_count; ++index) {
        const UiWidgetResult button =
            add_reaction(manager, reactions.handle, row_widget_id + kMessageSceneBaseWidgetsPerRow + index,
                         row->reaction_widths[index] > 0.0f
                             ? row->reaction_widths[index]
                             : message_rich_reaction_button_width(rich->reactions[index]));
        if (!button.ok() ||
            (!message_rich_display().reactions && !set_interaction(manager, button.handle, false)))
            return false;
    }
#if defined(MAICORD_TOUCH_SHELL)
    // The touch client's add pill (message_rich_reaction_add): one more button after the reactions.
    if (rich && message_rich_reaction_add(*rich)) {
        if (!add_reaction(manager, reactions.handle,
                          row_widget_id + kMessageSceneBaseWidgetsPerRow + row->reaction_button_count,
                          kTouchMessageReactionAddWidth)
                 .ok())
            return false;
        row->reaction_add = true;
    }
#endif
    if (row->attachment_item_count + row->embed_item_count + row->sticker_item_count + row->component_item_count +
        row->invite_item_count + row->notice_item_count)
        row->item_first = {static_cast<u16>(manager->count), manager->generation};

    const u32 rich_id = row_widget_id + kMessageSceneBaseWidgetsPerRow + kGatewayMessageReactionMaximum;
    const auto add_slot = [&](UiWidgetHandle group, u32 slot, const char* name,
                              bool interactive) __attribute__((always_inline)) noexcept {
        const u16 flags = static_cast<u16>(ui_widget_enabled |
                                           (interactive ? ui_widget_hit_test | ui_widget_focusable : 0));
        return add_item(manager, group, rich_id + slot, name,
                        interactive ? UiWidgetKind::button : UiWidgetKind::container, flags,
                        row->rich_item_layout.heights[slot])
            .ok();
    };
    for (u32 index = 0; index < row->attachment_item_count; ++index)
        if (!add_slot(attachments.handle, kMessageRichAttachmentItemOffset + index, "AttachmentItem",
                      rich->attachments[index].url.bytes != 0))
            return false;
    for (u32 index = 0; index < row->embed_item_count; ++index)
        if (!add_slot(embeds.handle, kMessageRichEmbedItemOffset + index, "EmbedItem",
                      rich->embeds[index].url.bytes != 0 && message_rich_display().embeds))
            return false;
    for (u32 index = 0; index < row->sticker_item_count; ++index)
        if (!add_slot(stickers.handle, kMessageRichStickerItemOffset + index, "StickerItem", true))
            return false;
    for (u32 index = 0; index < row->component_item_count; ++index) {
        const u32 slot = kMessageRichComponentItemOffset + index;
        const bool interactive = message_component_hit_target(rich->components[index]);
        const u16 parent_index = rich->components[index].parent;
        const auto component_parent =
            parent_index == 0xFFFFu
                ? components.handle
                : message_scene_rich_item_widget(*row, MessageSceneRichItemKind::component, parent_index);
        const UiWidgetResult item = ui_widget_manager_add_prevalidated(
            manager, component_parent,
            UiWidgetDesc{rich_id + slot,
                         interactive ? UiWidgetKind::button : UiWidgetKind::container,
                         static_cast<u16>(ui_widget_enabled |
                                          (interactive ? ui_widget_hit_test | ui_widget_focusable : 0)),
                         {utf8_literal("ComponentItem"),
                          message_component_style(*rich, index, row->rich_item_layout)}});
        if (!item.ok()) return false;
    }
    for (u32 index = 0; index < row->invite_item_count; ++index)
        if (!add_slot(invite_group.handle, kMessageRichInviteItemOffset + index, "InviteItem", true))
            return false;
    return row->notice_item_count == 0 ||
           add_item(manager, notice.handle, rich_id + kMessageRichNoticeItemOffset, "NoticeItem", UiWidgetKind::text,
                    ui_widget_enabled, row->rich_item_layout.heights[kMessageRichNoticeItemOffset])
               .ok();
}

bool message_rich_widgets_apply(UiWidgetManager* manager, const MessageRichRecord* rich,
                                MessageSceneRowWidget* row) noexcept {
    if (!message_rich_widgets_structure_matches(*row, rich, row->poll_content_revision != 0,
                                                row->invite_item_count, row->edited.slot != kInvalidUiWidgetSlot) ||
        !set_group_height(manager, row->edited, row->rich_layout.edited) ||
        !set_group_height(manager, row->invites, row->rich_layout.invites) ||
        (row->poll_content_revision && (!set_fixed_height(manager, row->poll, row->poll_height) ||
                                        !set_interaction(manager, row->poll, !row->poll_unavailable))) ||
        !set_group_height(manager, row->attachments, row->rich_layout.attachments) ||
        !set_group_height(manager, row->embeds, row->rich_layout.embeds) ||
        !set_group_height(manager, row->stickers, row->rich_layout.stickers) ||
        !set_group_height(manager, row->components, row->rich_layout.components) ||
        !set_group_height(manager, row->reactions, row->rich_layout.reactions) ||
        !set_group_height(manager, row->notice, row->rich_layout.notice) ||
        !set_group_height(manager, row->thread, row->rich_layout.thread) ||
        (row->thread.slot != kInvalidUiWidgetSlot &&
         !set_interaction(manager, row->thread, row->rich_layout.thread > 0.0f))) {
        return false;
    }
    if (row->poll_unavailable) {
        auto* poll = ui_widget_manager_resolve(manager, row->poll);
        if (!poll) return false;
        poll->flags |= ui_widget_block_input;
    }
    // The structure matches, so a row with items has a rich record with the same counts.
    UiWidgetHandle button = row->reaction_first;
    for (u32 index = 0; index < row->reaction_button_count; ++index, ++button.slot) {
        if (!set_fixed_width(manager, button,
                             row->reaction_widths[index] > 0.0f
                                 ? row->reaction_widths[index]
                                 : message_rich_reaction_button_width(rich->reactions[index])) ||
            !set_interaction(manager, button, message_rich_display().reactions))
            return false;
    }
    // The items in build order from item_first: each kind's first item-layout slot and its count.
    const u32 items[6][2]{{kMessageRichAttachmentItemOffset, row->attachment_item_count},
                          {kMessageRichEmbedItemOffset, row->embed_item_count},
                          {kMessageRichStickerItemOffset, row->sticker_item_count},
                          {kMessageRichComponentItemOffset, row->component_item_count},
                          {kMessageRichInviteItemOffset, row->invite_item_count},
                          {kMessageRichNoticeItemOffset, row->notice_item_count}};
    UiWidgetHandle item = row->item_first;
    for (const auto& kind : items)
        for (u32 slot = kind[0]; slot < kind[0] + kind[1]; ++slot, ++item.slot)
            if (!set_fixed_height(manager, item, row->rich_item_layout.heights[slot])) return false;
    const auto at = [first = row->item_first](u32 position) noexcept {
        return UiWidgetHandle{static_cast<u16>(first.slot + position), first.generation};
    };
    const u32 components = row->attachment_item_count + row->embed_item_count + row->sticker_item_count;
    for (u32 index = 0; index < row->component_item_count; ++index) {
        const UiWidgetHandle component = at(components + index);
        auto* node = ui_widget_manager_layout_node(manager, component);
        if (!node) return false;
        node->spec.style = message_component_style(*rich, index, row->rich_item_layout);
        if (!set_interaction(manager, component, message_component_hit_target(rich->components[index])))
            return false;
    }
    for (u32 index = 0; index < row->attachment_item_count; ++index) {
        if (!set_interaction(manager, at(index), rich->attachments[index].url.bytes != 0)) return false;
    }
    for (u32 index = 0; index < row->embed_item_count; ++index) {
        if (!set_interaction(manager, at(row->attachment_item_count + index),
                             rich->embeds[index].url.bytes != 0 && message_rich_display().embeds))
            return false;
    }
    return true;
}

} // namespace maicord
#pragma clang attribute pop
