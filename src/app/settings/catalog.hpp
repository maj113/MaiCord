#pragma once

#include "maicord/ui/settings/schema.hpp"

namespace maicord {

struct ClientPreferences;

struct UiSettingsNavEntry;

// Storage bindings of catalog nodes. Values live in a backend; local is the
// ClientPreferences record. Synced account settings (settings-proto/1) and OS
// settings get their own backends without changing catalog data.
enum class SettingBinding : u16 {
    none,
    theme_base,
    theme_color,
    customize_theme,
    background_effect,
    gradient_direction,
    gradient_intensity,
    installed_themes,
    member_list,
    reduced_motion,
    smooth_scroll,
    desktop_notifications,
    notification_setup,
    windows_notification_settings,
    message_sounds,
    selected_channel_sounds,
    output_volume,
    developer_mode,
    preferences_retry,
    update_status,
    update_channel,
    update_interval,
    update_notice,
    voice_input_device,
    voice_output_device,
    voice_input_volume,
    voice_output_volume,
    voice_input_mode,
    voice_auto_sensitivity,
    voice_sensitivity,
    voice_push_to_talk_key,
    voice_push_to_talk_release,
    voice_processing,
    voice_soundboard_volume,
    voice_soundboard_muted,
    // Voice & Video's connection sounds: the switch and their volume (voice.bin).
    voice_connection_sounds,
    voice_connection_sound_volume,
    // Synced account settings (settings-proto/1, application_user_settings).
    dm_from_members,
    message_requests,
    nsfw_commands,
    dm_spam_filter,
    explicit_friends,
    explicit_others,
    explicit_guilds,
    friend_everyone,
    friend_mutual_friends,
    friend_mutual_guilds,
    profile_visibility,
    profile_updates,
    message_display,
    time_format,
    user_settings_notice,
    privacy_notice,
    language_notice,
    group_spacing,
    unread_badge,
    taskbar_flash,
    // Account pages (application_account_settings).
    account_card,
    account_devices,
    account_display_name,
    account_username,
    account_email,
    account_phone,
    account_password,
    account_mfa,
    account_notice,
    profile_notice,
    devices_notice,
    apps_notice,
    profile_display_name,
    profile_pronouns,
    profile_bio,
    devices_list,
    apps_list,
    // My Account's security and removal rows, Devices' log-out-all, Connected Apps' connections and Data & Privacy's
    // consents and data request (application_account_settings).
    account_totp,
    account_sms,
    account_backup_codes,
    security_keys_list,
    account_key_add,
    account_disable,
    account_delete,
    devices_logout_all,
    connections_list,
    data_notice,
    data_usage_statistics,
    data_activity_link,
    data_request,
    // The data request's types, in harvest_create's option bit order.
    harvest_account,
    harvest_analytics,
    harvest_activities,
    harvest_ads,
    harvest_messages,
    harvest_servers,
    harvest_zendesk,
    // Messaging Permissions' blocked and ignored accounts, each with Unblock or Unignore (application_account_settings
    // over application_friends_user_action).
    blocked_list,
    ignored_list,
    // Chat (settings-proto text_and_images, application_user_settings).
    chat_notice,
    inline_attachment_media,
    inline_embed_media,
    render_embeds,
    render_reactions,
    gif_autoplay,
    animate_emoji,
    animate_stickers,
    render_spoilers,
    convert_emoticons,
    keybinds_custom,
    keybinds_add,
    keybinds_defaults,
    // System (application_desktop): startup entry and protocol handler live
    // in the Windows registry (os backend); tray and spellcheck are local.
    open_on_startup,
    start_minimized,
    minimize_to_tray,
    protocol_handler,
    spellcheck,
    // Activity privacy (application_activity): show_current_game is synced
    // through the status settings owner, detection and added games are local.
    share_activity,
    game_detection,
    registered_games,
    add_game,
    // More synced settings (settings-proto/1, application_user_settings):
    // Messaging Permissions, Data & Privacy and Activity Privacy rows.
    nsfw_guilds,
    friend_request_notes,
    sponsored_activity,
    sponsored_third_party,
    share_online,
    share_streaming,
    activity_servers,
    join_friends,
    join_voice,
    activity_notice,
    accessibility_notice,
    update_changelog,
    update_release_notes,
    role_colors_everywhere,
    reply_timestamps,
    folders_close_others,
    folders_close_on_home,
    folders_follow_selection,
    show_hidden_channels,
    tabs,
    image_zoom,
    image_zoom_square,
    image_zoom_factor,
    image_zoom_size,
    browse_effects,
    import_theme,
    chat_font_size,
    underline_links,
    display_name_styles,
    profile_decorations,
    zoom,
    saturation,
    desaturate_user_colors,
    role_style,
    reduced_motion_sync,
    speech_rate,
    speech_preview,
    accessibility_preview,
    streamer_mode,
    streamer_auto,
    streamer_hide_personal,
    streamer_hide_invites,
    streamer_disable_sounds,
    streamer_disable_notifications,
    streamer_hide_window,
    // Synced (settings-proto/1): localization.locale, the Notifications page's "Notify me when..." rows and
    // mobile push delay, and Chat Box's game suggestions.
    language,
    notifications_notice,
    notify_go_live,
    notify_friend_online,
    notify_profile_updates,
    notify_anniversaries,
    notify_reactions,
    mobile_push_delay,
    game_mentions_autocomplete,
    // Synced: UI Density (appearance.ui_density), Show user avatars in compact mode, Show image descriptions,
    // Chat Box's sticker suggestions and the /tts command (text_and_images).
    ui_density,
    compact_avatars,
    image_descriptions,
    sticker_autocomplete,
    tts_command,
    speak_messages,
    test_mode,
    // Registered Games' running game row (application_activity_settings_*).
    current_game,
    // Appearance > Server list (ClientPreferences::server_list_top): Left or Top, on the desktop.
    server_list,
#if defined(__ANDROID__)
    // Android's Stay connected (src/app/android/stay_connected.cpp), in the row of taskbar flashing (catalog.cpp).
    stay_connected,
    // Discord's mobile chat settings, each a row of the touch Chat page (catalog.cpp kTouchChat): double tap to react
    // (text_and_images.default_reaction_emoji), Data Saving Mode (ClientPreferences::data_saving) and Swipe right to
    // left (appearance.swipe_right_to_left_mode).
    double_tap_react,
    data_saving,
    swipe_right_to_left,
    // Discord mobile's Video Uploads (ClientPreferences::video_uploads), on the touch Chat page.
    video_uploads,
    // Discord mobile's Voice Processing switches (VoiceAudioSettings::echo_cancellation and gain_control), on the
    // Voice page after Noise Suppression (catalog.cpp kTouchVoice).
    voice_echo_cancellation,
    voice_gain_control,
#endif
#if defined(MAICORD_TOUCH_SHELL)
    // Discord mobile's Web Browser (ClientPreferences::external_browser), on the touch Web Browser page.
    web_browser,
    // The touch Customize Theme page (catalog.cpp kTouchCustomizeTheme, theme_editor.cpp): the theme's base, its
    // colours, the gradient's angle and intensity, the background effect with its knobs, and Surprise me, Remove
    // color and Reset.
    theme_editor_base,
    theme_editor_colors,
    theme_editor_direction,
    theme_editor_intensity,
    theme_editor_effect,
    theme_editor_speed,
    theme_editor_strength,
    theme_editor_density,
    theme_editor_actions,
#endif
    count
};
enum class SettingBackend : u8 {
    local,
    action,
    proto1,
    os,
    voice, // Voice preferences (voice.bin), applied to the account module.
    account, // REST-backed account pages (application_account_settings).
    keybinds // Custom keybinds and the shortcut registry (application_keybinds_settings).
};
SettingBackend settings_binding_backend(SettingBinding) noexcept;
#if !defined(_WIN32)
// A binding this system has nothing behind: on Linux the Windows notification settings page, the voice processing
// switch (the audio server owns echo cancellation and noise suppression) and hiding the window from screen capture
// (Wayland compositors decide what a capture shows); on Android Echo Cancellation or Automatic Gain Control where the
// device has no such effect. Its row is not shown and not searched.
bool settings_binding_unavailable(SettingBinding) noexcept;
#endif

enum class SettingsPanel : u8 {
    notifications,
    appearance,
    accessibility,
    plugins,
    advanced,
    updates,
    voice,
    account,
    profiles,
    devices,
    content_social,
    data_privacy,
    authorized_apps,
    language_time,
    registered_games,
    keybinds,
    system,
    activity_privacy,
    themes,
    effects,
#if defined(MAICORD_TOUCH_SHELL)
    // Discord's mobile Chat page: the chat's rows of Appearance and Discord's mobile chat settings (catalog.cpp
    // kTouchChat). Its page and its search hits are a touch screen's only.
    chat,
    // Discord's mobile Web Browser page: where a web link opens (catalog.cpp kTouchWebBrowser).
    web_browser,
    // Appearance's Customize theme on a touch screen: the theme editor as a page (catalog.cpp kTouchCustomizeTheme),
    // under Appearance (settings_touch_parent).
    customize_theme,
#endif
    count
};
inline constexpr u32 kSettingsPanelCount = static_cast<u32>(SettingsPanel::count);
// The panels of the catalog data (catalog_data.inc), which every build shares. A touch build adds its own after them.
inline constexpr u32 kSettingsCatalogPanelCount = static_cast<u32>(SettingsPanel::effects) + 1;
const UiSettingsSchema& settings_catalog() noexcept;
const UiSettingsSchemaPanel& settings_catalog_panel(SettingsPanel) noexcept;
// Sidebar: section headers, native panel pages (owner 1, page panel + 1),
// the destructive Log out action.
inline constexpr u64 kSettingsNativeOwner = 1;
inline constexpr u64 kSettingsLogOutAction = 1;
ConstSlice<UiSettingsNavEntry> settings_catalog_navigation(bool log_out) noexcept;
// Pages that need no signed-in account: local preferences, devices and
// updates. Before sign-in Settings offers only these.
constexpr bool settings_panel_signed_out(SettingsPanel panel) noexcept {
    switch (panel) {
    case SettingsPanel::appearance:
    case SettingsPanel::accessibility:
    case SettingsPanel::voice:
    case SettingsPanel::system:
    case SettingsPanel::keybinds:
    case SettingsPanel::language_time:
    case SettingsPanel::updates:
    case SettingsPanel::advanced:
#if defined(MAICORD_TOUCH_SHELL)
    case SettingsPanel::web_browser:
#endif
        return true;
    default: return false;
    }
}
ConstSlice<UiSettingsNavEntry> settings_catalog_navigation_signed_out() noexcept;
// `navigation` (a catalog list) copied into `storage` (kUiSettingsNavigationMaximum entries) with the attention dot on
// Updates, shown while an update waits for Restart to update.
ConstSlice<UiSettingsNavEntry> settings_catalog_navigation_dotted(ConstSlice<UiSettingsNavEntry> navigation,
                                                                   UiSettingsNavEntry* storage) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// The pages a touch screen shows: never System (desktop-only) nor Plugins (a plugin is an x86-64 image,
// src/app/plugins/loader.cpp, which an arm64 phone cannot load), nor Registered Games (game detection scans the
// desktop's processes; a phone shows an app none of the others), nor Keybinds (Android has no global shortcuts).
// Updates stays: the APK updates itself (src/app/update/android).
constexpr bool settings_panel_touch(SettingsPanel panel) noexcept {
    return panel != SettingsPanel::system && panel != SettingsPanel::plugins &&
           panel != SettingsPanel::registered_games && panel != SettingsPanel::keybinds;
}
// The rows a touch screen shows: not the desktop's (ui_settings_schema_desktop, which Android's catalog leaves out) nor
// Appearance's rows that the Chat page holds.
bool settings_node_touch(const UiSettingsSchemaNode& node) noexcept;
// The page that a touch page opens from and goes back to (Customize Theme: Appearance); SettingsPanel::count for a page
// of the list.
constexpr SettingsPanel settings_touch_parent(SettingsPanel panel) noexcept {
    return panel == SettingsPanel::customize_theme ? SettingsPanel::appearance : SettingsPanel::count;
}
// The Customize Theme page's rows (theme_editor.cpp projects and activates them).
constexpr bool settings_binding_theme_editor(SettingBinding binding) noexcept {
    return binding >= SettingBinding::theme_editor_base && binding <= SettingBinding::theme_editor_actions;
}
// The values a touch list shows at the end of its rows, as Discord's: the voice input mode ("Voice Activity"), the
// theme ("Dark"), the language ("English, US") and the build ("0.9.0"). Empty ones show none.
struct SettingsTouchValues {
    Utf8View voice, appearance, language, version;
};
// Scan QR Code, Discord's last row of Account Settings: its action (application_touch_qr_scanner_open).
inline constexpr u64 kSettingsScanQrAction = 2;
// A touch screen's list, Discord's mobile one (discord-ref/50): Account Settings, App Settings, What's New, Log Out and
// Developer Settings in its order and with its names, each row a page of `navigation` (a catalog list, whose badges
// and subpages it keeps) or Log Out when `navigation` has it; a group without rows is left out. Devices and Chat
// follow the signed-in list; Web Browser (the device's choice) stands in both. MaiCord's own pages stand where they
// fit: Profiles first, Activity Privacy after Connected Apps, Themes and Effects after Appearance, Updates as What's
// New and Developer as App Version. No two rows open the same page. `storage` holds kUiSettingsNavigationMaximum
// entries.
ConstSlice<UiSettingsNavEntry> settings_catalog_navigation_touch(ConstSlice<UiSettingsNavEntry> navigation,
                                                                  UiSettingsNavEntry* storage,
                                                                  const SettingsTouchValues& values) noexcept;
// Where search hit `node` of `panel` lies, as a phone's result row says under its label: the page, then the group over
// it ("Appearance → Theme"), written to `buffer` (`capacity` bytes). Empty when the page title does not fit.
Utf8View settings_search_crumb_touch(u32 panel, u32 node, char* buffer, u32 capacity) noexcept;
#endif

// Dynamic list rows (devices, authorized apps): list binding in bits 8..15,
// row index in bits 0..7.
inline constexpr u64 kSettingsListFirst = 0x7E000000u;
constexpr u64 settings_list_control_id(SettingBinding list, u32 index) noexcept {
    return kSettingsListFirst + (static_cast<u64>(list) << 8) + index;
}
constexpr bool settings_list_control(u64 id) noexcept {
    return id >= kSettingsListFirst && id < kSettingsListFirst + 0x10000;
}
constexpr SettingBinding settings_list_binding(u64 id) noexcept {
    return static_cast<SettingBinding>((id - kSettingsListFirst) >> 8);
}
constexpr u32 settings_list_index(u64 id) noexcept {
    return static_cast<u32>((id - kSettingsListFirst) & 0xff);
}

// Stable control ids: panel and node index, unique across the catalog so a
// search result and its panel row share one id.
constexpr u64 settings_control_id(u32 panel, u32 node) noexcept {
    return (static_cast<u64>(panel + 1) << 16) | (node + 1);
}
bool settings_control_location(u64 id, UiSettingsSchemaLocation*) noexcept;
const UiSettingsSchemaNode* settings_catalog_node(UiSettingsSchemaLocation) noexcept;
const UiSettingsSchemaNode* settings_catalog_binding(SettingBinding, UiSettingsSchemaLocation*) noexcept;

// Local backend: read and write one binding of a preferences record. Theme
// choices map palette indexes onto ClientTheme; kUiSettingsNoChoice reports a
// theme from the other palette.
struct SettingValue {
    bool checked;
    u32 choice;
};
bool settings_store_read(const ClientPreferences&, SettingBinding, SettingValue*) noexcept;
bool settings_store_write(ClientPreferences*, SettingBinding, SettingValue) noexcept;
// The preview of one theme swatch under these preferences: a gradient theme's
// own stops (Custom: the user's), or a flat theme's surface as one repeated
// stop, which the swatch paints solid.
bool settings_theme_swatch(const ClientPreferences&, SettingBinding palette, u32 choice,
                           BackgroundTheme* output) noexcept;

}
