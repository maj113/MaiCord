#include "maicord/ui/guild/member_context_policy.hpp"
#include "maicord/core/name_list.hpp"
#include "maicord/ui/shell/popup_scene.hpp"

namespace maicord {

namespace {
Utf8View member_context_block_text(ModerationBlock block) noexcept {
    switch (block) {
    case ModerationBlock::unresolved: return utf8_literal("Member details are still loading");
    case ModerationBlock::target_owner: return utf8_literal("Server owner");
    case ModerationBlock::hierarchy: return utf8_literal("Their role is not below yours");
    case ModerationBlock::target_admin: return utf8_literal("Administrators can't be timed out");
    case ModerationBlock::two_factor: return utf8_literal("Requires two-factor authentication");
    default: return {};
    }
}
} // namespace

u32 member_context_moderation_build(const ModerationCapabilities& capabilities,
                                    const MemberModerationMenuActions& actions, const Slice<PopupItem>& output) noexcept {
    struct Entry {
        u8 bit, submenu;
        Utf8View label;
        u32 action;
        bool danger;
    };
    // Disconnect and Move to come first: they act on the voice session, and the rows below act on the membership.
    const Entry entries[] = {
        {moderation_action_disconnect, false, utf8_literal("Disconnect"), actions.disconnect, true},
        {moderation_action_move, true, utf8_literal("Move to"), actions.move, false},
        {moderation_action_nickname, false, utf8_literal("Edit nickname"), actions.nickname, false},
        {moderation_action_timeout, false, utf8_literal("Time out"), actions.timeout, false},
        {moderation_action_end_timeout, false, utf8_literal("End timeout"), actions.end_timeout, false},
        {moderation_action_kick, false, utf8_literal("Remove from server"), actions.kick, true},
        {moderation_action_ban, false, utf8_literal("Ban from server"), actions.ban, true},
    };
    u32 needed = 0;
    for (const auto& entry : entries) needed += (capabilities.visible & entry.bit) ? 1u : 0u;
    if (!needed || !output.data || output.count < needed) return 0;
    const Utf8View reason = member_context_block_text(capabilities.block);
    u32 used = 0;
    for (const auto& entry : entries) {
        if (!(capabilities.visible & entry.bit)) continue;
        const bool allowed = (capabilities.allowed & entry.bit) != 0;
        PopupItem item{};
        item.label = entry.label;
        item.action = entry.action;
        item.flags = static_cast<u16>((allowed ? popup_item_enabled : 0u) |
                                      (entry.danger && allowed ? popup_item_danger : 0u) |
                                      (used == 0 ? popup_item_separator_before : 0u));
        if (!allowed) item.detail = reason;
        if (entry.submenu)
            item.presentation = ui_menu_row_presentation(UiIcon::chevron_right, false, UiMenuIconPlacement::trailing);
        output[used++] = item;
    }
    return used;
}

u32 member_context_timeout_choices(const MemberModerationMenuActions& actions, const Slice<PopupItem>& output) noexcept {
    static constexpr char kLabels[] = "60 seconds\0" "5 minutes\0" "10 minutes\0" "1 hour\0" "1 day\0" "1 week\0";
    constexpr u32 kCount = sizeof(kModerationTimeoutChoices) / sizeof(u32);
    static_assert(name_list_count(kLabels) == kCount);
    if (!output.data || output.count < kCount) return 0;
    u32 i = 0;
    for (NameList name{kLabels}; name; name.next(), ++i)
        popup_item_set(&output[i], name.name(), actions.choice_first + i, popup_item_enabled);
    return kCount;
}

} // namespace maicord
