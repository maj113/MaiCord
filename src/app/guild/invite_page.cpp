#include "invite_page.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/model/chat/message_composer.hpp"

namespace maicord::app_detail {
namespace {
constexpr Utf8View kShare[]{utf8_literal("Share Invite"), utf8_literal("Copy Link")};
constexpr UiSettingsControlPresentation kPlain{UiSettingsVariant::standard, 0, kUiSettingsNoDefault};
constexpr Utf8View kInviteUrl = utf8_literal("https://discord.gg/");
}

void invite_page_project(const InvitePageView& view, const ControlRows& rows) noexcept {
    auto& share = control_row_add(rows, invite_page_share, {}, {}, UiSettingsControlKind::buttons, view.sentence.bytes != 0,
                                  false, kPlain);
    share.choices = {kShare, 2};
    control_row_add(rows, invite_page_search, {}, {}, UiSettingsControlKind::edit, true, false, kPlain).editor =
        view.search;
    if (view.sentence.bytes)
        control_row_add(rows, invite_page_age, view.sentence, {}, UiSettingsControlKind::footnote, true, false, kPlain)
            .action_label = view.can_edit ? utf8_literal("Edit invite link.") : Utf8View{};
    if (!view.rows.count) {
        control_row_add(rows, invite_page_empty, utf8_literal("No friends to invite"),
                        utf8_literal("Friends you add show here, and you can send them this invite."),
                        UiSettingsControlKind::notice, true, false, kPlain);
        return;
    }
    for (u32 i = 0; i < view.rows.count && i < kInvitePageRows; ++i) {
        const InvitePageRow& row = view.rows[i];
        const bool open = row.send == InvitePageSend::idle || row.send == InvitePageSend::failed;
        const u32 index = *rows.count;
        auto& control = control_row_add(rows, invite_page_row + i, row.name, {}, UiSettingsControlKind::action, open,
                                        false, {UiSettingsVariant::standard, ui_settings_presentation_avatar,
                                                kInvitePageAvatar});
        control.action_label = row.send == InvitePageSend::sent     ? utf8_literal("Sent")
                               : row.send == InvitePageSend::failed ? utf8_literal("Retry")
                                                                    : utf8_literal("Invite");
        if (*rows.count > index && rows.avatar_media && view.avatars)
            rows.avatar_media[index] = view.avatars[i];
    }
}

u32 invite_page_row_index(u64 control) noexcept {
    return control >= invite_page_row && control < invite_page_row + kInvitePageRows
               ? static_cast<u32>(control - invite_page_row)
               : ~0u;
}

void invite_link_page_project(const InviteLinkView& view, const ControlRows& rows) noexcept {
    auto& expiry = control_row_add(rows, invite_link_expiry, utf8_literal("Expire After"), {},
                                   UiSettingsControlKind::choice, view.editable, false, kPlain);
    expiry.choices = view.expiry;
    expiry.selected_choice = view.expiry_choice;
    auto& uses = control_row_add(rows, invite_link_uses, utf8_literal("Max Uses"), {}, UiSettingsControlKind::choice,
                                 view.editable, false, kPlain);
    uses.choices = view.uses;
    uses.selected_choice = view.uses_choice;
    control_row_add(rows, invite_link_temporary, utf8_literal("Temporary Membership"),
                    utf8_literal("Members are removed when they disconnect, unless they have a role."),
                    UiSettingsControlKind::toggle, view.editable, view.temporary, kPlain);
}

MessageComposerControllerResult invite_page_send(MessageComposerController* outbox, u64 channel_id, Utf8View code,
                                                 u64 author_id, u64 now_unix_ms, u64 now_monotonic_ms) noexcept {
    // The URL in a composer of its own: the outbox copies it, and the open channel's draft stays as it is.
    char storage[64];
    MessageComposer message{};
    const u32 bytes = kInviteUrl.bytes + code.bytes;
    MessageComposerControllerResult refused{};
    refused.error = MessageComposerControllerError::invalid_input;
    if (!channel_id || !code.bytes || bytes > sizeof(storage) ||
        !message_composer_initialize(&message, {storage, sizeof(storage)}))
        return refused;
    char text[64];
    copy_bytes(text, kInviteUrl.data, kInviteUrl.bytes);
    copy_bytes(text + kInviteUrl.bytes, code.data, code.bytes);
    if (!message_composer_restore(&message, channel_id, {text, bytes}, bytes, bytes)) return refused;
    return message_composer_controller_queue_text(outbox, &message, author_id, now_unix_ms, now_monotonic_ms);
}
}
#endif
