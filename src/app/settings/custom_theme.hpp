#pragma once

#include "maicord/app/settings/client_theme_storage.hpp"
#include "maicord/core/win32_types.hpp"

namespace maicord::app_detail {
enum class ApplicationCustomThemeAction : u8 {
    import_file,
    preview,
    apply,
    cancel,
    retry_read,
    retry_save,
};
struct ApplicationCustomThemeView {
    Utf8View current, candidate, status;
    u64 revision;
    bool busy, candidate_ready, previewing, custom_active, save_failed;
    bool can_retry_read;
};
// Root resolves all renderer/style consumers before accepting a publication.
// A null document requests the current built-in preference projection. `animate`: a change of colours glides
// (client_theme_glide, kClientThemeGlideMs) where it can be seen; the saved theme loaded at startup shows at once.
bool application_custom_theme_publish(const ClientThemeDocument*, bool animate) noexcept;
// Publishes the current theme again after Accessibility's Text size in chat or Saturation changed (both are applied at
// publication).
bool application_theme_accessibility_refresh() noexcept;
// A published theme with variants follows the clock (theme_publication.cpp): when it is published again next (0 when
// none is published), and that publication once it is due. A glide steps in the same tick once per display frame
// (`frame`: the loop took a display slot, or has no display clock): while one runs, the loop asks for frames.
// The loop runs the tick before theme consumers synchronize.
u64 application_theme_schedule_wake() noexcept;
bool application_theme_transition_active() noexcept;
void application_theme_schedule_tick(u64 now_ms, bool frame) noexcept;
bool application_custom_theme_initialize() noexcept;
HANDLE application_custom_theme_notification() noexcept;
// The installed themes folder is watched while a custom theme is applied (Windows and Linux): when the applied theme's
// file changes (a theme generator such as Matugen writes it), the poll reads it again and applies it. The watch's
// notification (null when none) joins the loop's wait set; the loop passes each notification its wait saw set to
// application_custom_theme_watch_signaled, and wakes when a change settles (application_custom_theme_wait_timeout).
HANDLE application_custom_theme_watch_notification() noexcept;
void application_custom_theme_watch_signaled(HANDLE notification) noexcept;
u32 application_custom_theme_wait_timeout(u64 now_ms) noexcept;
void application_custom_theme_poll() noexcept;
bool application_custom_theme_synchronize() noexcept;
bool application_custom_theme_release(u32 timeout_ms = 0) noexcept;
const ClientThemeDocument* application_custom_theme_document() noexcept;
ApplicationCustomThemeView application_custom_theme_view() noexcept;
bool application_custom_theme_action(ApplicationCustomThemeAction) noexcept;
void application_custom_theme_cancel_interaction() noexcept;
// Installed themes (%LOCALAPPDATA%\MaiCord\themes\*.json): catalog and link installs, imported files and files
// put there by hand. Scanned once per Settings lifetime and again after each change.
ConstSlice<ClientThemeCatalogEntry> application_custom_theme_installed() noexcept;
// The installed theme the active custom theme is (by name), or ~0u.
u32 application_custom_theme_installed_active() noexcept;
// Loads an installed theme and applies it once it has loaded; preview loads it as a trial instead ("Try it").
bool application_custom_theme_apply_installed(u32 index, bool preview) noexcept;
// Deletes an installed theme file; an active one first falls back to the last built-in theme.
bool application_custom_theme_remove_installed(u32 index) noexcept;
// A theme from the store's install card (not an installed file) becomes the candidate: the usual
// preview, apply and cancel actions then work from any settings page. The page that shows the card must count
// as a theme panel, or leaving Appearance cancels the interaction.
bool application_custom_theme_offer(const ClientThemeDocument&) noexcept;
// A theme file was added or removed: the installed list scans again.
void application_custom_theme_rescan() noexcept;
// Leaves the custom theme for the last built-in one (ClientPreferences::builtin_theme) and saves.
bool application_custom_theme_use_builtin() noexcept;
// Built-in preference changes (palettes, gradient, effect, Use built-in). They never change an active custom
// document. choose_builtin is true only for an explicit built-in palette selection.
bool application_custom_theme_preferences_changed(bool choose_builtin, bool persist) noexcept;
// The theme editor's background edit of the active custom document. The edit forks it: the copy is the active
// document itself with this background, renamed "<Name> (edited)", and its saves export it to the installed themes.
bool application_custom_theme_edit_background(const BackgroundTheme&) noexcept;
bool application_custom_theme_snapshot(ClientThemeStorageSnapshot*) noexcept;
bool application_custom_theme_restore(const ClientThemeStorageSnapshot&) noexcept;
}
