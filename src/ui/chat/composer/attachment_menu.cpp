#include "maicord/ui/chat/composer/attachment_menu.hpp"
namespace maicord {
u32 attachment_file_menu(Utf8View filename, bool spoiler, Slice<PopupItem> output) noexcept {
    if (!filename.bytes) return 0;
    popup_item_set(&output[0], filename, popup_action_attachment_title);
    popup_item_set(&output[1], spoiler ? utf8_literal("Remove spoiler") : utf8_literal("Mark as spoiler"),
        popup_action_attachment_spoiler, static_cast<u16>(popup_item_enabled | (spoiler ? popup_item_checked : 0)));
    popup_item_set(&output[2], utf8_literal("Edit description"), popup_action_attachment_description, popup_item_enabled);
    popup_item_set(&output[3], utf8_literal("Remove attachment"), popup_action_attachment_remove,
        static_cast<u16>(popup_item_enabled | popup_item_danger));
    popup_item_set(&output[4], utf8_literal("Back to attachments"), popup_action_attachment_back,
        static_cast<u16>(popup_item_enabled | popup_item_separator_before));
    return kAttachmentFileMenuItems;
}
u32 attachment_modify_menu(Utf8View filename, bool described, Slice<PopupItem> output) noexcept {
    if (!filename.bytes) return 0;
    popup_item_set(&output[0], filename, popup_action_attachment_title);
    popup_item_set(&output[1], utf8_literal("Rename file"), popup_action_attachment_rename, popup_item_enabled);
    output[1].presentation = ui_menu_row_presentation(UiIcon::edit);
    popup_item_set(&output[2], described ? utf8_literal("Edit description (alt text)") : utf8_literal("Add description (alt text)"),
        popup_action_attachment_description, popup_item_enabled);
    output[2].presentation = ui_menu_row_presentation(UiIcon::image);
    return kAttachmentModifyMenuItems;
}
#if defined(MAICORD_TOUCH_SHELL)
u32 attachment_file_sheet(bool image, bool spoiler, Slice<PopupItem> output) noexcept {
    popup_item_set(&output[0], image ? utf8_literal("Image Description") : utf8_literal("Description"),
        popup_action_attachment_description, popup_item_enabled);
    output[0].presentation = ui_menu_row_presentation(UiIcon::image);
    output[0].media_flags = kPopupItemSheetChevron;
    popup_item_set(&output[1], utf8_literal("Mark as spoiler"), popup_action_attachment_spoiler, popup_item_enabled);
    output[1].presentation = ui_menu_row_presentation(UiIcon::eye);
    output[1].media_flags = static_cast<u8>(kPopupItemSheetSwitch | kPopupItemSheetCheckbox |
                                            (spoiler ? kPopupItemSheetSwitchOn : 0));
    popup_item_set(&output[2], utf8_literal("Remove file"), popup_action_attachment_remove,
        static_cast<u16>(popup_item_enabled | popup_item_danger | popup_item_separator_before));
    output[2].presentation = ui_menu_row_presentation(UiIcon::trash);
    output[2].presentation.sheet_button = 1;
    return kAttachmentSheetItems;
}
#endif
}
