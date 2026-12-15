#pragma once
#include "maicord/ui/shell/popup_scene.hpp"

namespace maicord {
enum AttachmentMenuAction : u32 {
    popup_action_attachment_file_first = 2'000,
    popup_action_attachment_retry = 2'010,
    popup_action_attachment_dismiss = 2'011,
    popup_action_attachment_cancel_selection = 2'012,
    popup_action_attachment_spoiler = 2'013,
    popup_action_attachment_remove = 2'014,
    popup_action_attachment_back = 2'015,
    popup_action_attachment_title = 2'016,
    popup_action_attachment_description = 2'017,
    // The composer's add button menu.
    popup_action_attachment_upload = 2'018,
    popup_action_attachment_create_poll = 2'019,
    // The upload tile's Modify Attachment menu.
    popup_action_attachment_rename = 2'020,
    // The Android add menu's "Photos and videos" (the system Photo Picker).
    popup_action_attachment_media = 2'021,
    // The touch '+' shortcuts' Camera (the camera app's photo, attached).
    popup_action_attachment_camera = 2'022,
};
inline constexpr u32 kAttachmentFileMenuItems = 5;
// File-name storage belongs to the caller and must outlive the open popup. output holds kAttachmentFileMenuItems
// (kAttachmentModifyMenuItems below); an empty name builds nothing.
u32 attachment_file_menu(Utf8View filename, bool spoiler, Slice<PopupItem> output) noexcept;
inline constexpr u32 kAttachmentModifyMenuItems = 3;
// Modify Attachment rows: filename and description (alt text).
u32 attachment_modify_menu(Utf8View filename, bool described, Slice<PopupItem> output) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
inline constexpr u32 kAttachmentSheetItems = 3;
// The touch layout's sheet of one attachment (Discord Android's; its title is the file's name): a card of Image
// Description (Description for a file that is no image; opens the alt text editor) and Mark as spoiler (a checkbox
// that flips in place), then Remove file on a card of its own.
u32 attachment_file_sheet(bool image, bool spoiler, Slice<PopupItem> output) noexcept;
#endif
}
