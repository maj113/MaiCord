#include "plugins/plugins.hpp"
#include "chat/composer/text_form.hpp"
#include "chat/channel_topic.hpp"
#include "settings/custom_theme.hpp"
#include "maicord/ui/chat/messages/author.hpp"
#include "shell/state.hpp"
#include "settings/settings.hpp"
#include "account/profile.hpp"
#include "account/friends.hpp"
#include "account/profile_editor.hpp"
#include "shell/content_input.hpp"
#include "voice/voice.hpp"
#include "../../support/test_output.hpp"
#include "maicord/ui/settings/scene.hpp"
#include "effects/effects.hpp"
#include "packages/packages.hpp"
#include "plugins/catalog_service.hpp"
#include "plugins/settings_dialog.hpp"
#include "maicord/media/image/png.hpp"

#include "maicord/render/d3d11/renderer.hpp"

namespace maicord {

MediaAtlasGpuResult renderer_upload_media_straight_rgba8(D3D11Renderer*, MediaAssetKey, u16, u16, u32,
                                                         ConstSlice<u8>) noexcept {
    return {{}, E_NOTIMPL, MediaAtlasGpuError::device_failure};
}
MediaAtlasGpuResult renderer_begin_apng(D3D11Renderer*, MediaAssetKey, u16, u16, const ApngFrame&, const PngImage&,
                                        ConstSlice<u8>) noexcept {
    return {{}, E_NOTIMPL, MediaAtlasGpuError::device_failure};
}
MediaAtlasGpuResult renderer_advance_apng(D3D11Renderer*, MediaAssetKey, const ApngFrame&, const ApngFrame&,
                                          const PngImage&, ConstSlice<u8>) noexcept {
    return {{}, E_NOTIMPL, MediaAtlasGpuError::device_failure};
}
void renderer_bind_theme_editor_scene(D3D11Renderer* renderer, const UiThemeEditorScene* current) noexcept {
    renderer->theme_editor_scene = current;
    renderer->retained_presentation.valid = false;
}
// Package background effects need a device: the owner keeps only what the host reads back (the effect selected).
EffectSelectResult renderer_select_effect(D3D11Renderer* renderer, const BackgroundEffectSpec& spec, const EffectSettings&) noexcept {
    const bool changed = !renderer->effect.selected || renderer->effect.identity != spec.identity;
    renderer->effect.selected = true;
    renderer->effect.identity = spec.identity;
    return {S_OK, changed ? EffectSelect::changed : EffectSelect::unchanged};
}
void renderer_clear_effect(D3D11Renderer* renderer) noexcept {
    renderer->effect.selected = false;
    renderer->effect.identity = 0;
}
void d3d11_effect_set_marker(D3D11EffectOwner*, volatile u64*) noexcept {
}
void d3d11_effect_set_pointer(D3D11EffectOwner*, float, float) noexcept {
}
void renderer_set_effect_ambient(D3D11Renderer* renderer, const float (&values)[4]) noexcept {
    for (u32 i = 0; i < 4; ++i) renderer->effect.ambient[i] = values[i];
}
void renderer_set_effect_light(D3D11Renderer* renderer, float amount) noexcept {
    renderer->effect.light = amount;
}
// The sign-in backdrop is a GPU image; settings only freeze and release it.
bool renderer_freeze_login_backdrop(D3D11Renderer* renderer, const Theme&) noexcept {
    renderer->settings_backdrop_frozen = renderer->login_visible;
    return renderer->login_visible;
}
void renderer_release_settings_backdrop(D3D11Renderer* renderer) noexcept {
    renderer->settings_backdrop_frozen = false;
}
void renderer_bind_settings_scene(D3D11Renderer* renderer, const UiSettingsScene* current) noexcept {
    renderer->settings_scene = current;
    renderer->interaction_text_settings_revision = ~(current ? current->revision : 0u);
    renderer->retained_presentation.valid = false;
    content_text_retention_invalidate(&renderer->content_text_retention);
}
bool renderer_set_settings_modal_progress(D3D11Renderer* renderer, float progress) noexcept {
    renderer->settings_modal_progress = progress;
    return true;
}
// No text is measured here; pointer placement keeps the keyboard caret.
bool text_edit_layout_hit_test(const TextEditLayoutOwner&, float, float, u32*) noexcept { return false; }
bool renderer_rebuild_content_text(D3D11Renderer* renderer, const Theme&) noexcept {
    renderer->interaction_text_settings_revision =
        renderer->settings_scene ? renderer->settings_scene->revision : 0;
    const auto& popup = app_detail::g_app.popup_scene;
    renderer->interaction_text_popup_revision =
        renderer->settings_scene && renderer->settings_scene->active
            ? (popup.active && popup.kind == PopupKind::settings_choice ? popup.revision : 0)
            : popup.revision;
    return true;
}
MessageTextHit renderer_content_hit_test(const D3D11Renderer&, i32, i32) noexcept { return {}; }
MessagePositionHit renderer_message_text_position_hit_test(D3D11Renderer&, i32, i32) noexcept { return {}; }
// Settings own the surface: the message view's emoji are never consulted.
MessageEmojiHit renderer_message_emoji_hit_test(D3D11Renderer&, float, float) noexcept { return {}; }
void renderer_set_live_resize(D3D11Renderer* renderer, bool live_resize) noexcept {
    renderer->live_resize = live_resize;
}
bool renderer_finish_resize(D3D11Renderer* renderer, u32 width, u32 height) noexcept {
    renderer->width = width;
    renderer->height = height;
    renderer->live_resize = false;
    return true;
}
// Zoom level relayouts at the renderer's DPI; the fixture keeps the value only.
void renderer_set_dpi(D3D11Renderer* renderer, u32 dpi) noexcept { renderer->dpi = dpi ? dpi : 96; }
namespace app_detail {
// The magnifier follows the stored preferences; this fixture has no lens.
void application_image_zoom_configure() noexcept {}
// Text size in chat and Saturation republish the theme; Preview speaks: nothing published or said.
bool application_theme_accessibility_refresh() noexcept { return true; }
bool application_user_actions_speak(Utf8View) noexcept { return true; }
bool application_synchronize_login_view() noexcept { return true; }
// The Profiles page hands the modal to the profile editor, which is not
// linked here.
bool application_profile_editor_open(ProfileEditorTab, u64) noexcept { return false; }
// The custom theme owner is not linked: no installed theme and no custom document.
ApplicationCustomThemeView application_custom_theme_view() noexcept { return {}; }
const ClientThemeDocument* application_custom_theme_document() noexcept { return nullptr; }
bool application_custom_theme_preferences_changed(bool, bool) noexcept { return true; }
bool application_custom_theme_edit_background(const BackgroundTheme&) noexcept { return true; }
bool application_custom_theme_snapshot(ClientThemeStorageSnapshot*) noexcept { return false; }
bool application_custom_theme_restore(const ClientThemeStorageSnapshot&) noexcept { return true; }
bool application_custom_theme_synchronize() noexcept { return true; }
void application_custom_theme_cancel_interaction() noexcept {
}
ConstSlice<ClientThemeCatalogEntry> application_custom_theme_installed() noexcept { return {}; }
u32 application_custom_theme_installed_active() noexcept { return ~0u; }
// The sidebar's version note (src/app/update/entry.cpp in the client).
u32 application_update_build_version_text(Slice<char> output) noexcept {
    constexpr char version[] = "0.7.1";
    if (output.count < sizeof(version) - 1) return 0;
    copy_bytes(output.data, version, sizeof(version) - 1);
    return sizeof(version) - 1;
}
// Developer > Test Mode reloads the open channel's history (src/app/chat/messages/history.cpp in the client).
bool pump_message_history() noexcept { return true; }
bool application_custom_theme_apply_installed(u32, bool) noexcept { return false; }
bool application_custom_theme_remove_installed(u32) noexcept { return false; }
bool application_custom_theme_use_builtin() noexcept { return true; }
void application_custom_theme_rescan() noexcept {
}
bool application_custom_theme_action(ApplicationCustomThemeAction) noexcept { return true; }
// The Settings host borrows the real shared author geometry instead of linking the content activation controller.
bool application_message_popout_target(float x, float y) noexcept {
    const auto& renderer = g_app.renderer;
    if (g_app.login.visible || !renderer.message_text || !renderer.chat_state || !renderer.user_store)
        return false;
    return message_author_hit_test(
        g_app.message_scene, *renderer.message_text, *renderer.chat_state, *renderer.user_store,
        renderer.member_list_scene ? renderer.member_list_scene->measure : nullptr, application_theme(), x,
        y).user_id != 0;
}
void application_surface_motion_retire(RendererLayerSurface) noexcept {
}
namespace {
u32 settings_link_opens{};
Utf8View settings_link_url{};
bool settings_link_trusted{};
// The one open text form (a dialog of the account flows).
struct TextFormBoundary {
    ApplicationTextFormRequest request;
    char initial[128];
    bool active;
} text_form{};
} // namespace

bool application_link_open(Utf8View url, bool trusted) noexcept {
    ++settings_link_opens;
    settings_link_url = url;
    settings_link_trusted = trusted;
    return true;
}
u32 settings_runtime_link_opens(Utf8View* url, bool* trusted) noexcept {
    if (url) *url = settings_link_url;
    if (trusted) *trusted = settings_link_trusted;
    return settings_link_opens;
}
void application_tooltip_clear() noexcept {
}
bool application_text_form_open(const ApplicationTextFormRequest& request) noexcept {
    auto& form = text_form;
    if (form.active || !request.valid || (!request.save && !request.save_choices && !request.save_option) ||
        !request.valid(request.owner) ||
        request.initial.bytes > sizeof(form.initial))
        return false;
    form.request = request;
    copy_bytes(form.initial, request.initial.data, request.initial.bytes);
    form.request.initial = {form.initial, request.initial.bytes};
    form.active = true;
    return true;
}
// Closing tells the owner, as the real form does.
void application_text_form_close(bool, bool) noexcept {
    auto& form = text_form;
    if (!form.active) return;
    form.active = false;
    if (form.request.closed) form.request.closed(form.request.owner);
}
// No colour picker opens here (the touch Customize Theme page's colours).
bool application_color_picker_open(const ApplicationColorPickerRequest&) noexcept { return false; }
void application_text_form_cancel_owner(TextFormOwnerValid validator) noexcept {
    if (text_form.request.valid == validator) application_text_form_close(false, false);
}
const ApplicationTextFormRequest* settings_runtime_text_form() noexcept {
    const auto& form = text_form;
    return form.active ? &form.request : nullptr;
}
bool application_present_frame() noexcept { return true; }
void application_record_presentation_failure(const char*) noexcept {
}
// Overview is absent from this target.
// Settings before sign-in borrows the account UI runtime; these tests open
// it signed in.
bool application_initialize_account_ui(Application&) noexcept { return false; }
void application_release_account_ui(Application&) noexcept {}
bool application_login_view_suspend(bool) noexcept { return true; }
bool application_channel_overview_active() noexcept { return false; }
bool application_account_logout_available() noexcept { return false; }
bool application_account_logout_open() noexcept { return false; }
void application_channel_overview_close(bool) noexcept {
}
void application_channel_overview_release() noexcept {
}
bool application_channel_overview_synchronize() noexcept { return true; }
bool application_channel_overview_input(UiInputKind, u32, bool) noexcept { return false; }
bool application_channel_overview_window_event(const WindowEvent&) noexcept { return false; }
void application_notifications_settings_refresh(Application*) noexcept {
}
bool application_notifications_setup(Application*) noexcept { return true; }
Utf8View application_notifications_status(const Application* app) noexcept {
    return !app->preferences.desktop_enabled ? utf8_literal("Desktop notifications are disabled.")
                                             : utf8_literal("Set up desktop notifications.");
}
bool application_friends_active() noexcept { return false; }
bool application_friends_user_relation(u64, u8*) noexcept { return false; }
// Messaging Permissions lists these blocked and ignored accounts; Unblock and Unignore land in the last action.
RelationshipStore* settings_runtime_relationships() noexcept {
    static RelationshipRecord records[3]{};
    static RelationshipStore store{{records, 3}, 0, 0};
    return &store;
}
u64 settings_runtime_relationship_user = 0;
ApplicationFriendsUserAction settings_runtime_relationship_action{};
const RelationshipStore* application_friends_relationships() noexcept {
    return settings_runtime_relationships();
}
bool application_friends_user_action(u64 user_id, ApplicationFriendsUserAction action) noexcept {
    settings_runtime_relationship_user = user_id;
    settings_runtime_relationship_action = action;
    return true;
}
bool application_thread_browser_read_blocked() noexcept { return false; }
UiThreadBrowserScene* application_thread_browser_scene() noexcept { return nullptr; }
bool application_content_page_cursor(float, float, UiCursor*) noexcept { return false; }
bool application_thread_browser_toggle() noexcept { return false; }
bool application_friends_requests_active() noexcept { return false; }
void application_friends_close_requests() noexcept {
}
bool application_friends_show() noexcept { return false; }
bool application_private_channel_picker(u64) noexcept { return false; }
bool application_quick_switcher_open() noexcept { return false; }
bool application_private_channel_call(u64) noexcept { return false; }
bool application_private_channel_rename(u64) noexcept { return false; }
bool application_private_channel_title_hit(float, float) noexcept { return false; }
bool application_channel_topic_hit(float, float) noexcept { return false; }
bool application_channel_topic_click(float, float) noexcept { return false; }
UiRect application_viewport_dips() noexcept { return {0, 0, 1000, 700}; }
bool synchronize_shell_layout() noexcept { return true; }
bool synchronize_navigation_view() noexcept { return true; }
bool synchronize_member_subscription(u64) noexcept { return true; }
bool refresh_account_text(bool) noexcept { return true; }
void application_composer_text_input_suspend() noexcept {
}
bool focus_message_composer_control(MessageComposerControl control) noexcept {
    g_app.message_composer.focused = control == MessageComposerControl::edit;
    return true;
}
void reset_message_composer_caret_timing(bool) noexcept {
}
// Popup glue the plugin menus and surfaces (app/plugins/menus.cpp, surfaces.cpp) are linked against.
bool refresh_popup_text() noexcept { return true; }
void set_popup_owner(PopupOwnerKind owner) noexcept { g_app.popup_owner_kind = owner; }
bool application_open_content_url(const Utf8View& url) noexcept { return url.bytes != 0; }
bool application_message_action_bar_modifiers_changed() noexcept { return true; }
bool dismiss_popup() noexcept {
    if (g_app.popup_scene.active) popup_scene_close(&g_app.popup_scene);
    g_app.popup_owner_kind = PopupOwnerKind::none;
    return true;
}
void application_image_viewer_close() noexcept {
}
bool application_profile_close() noexcept { return true; }
u16 application_message_action_bar_capabilities(u64) noexcept { return 0; }
bool application_profile_open(u64, const UiRect&, ProfileAnchor) noexcept { return true; }
bool application_account_menu_open(UiWidgetHandle, UiRect) noexcept { return true; }
// Voice: the settings glue is real; the client voice module is not linked here.
VoicePreferences& application_voice_preferences() noexcept {
    static VoicePreferences preferences = voice_preferences_defaults();
    return preferences;
}
void application_voice_settings_changed(bool) noexcept {
}
void application_voice_set_monitor(bool) noexcept {
}
VoiceAudioStatus application_voice_status() noexcept { return {}; }
bool application_voice_shell_click(float, float) noexcept { return false; }
bool application_voice_shell_hover(float, float) noexcept { return false; }
bool application_voice_hand_cursor(float, float) noexcept { return false; }
bool application_message_content_cursor(float, float, UiCursor*) noexcept { return false; }
bool application_video_viewer_cursor(UiPoint, UiCursor*) noexcept { return false; }
void end_scrollbar_drag() noexcept {
}
void application_sync_attachment_drop_target() noexcept {
}
// The store, the plugin catalog and packages are not linked: no index, no operation, no package.
const CatalogView& application_catalog_view() noexcept {
    static const CatalogView view{1, nullptr, nullptr, CatalogStatus::none, CatalogError::none, false};
    return view;
}
Utf8View application_catalog_error_text(CatalogError) noexcept { return utf8_literal("Not configured."); }
const CatalogIndex* application_catalog_hold_index() noexcept { return nullptr; }
void application_catalog_release_index() noexcept {
}
CatalogItemState application_catalog_item_state(CatalogKind, const Utf8View&) noexcept {
    return {nullptr, kCatalogNone, kCatalogNone};
}
void application_catalog_browse() noexcept {
}
bool application_catalog_check_now() noexcept { return false; }
bool application_catalog_install(CatalogKind, const Utf8View&) noexcept { return false; }
bool application_catalog_update(CatalogKind, const Utf8View&) noexcept { return false; }
u32 application_catalog_update_all() noexcept { return 0; }
bool application_catalog_rollback(CatalogKind, const Utf8View&) noexcept { return false; }
bool application_catalog_remove(CatalogKind, const Utf8View&, bool) noexcept { return false; }
bool application_catalog_set_enabled(CatalogKind, const Utf8View&, bool) noexcept { return false; }
bool application_catalog_set_auto_update(CatalogKind, const Utf8View&, bool) noexcept { return false; }
bool application_catalog_set_auto_update_all(bool) noexcept { return false; }
bool application_catalog_skip_update(CatalogKind, const Utf8View&) noexcept { return false; }
bool application_catalog_sideload(ConstSlice<wchar_t>) noexcept { return false; }
bool application_catalog_dev_reload() noexcept { return false; }
Utf8View application_catalog_dev_folder(u32) noexcept { return {}; }
const CatalogConsent* application_catalog_consent() noexcept { return nullptr; }
bool application_catalog_consent_answer(bool, bool) noexcept { return false; }
bool application_catalog_asset_request(CatalogAssetKind, const CatalogBlob&) noexcept { return false; }
bool application_catalog_asset_take(const u8 (&)[32], CatalogAsset*) noexcept { return false; }
void application_catalog_asset_release(CatalogAsset*) noexcept {
}
PluginRuntime* application_catalog_runtime() noexcept { return nullptr; }
bool application_plugin_settings_open(PluginBinding*) noexcept { return false; }
bool application_packages_begin_link(Utf8View) noexcept { return false; }
bool application_packages_begin_file(ConstSlice<wchar_t>) noexcept { return false; }
PackageStatus application_packages_status() noexcept { return {}; }
const PackageCard* application_packages_card() noexcept { return nullptr; }
bool application_packages_preview_start() noexcept { return false; }
bool application_packages_previewing() noexcept { return false; }
EffectCost application_packages_preview_cost() noexcept { return {}; }
PackageError application_packages_commit() noexcept { return PackageError::busy; }
void application_packages_cancel() noexcept {
}
bool application_packages_take_deep_link(PackageDeepLink*) noexcept { return false; }
bool application_packages_protocol_asked() noexcept { return true; }
bool application_packages_protocol_answer(bool) noexcept { return false; }
void application_packages_drop_enable(bool) noexcept {
}
// app/shell/input.cpp opens the server header popout, and its Invite People button the invite dialog.
bool application_guild_menu_toggle(bool) noexcept { return false; }
bool application_guild_lifecycle_open_invite(u64, u64) noexcept { return false; }
} // namespace app_detail

// The signed-out settings measure through the renderer's text backend; the runtime test has none, so every
// measurement fails and layout keeps its per-character estimates.
bool renderer_text_measure_backend(void*, const UiTextMeasureRequest&, UiTextMeasureValue*) noexcept {
    return false;
}
u32 renderer_typography_revision(const D3D11Renderer&) noexcept { return 0; }
} // namespace maicord
