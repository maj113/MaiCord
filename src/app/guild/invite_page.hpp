#pragma once
// The touch shell's invite page: the mobile app's "Invite a friend" as the rows of
// the invite dialog (lifecycle.cpp), and its "Link Settings" page. Discord shows the invite as a bottom sheet opened at
// its full height; the touch shell pushes it as a full-height settings page, as it does every dialog.
#if defined(MAICORD_TOUCH_SHELL)
#include "control_rows.hpp"
#include "maicord/app/chat/composer/message_composer_controller.hpp"

namespace maicord::app_detail {
// A row's invite: not sent, on its way (a friend's DM opening, then the message), sent, or failed (Retry).
enum class InvitePageSend : u8 { idle, sending, sent, failed };
// A conversation or a friend the invite can go to: the DM's or group DM's channel, else the friend's user.
struct InvitePageRow {
    u64 id;
    Utf8View name;
    InvitePageSend send;
};
struct InvitePageView {
    Utf8View placeholder; // the search field's: "Invite friends to {server}"
    Utf8View sentence;    // when the link expires; empty while it generates
    bool can_edit;        // "Edit invite link." follows the sentence
    const UiSettingsEditor* search;
    ConstSlice<InvitePageRow> rows;
    // Parallel to rows: each row's avatar (an invalid key keeps the initials).
    const UiSettingsAvatarMedia* avatars;
};
// The page's controls: the share buttons (Share Invite, Copy Link), the search field, the link's age with its link,
// the empty state, then the rows from invite_page_row on.
enum : u64 {
    invite_page_share = 0x494E'5600,
    invite_page_search,
    invite_page_age,
    invite_page_empty,
    invite_page_row = 0x494E'5700,
};
inline constexpr u32 kInvitePageRows = 48;
// A row's avatar, as Discord's table rows (Avatar REFRESH_MEDIUM_32).
inline constexpr u16 kInvitePageAvatar = 32;
inline constexpr Utf8View kInvitePageTitle = utf8_literal("Invite a friend");
inline constexpr Utf8View kInviteLinkPageTitle = utf8_literal("Link Settings");
// Appends the page's rows (share, search, age, rows or the empty state).
void invite_page_project(const InvitePageView& view, const ControlRows& rows) noexcept;
// The index of the conversation row a control is, or ~0u.
u32 invite_page_row_index(u64 control) noexcept;

// The Link Settings page: Expire After and Max Uses (their current choices) and Temporary Membership. Save (the
// footer's) generates the new link.
enum : u64 { invite_link_expiry = 0x494E'5800, invite_link_uses, invite_link_temporary };
struct InviteLinkView {
    ConstSlice<Utf8View> expiry, uses;
    u32 expiry_choice, uses_choice;
    bool temporary, editable;
};
void invite_link_page_project(const InviteLinkView& view, const ControlRows& rows) noexcept;

// Queues the message an Invite sends to a conversation: the invite's URL
// as its content, an ordinary message with the client's nonce. The outbox sends it as POST /channels/{id}/messages.
MessageComposerControllerResult invite_page_send(MessageComposerController* outbox, u64 channel_id, Utf8View code,
                                                 u64 author_id, u64 now_unix_ms, u64 now_monotonic_ms) noexcept;
}
#endif
