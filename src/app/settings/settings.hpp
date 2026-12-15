#pragma once
#include "maicord/ui/core/input_router.hpp"
#include "maicord/app/plugins/ui.hpp"
#include "maicord/ui/shell/page_registry.hpp"
#include "maicord/ui/layout/scroll_host.hpp"
#include "maicord/model/chat/message_composer.hpp"
namespace maicord { struct UiSettingsAvatarMedia; struct UiSettingsScene; struct SettingsTouchValues; }
#include "maicord/core/win32_types.hpp"
#include "maicord/platform/window/event.hpp"
#include "maicord/app/shell/shortcut_registry.hpp"

namespace maicord::app_detail {
// Settings avatar rows: the cached user's avatar key and hash, or an empty
// record (initials only) when the user or their avatar is unknown.
UiSettingsAvatarMedia application_user_avatar_media(u64 user_id) noexcept;
// Server identity rows: the guild icon under the rail's key (same CDN asset
// and atlas entry), or an empty record (initials only) without an icon.
UiSettingsAvatarMedia application_guild_icon_media(u64 guild_id) noexcept;
// A user listed by a REST response (audit log users): their avatar hash, or
// the default avatar (embed/avatars/{n}.png; n is discriminator % 5 for
// legacy tags, else (id >> 22) % 6) under the profile card's key. The hash
// field then carries that CDN path.
UiSettingsAvatarMedia application_listed_user_avatar_media(u64 user_id, const Utf8View& avatar_hash,
                                                           u16 discriminator) noexcept;
void application_preferences_initialize() noexcept;
void application_preferences_apply() noexcept;
// Lays the interface out again at Accessibility's Zoom level (the window's DPI scaled by it).
void application_zoom_apply() noexcept;
// Ctrl+= / Ctrl+- / Ctrl+0 (ShortcutAction::zoom_in, zoom_out, zoom_reset) step the Zoom level a mark or reset it
// to 100%; false for any other chord.
bool application_zoom_shortcut(ShortcutChord) noexcept;
// Suspends media animations while reduced motion, a live resize, an inactive
// or a minimized window holds them; resumes them otherwise.
void application_animation_activity_synchronize() noexcept;
// WM_ACTIVATE: the official client pauses chat and identity animations while unfocused.
void application_animation_window_active(bool active) noexcept;
// The main window lost activation (WM_ACTIVATE); shown unactivated counts as active.
bool application_window_inactive() noexcept;
HANDLE application_preferences_notification() noexcept;
void application_preferences_poll() noexcept;
// The newest submitted preferences reach the disk within timeout_ms (true), and the writer keeps running.
bool application_preferences_flush(u32 timeout_ms) noexcept;
void application_preferences_shutdown() noexcept;
bool application_settings_active() noexcept;
// Appearance, or search results that can show its controls, is selected.
bool application_settings_appearance_selected() noexcept;
// Monotonic owner lifetime, retained after release; never wraps or resets.
u64 application_settings_lifetime() noexcept;
bool application_preferences_member_visibility(bool visible) noexcept;
// The DM profile panel's remembered choice (dm_profile_panel.hpp).
bool application_preferences_dm_profile_visibility(bool visible) noexcept;
// The magnifier's zoom (half units) and size (tens of DIPs) after a wheel change.
bool application_preferences_image_zoom(u8 factor, u8 size) noexcept;
// Persists splitter widths once after a completed drag; true when queued.
bool application_preferences_persist_pane_widths() noexcept;
bool application_settings_commit_preferences() noexcept;
void application_settings_cancel_pointer() noexcept;
// True leaves g_app.settings set: only application_settings_release clears it.
bool application_settings_open() noexcept;
// The open settings scene, or null; and selecting one of its pages (the store pages' deep links).
UiSettingsScene* application_settings_scene() noexcept;
bool application_settings_select_page(const UiPageKey& page) noexcept;
// The profile editor hands the modal back on a category switch: Settings
// never visibly closed, so its entrance does not replay.
bool application_settings_resume() noexcept;
void application_settings_close(bool restore_focus = true) noexcept;
void application_settings_release() noexcept;
bool application_settings_synchronize() noexcept;
UiScrollBinding application_settings_scroll_binding(bool sidebar) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// The list a finger holds at a DIP point over the open Settings: the list of sections or the section's page; empty
// elsewhere.
UiScrollBinding application_settings_touch_scroll_list(float x, float y) noexcept;
// Back on a page that another page opens (settings_touch_parent: Customize Theme from Appearance) while Settings is in
// front: with `go` that page shows again in place. False on any other page.
bool application_settings_touch_back(bool go) noexcept;
// The touch list's row values (catalog.hpp SettingsTouchValues), from the preferences Settings projects: Voice &
// Video's input mode, Appearance's theme, the language and the build.
SettingsTouchValues application_settings_touch_values() noexcept;
#endif
bool application_settings_input(UiInputKind kind, u32 code, bool repeated) noexcept;
bool application_settings_window_event(const WindowEvent& event) noexcept;
// The settings search while it has the focus, null otherwise: the native text input's field
// (src/app/chat/composer/text_input.cpp). The results follow an edit through that input (content: the text changed,
// else only the selection); false when the search has no focus.
MessageComposer* application_settings_search_model() noexcept;
bool application_settings_search_changed(bool content) noexcept;
void application_settings_choice_account_invalidated() noexcept;
// UI-thread contribution registry. Allocate lazily; unregister owner before
// unloading any borrowed descriptors. Registration alone does not open settings.
UiPageRegistry* application_settings_pages() noexcept;
// Opens Settings at a catalog panel or setting key ("appearance.theme"),
// scrolling to and flashing a setting.
bool application_settings_open_key(Utf8View key) noexcept;
// Opens Settings at a registered page (the profile editor hands back here).
bool application_settings_open_page(UiPageKey page) noexcept;
bool application_settings_focus_search() noexcept;
void application_settings_refresh_pages() noexcept;
// An owner whose texts the settings pages borrow is about to free them (account settings at an account's stop): the
// pages forget their controls and project again from scratch.
void application_settings_drop_borrowed() noexcept;
}
