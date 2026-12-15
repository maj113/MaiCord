#include "maicord/ui/account/menu.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/utf.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/ui/account/switcher.hpp"
#endif

namespace maicord {
PopupSceneResult ui_account_menu_open_popup(PopupScene* scene, const UiAccountMenuModel& model,
                                            const UiRect& anchor, const UiRect& viewport) noexcept {
    const auto opened =
        popup_scene_open(scene, PopupKind::popover, model.user_id, ui_account_menu_items(model), anchor,
                         viewport, kUiAccountMenuWidth, true);
    if (opened.ok() && scene->active) popup_scene_set_gradient_panel(scene);
    return opened;
}
namespace {
bool valid_identity_label(const Utf8View& value) noexcept {
    if (!value.bytes) return true;
    if (!value.data || value.bytes > kUiAccountMenuIdentityBytes || !utf8_validate(value).valid)
        return false;
    for (u32 i = 0; i < value.bytes; ++i)
        if (static_cast<u8>(value.data[i]) < 0x20) return false;
    return true;
}
void action(PopupItem* item, Utf8View label, UiAccountMenuAction value, UiIcon icon, u16 flags = 0) noexcept {
    popup_item_set(item, label, static_cast<u32>(value), static_cast<u16>(popup_item_enabled | flags));
    item->presentation = ui_menu_row_presentation(icon);
}
#if defined(MAICORD_TOUCH_SHELL)
// The touch sheet's rows (UiAccountMenuIdentity::sheet), at most the model's capacity: a title and four statuses, the
// custom status and its Clear, a title and the accounts.
static_assert(1 + 4 + 2 + 1 + kUiAccountSwitcherAccounts == kUiAccountMenuItemCapacity);
u32 build_sheet(UiAccountMenuModel* model, const UiAccountMenuIdentity& identity, u32 status_bytes) noexcept {
    PopupItem* item = model->items;
    if (identity.status_available) {
        popup_item_set(item++, utf8_literal("Online Status"), 0, popup_item_group_title);
        constexpr Utf8View labels[] = {utf8_literal("Online"), utf8_literal("Idle"), utf8_literal("Do Not Disturb"),
                                       utf8_literal("Invisible")};
        constexpr u32 first = static_cast<u32>(UiAccountMenuAction::status_online);
        for (u32 i = 0; i < 4; ++i, ++item) {
            action(item, labels[i], static_cast<UiAccountMenuAction>(first + i), UiIcon::user_circle, popup_item_radio);
            item->status = static_cast<u8>(i + 1);
            if (static_cast<u8>(identity.presence) == item->status) {
                item->flags |= popup_item_checked;
                if (identity.status_pending) {
                    item->detail = utf8_literal("Updating status…");
                    item->presentation.secondary_line = true;
                }
            }
        }
    }
    // Its own card: the status shown (a tap edits it) and Clear, or the row that sets one.
    if (identity.custom_status_available) {
        const Utf8View shown{model->custom_status, status_bytes};
        action(item++, status_bytes ? shown : utf8_literal("Set a custom status"), UiAccountMenuAction::custom_status,
               UiIcon::emoji, popup_item_separator_before);
        if (status_bytes)
            action(item++, utf8_literal("Clear Custom Status"), UiAccountMenuAction::clear_custom_status,
                   UiIcon::close);
    }
    if (!identity.status_only && identity.switch_available && identity.accounts.count) {
        constexpr u32 manage = static_cast<u32>(UiAccountSwitcherAction::manage_accounts);
        popup_item_set(item, utf8_literal("Switch Accounts"), manage,
                       static_cast<u16>(popup_item_group_title | popup_item_enabled));
        (item++)->detail = utf8_literal("Manage");
        for (u32 i = 0; i < identity.accounts.count && i < kUiAccountSwitcherAccounts; ++i, ++item) {
            *item = identity.accounts[i];
            item->flags = static_cast<u16>((item->flags & ~popup_item_separator_before) | popup_item_radio);
        }
    }
    return static_cast<u32>(item - model->items);
}
#endif
} // namespace
bool ui_account_menu_build(UiAccountMenuModel* model, const UiAccountMenuIdentity& identity) noexcept {
    if (!identity.user_id || !valid_identity_label(identity.display_name) ||
        !valid_identity_label(identity.username) || identity.presence > UiPresence::offline ||
        identity.shown > UiPresence::offline)
        return false;
    const auto name = identity.display_name.bytes ? identity.display_name
                      : identity.username.bytes   ? identity.username
                                                  : utf8_literal("Your account");
    // Labels are staged in `names` before *model is reset, so identity may point
    // into the old model. A status longer than the row keeps a valid UTF-8 prefix.
    const u32 status_bytes = utf8_truncated_length(identity.custom_status, kUiAccountMenuIdentityBytes);
    char names[kUiAccountMenuIdentityBytes * 3];
    copy_bytes(names, name.data, name.bytes);
    if (identity.username.bytes)
        copy_bytes(names + kUiAccountMenuIdentityBytes, identity.username.data, identity.username.bytes);
    if (status_bytes)
        copy_bytes(names + 2 * kUiAccountMenuIdentityBytes, identity.custom_status.data, status_bytes);
    reset_value(model);
    model->user_id = identity.user_id;
    copy_bytes(model->display_name, names, name.bytes);
    if (identity.username.bytes)
        copy_bytes(model->username, names + kUiAccountMenuIdentityBytes, identity.username.bytes);
    copy_bytes(model->custom_status, names + 2 * kUiAccountMenuIdentityBytes, status_bytes);
#if defined(MAICORD_TOUCH_SHELL)
    if (identity.sheet) {
        model->count = build_sheet(model, identity, status_bytes);
        return true;
    }
#endif
    auto& header = model->items[0];
    header = {{model->display_name, name.bytes},
              static_cast<u32>(UiAccountMenuAction::view_profile_header),
              popup_item_enabled | popup_item_avatar,
              0};
    header.detail = {model->username, identity.username.bytes};
    header.presentation = {0, 1, 0};
    header.media_id = identity.user_id;
    header.media_variant = identity.avatar_variant;
    header.media_flags = identity.avatar_animated ? 1 : 0;
    header.status = static_cast<u8>(identity.shown);
    action(&model->items[1], utf8_literal("View profile"), UiAccountMenuAction::view_profile, UiIcon::user_circle,
           popup_item_separator_before);
    action(&model->items[2], utf8_literal("Edit profile"), UiAccountMenuAction::edit_profile, UiIcon::edit);
    model->count = 3;
    if (identity.custom_status_available) {
        auto& status = model->items[model->count++];
        action(&status, status_bytes ? utf8_literal("Edit custom status") : utf8_literal("Set custom status"),
               UiAccountMenuAction::custom_status, UiIcon::emoji);
        if (status_bytes) {
            status.detail = {model->custom_status, status_bytes};
            status.presentation.secondary_line = true;
            action(&model->items[model->count++], utf8_literal("Clear custom status"),
                   UiAccountMenuAction::clear_custom_status, UiIcon::close);
        }
    }
    if (identity.developer_mode)
        action(&model->items[model->count++], utf8_literal("Copy user ID"), UiAccountMenuAction::copy_user_id,
               UiIcon::identifier, popup_item_separator_before);
    // An unknown status lists the rows with none checked: choosing one saves it.
    if (identity.status_available) {
        constexpr const char* labels[] = {"Online", "Idle", "Do Not Disturb", "Invisible"};
        static constexpr u32 bytes[] = {6, 4, 14, 9};
        for (u32 i = 0; i < 4; ++i) {
            auto& item = model->items[model->count + i];
            action(&item, {labels[i], bytes[i]},
                   static_cast<UiAccountMenuAction>(static_cast<u32>(UiAccountMenuAction::status_online) + i),
                   UiIcon::user_circle, i == 0 ? popup_item_separator_before : 0);
            item.status = static_cast<u8>(i + 1);
            if (static_cast<u8>(identity.presence) == item.status) {
                item.flags |= popup_item_checked;
                if (identity.status_pending) {
                    item.detail = utf8_literal("Updating status…");
                    item.presentation.secondary_line = true;
                }
            }
        }
        model->count += 4;
    }
    action(&model->items[model->count++], utf8_literal("Downloads"), UiAccountMenuAction::downloads, UiIcon::download,
           popup_item_separator_before);
    if (identity.switch_available)
        action(&model->items[model->count++], utf8_literal("Switch accounts"), UiAccountMenuAction::switch_accounts,
               UiIcon::members, popup_item_separator_before);
    if (identity.logout_available)
        action(&model->items[model->count++], utf8_literal("Log out"), UiAccountMenuAction::log_out, UiIcon::log_out,
               static_cast<u16>((identity.switch_available ? 0u : u32{popup_item_separator_before}) | popup_item_danger));
    return true;
}
ConstSlice<PopupItem> ui_account_menu_items(const UiAccountMenuModel& model) noexcept {
    return {model.items, model.count};
}
bool ui_account_menu_action_enabled(const UiAccountMenuModel& model, u32 value) noexcept {
    const auto items = ui_account_menu_items(model);
    for (u32 i = 0; i < items.count; ++i) {
        const auto& item = items[i];
        if (item.action == value && (item.flags & popup_item_enabled)) return true;
    }
    return false;
}
} // namespace maicord
