#pragma once
#include "maicord/model/guild/member_moderation.hpp"

namespace maicord {
struct PopupItem;

// Popup action identities owned by member moderation; choices are indexed.
struct MemberModerationMenuActions {
    u32 nickname, timeout, end_timeout, kick, ban, disconnect, move, choice_first;
};

// Appends the moderation section (nothing when no action is visible).
// Visible-but-gated actions are listed disabled with the blocking reason.
u32 member_context_moderation_build(const ModerationCapabilities&, const MemberModerationMenuActions&,
                                    const Slice<PopupItem>&) noexcept;
// Timeout length choices, in kModerationTimeoutChoices order.
u32 member_context_timeout_choices(const MemberModerationMenuActions&, const Slice<PopupItem>&) noexcept;

} // namespace maicord
