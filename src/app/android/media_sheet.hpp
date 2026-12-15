#pragma once

#include "maicord/core/slice.hpp"
#include "maicord/media/core/asset_key.hpp"

namespace maicord {
struct UiMediaPickerBarButton;
struct UiMediaPickerItem;
struct UiMediaPickerScene;
}

namespace maicord::app_detail {

// The media permissions' request code (MainActivity.onRequestPermissionsResult) and the camera's result code
// (onActivityResult).
inline constexpr int kMediaSheetRequest = 5;

// Opening asks for the media permissions the first time and lists what they give; closing drops the list.
bool application_media_sheet_open() noexcept;
void application_media_sheet_close() noexcept;
// Once per synchronize: the attachments and the poll admission again; true when the tiles changed.
bool application_media_sheet_refresh() noexcept;
u32 application_media_sheet_count() noexcept;
bool application_media_sheet_resolve(void* context, u32 index, UiMediaPickerItem* out) noexcept;
Utf8View application_media_sheet_notice() noexcept;
ConstSlice<UiMediaPickerBarButton> application_media_sheet_bar() noexcept;
// The conversation's attachments and the photos waiting for the picker, which Send sends.
u32 application_media_sheet_attached() noexcept;
// The thumbnail of the photo the sheet attached as `draft`, while the preview atlas holds it, else none: the composer's
// strip shows it until the attachment's own preview decodes.
MediaAssetKey application_media_sheet_thumbnail(u64 draft) noexcept;
// The thumbnail of the photo the picker prepares for the sheet (none: it prepares another file, or no thumbnail).
MediaAssetKey application_media_sheet_preparing() noexcept;
// The photos of the conversation on screen that wait for the picker after the one it prepares; `out` takes their
// thumbnails (none where the atlas holds none). Returns how many wait.
u32 application_media_sheet_queued(Slice<MediaAssetKey> out) noexcept;
// Takes the waiting photo `index` (of application_media_sheet_queued) off.
bool application_media_sheet_unqueue(u32 index) noexcept;
// The picker is done with what it prepared: `drafts`, the attachments it made (none: refused or cancelled).
void application_media_sheet_prepared(ConstSlice<u64> drafts) noexcept;
// The picker is free: it prepares the next waiting photo.
void application_media_sheet_feed() noexcept;
// A tile's tap: the camera, or a photo checked (attached in its turn) or, checked, taken off.
bool application_media_sheet_activate(u32 index) noexcept;
// The camera app's photo, attached once taken (the camera tile; the '+' shortcuts' Camera); asks for the CAMERA
// permission first.
bool application_media_sheet_camera() noexcept;
// A control's tap (UiMediaPickerAction::bar): a bar button, Send or the notice.
bool application_media_sheet_control(u32 index) noexcept;
// Each frame: uploads one thumbnail a worker brought back, cancels the loads of photos scrolled out and starts the
// topmost shown photos without one (at most two loads at once).
void application_media_sheet_thumbnails(const UiMediaPickerScene& scene) noexcept;
// Each loop turn: asks for the frame that uploads a thumbnail a worker brought back.
void application_media_sheet_turn() noexcept;
// The answers: the permissions (kMediaSheetRequest), the camera's photo.
void application_media_sheet_permissions() noexcept;
void application_media_sheet_captured(int result) noexcept;

}
