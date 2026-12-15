#pragma once
#include "maicord/model/chat/message_composer.hpp"
#include "maicord/model/user/profile_editor.hpp"
#include "maicord/ui/core/input_router.hpp"
#include "maicord/ui/account/profile_dialog_scene.hpp"
#include "maicord/ui/account/profile_scene.hpp"
#include "maicord/platform/window/event.hpp"

namespace maicord {
struct RestClientResponse;
}

namespace maicord::app_detail {
// User Settings > Profiles: the official client's profile editor ("Main Profile" and
// "Per-server Profiles" tabs) with the live preview card, the image cropper
// and the decoration/effect pickers. It presents as the settings modal with
// the Profiles page selected; other pages hand back to the settings host.
// Requests use the DETAILS lane through application_channel_overview, which
// forwards to this owner while it is open.

// Opens the editor on a tab (guild: that server, or the first one when zero);
// false when it cannot.
bool application_profile_editor_open(ProfileEditorTab tab, u64 guild_id = 0) noexcept;

bool application_profile_editor_active() noexcept;
void application_profile_editor_close(bool restore_focus = true) noexcept;
void application_profile_editor_release() noexcept;
bool application_profile_editor_synchronize() noexcept;
bool application_profile_editor_input(UiInputKind, u32, bool) noexcept;
struct SettingsLayer;
SettingsLayer* application_profile_editor_settings_layer() noexcept;
bool application_profile_editor_window_event(const WindowEvent&) noexcept;
bool application_profile_editor_submit(u64 now) noexcept;
bool application_profile_editor_owns_response(u64 request_id) noexcept;
bool application_profile_editor_response(const RestClientResponse&, Utf8View) noexcept;
u64 application_profile_editor_next_wake() noexcept;
u64 application_profile_editor_caret_wake() noexcept;
// The layer text editing goes to; null while a dialog is over the editor.
SettingsLayer* application_profile_editor_edit_layer() noexcept;
// Local preview frames of picked images (the media pump routes them here).
bool application_profile_editor_frame_current(const MediaAssetKey& key) noexcept;
void application_profile_editor_frame_uploaded(MediaAssetKey key) noexcept;
void application_profile_editor_frame_rejected(MediaAssetKey key) noexcept;
// The preview card and the dialog while they show (media requests).
ProfileScene* application_profile_editor_preview() noexcept;
const UiProfileDialogScene* application_profile_editor_dialog() noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// A finger over the dialog (the touch shell gives it every gesture while it shows): whether a pan from a DIP point
// drags the pointer (the image editor's picture or zoom slider), else the pan scrolls the picker by `delta` DIPs.
bool application_profile_editor_touch_drag(float x, float y) noexcept;
void application_profile_editor_touch_scroll(float delta) noexcept;
#endif
}
