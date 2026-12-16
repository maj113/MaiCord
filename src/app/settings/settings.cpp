#include "settings_internal.hpp"
#include "../guild/channel_overview.hpp"
#include "../account/login/ui.hpp"
#include "../account/account_presentation.hpp"
#include "../account/application_account_module.hpp"
#include "../account/profile.hpp"
#include "../chat/composer/composer.hpp"
#include "../chat/composer/text_input.hpp"
#include "../chat/messages/interaction.hpp"
#include "../shell/scrolling.hpp"
#include "../shell/overlay_input.hpp"
#include "maicord/ui/layout/splitter.hpp"
#include "maicord/ui/account/profile_appearance.hpp"
#include "../media/image_zoom.hpp"
#include "../chat/composer/attachments.hpp"
#include "../account/friends.hpp"
#include "../notifications/notifications.hpp"
#include "theme_editor.hpp"
#include "../store/store_host.hpp"
#include "../chat/composer/text_edit_keys.hpp"
#include "user_settings.hpp"
#include "account_settings.hpp"
#include "streamer_mode.hpp"
#include "../account/activity.hpp"
#include "../account/account_text_retry.hpp"
#include "../shell/window_state.hpp"
#include "maicord/core/log_event.hpp"
#include "maicord/core/hash.hpp"
#include "maicord/ui/widgets/settings_choice.hpp"
#include "maicord/ui/controls/settings_tokens.hpp"
#include "maicord/ui/theme/style_projection.hpp"
#include "maicord/ui/theme/styles.hpp"
#include "maicord/render/d3d11/layer_presentation.hpp"
#include "maicord/core/virtual_memory.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "../shell/touch_shell.hpp"
#endif

namespace maicord::app_detail {
namespace settings_detail {

bool choice_action(u32 action, const ApplicationSettingsChoice* captured) noexcept {
    const auto choice = captured ? *captured : g_app.settings ? g_app.settings->choice : ApplicationSettingsChoice{};
    const bool current = captured ? choice_control(choice) && !g_app.popup_scene.active &&
                                        g_app.popup_owner_kind == PopupOwnerKind::none &&
                                        g_app.popup_scene.opens == choice.popup_opens &&
                                        g_app.popup_scene.widgets.generation == choice.popup_generation
                                  : choice_popup_current(choice);
    if (!current) {
        // A replacement popup belongs to the nested caller; leave it alone.
        if (!captured) close_choice();
        return refresh();
    }
    if (action == kUiSettingsChoicePrevious || action == kUiSettingsChoiceNext) {
        auto next = choice;
        return ui_settings_choice_page(choice.choice_count, choice.first, action == kUiSettingsChoicePrevious,
                                       &next.first) &&
               project_choice(next);
    }
    u32 selected = 0;
    const auto* control = choice_control(choice);
    if (!control || !ui_settings_choice_selected(*control, choice.first, action, &selected)) return false;
    close_choice();
    if (!choice_control(choice)) return refresh();
    const bool result =
        activate({UiSettingsTargetKind::control, choice.token.page, choice.control_id}, false, false, selected);
    if (!plugin_ui_scope_current(g_app.plugin_account_scope_serial, choice.account_serial) ||
        g_app.account.status.profile_id != choice.profile_id)
        return false;
    return refresh() && result;
}

static MessageComposer& search_model(ApplicationSettings& settings) noexcept {
    auto& model = settings.search_edit;
    if (!model.history) message_composer_enable_history(&model, 2048);
    return model;
}
// Focus moves to the field before the edit is published, so the stale scene
// (the results page has not been laid out yet) cannot drop it.
static bool search_changed(ApplicationSettings& settings) noexcept {
    settings.scene.focus = {UiSettingsTargetKind::search, {}, 0};
    apply_search(settings);
    const bool refreshed = refresh();
    ui_settings_scene_focus(&settings.scene, {UiSettingsTargetKind::search, {}, 0});
    return refreshed;
}
bool search_character(ApplicationSettings& settings, u32 code) noexcept {
    auto& model = search_model(settings);
    message_composer_insert_utf16(&model, static_cast<u16>(code), clock_monotonic_milliseconds());
    return search_changed(settings);
}
// Editing keys of the focused search field; false when the key is not one.
bool search_key(ApplicationSettings& settings, u32 key, bool control, bool shift) noexcept {
    auto& model = search_model(settings);
    MessageComposerResult result = MessageComposerResult::unchanged;
    // One line: stop at the first control character, like a pasted query.
    if (control && key == 'V')
        result = message_composer_paste_line(&model, kSettingsSearchBytes, paste_control_scalar, true);
    else if (!message_composer_edit_key(&model, key, control, shift, &result)) return false;
    if (result == MessageComposerResult::changed) search_changed(settings);
    return true;
}
bool search_point(ApplicationSettings& settings, float x, float y, bool extend) noexcept {
    auto& model = settings.search_edit;
    u32 position = 0, byte = 0;
    if (!text_edit_layout_hit_test(g_app.renderer.media_picker_layout, x, y, &position) ||
        !utf8_byte_offset_for_utf16_position(message_composer_text(model), position, &byte))
        return false;
    if (message_composer_set_selection(&model, extend ? model.anchor : byte, byte) == MessageComposerResult::changed)
        return refresh();
    return true;
}

}

MessageComposer* application_settings_search_model() noexcept {
    ApplicationSettings* settings = g_app.settings;
    return settings && settings->scene.active && settings->scene.focus.kind == UiSettingsTargetKind::search
               ? &search_model(*settings)
               : nullptr;
}
bool application_settings_search_changed(bool content) noexcept {
    return application_settings_search_model() && (content ? search_changed(*g_app.settings) : refresh());
}

void application_preferences_initialize() noexcept {
    g_app.preferences = client_preferences_defaults();
    const auto loaded = client_preferences_load(&g_app.preferences);
    if (!loaded.ok() && loaded.error != ClientPreferencesError::missing &&
        loaded.error != ClientPreferencesError::version)
        log_u64(LogLevel::warning, "preferences", "load_failed_using_defaults", static_cast<u64>(loaded.error));
    g_app.member_pane_visible = g_app.preferences.member_pane_visible;
    // Splitter widths persist in whole DIPs; zero keeps the startup default.
    const auto pane_limits = ui_splitter_limits(kUiSplitterMaximumPaneDips);
    g_app.channel_pane_width =
        ui_splitter_restored_width(g_app.preferences.channel_pane_width, g_app.channel_pane_width, pane_limits);
    g_app.member_pane_width =
        ui_splitter_restored_width(g_app.preferences.member_pane_width, g_app.member_pane_width, pane_limits);
    application_image_zoom_configure();
}
bool application_preferences_persist_pane_widths() noexcept {
    if (!g_app.pane_widths_persist_pending || g_app.pane_resize != PaneResizeKind::none) return false;
    g_app.pane_widths_persist_pending = false;
    const u16 channels = ui_splitter_persisted_width(g_app.channel_pane_width);
    const u16 members = ui_splitter_persisted_width(g_app.member_pane_width);
    if (channels == g_app.preferences.channel_pane_width && members == g_app.preferences.member_pane_width)
        return false;
    g_app.preferences.channel_pane_width = channels;
    g_app.preferences.member_pane_width = members;
    return persist();
}

// Set by WM_ACTIVATE(WA_INACTIVE), cleared on activation. A window shown
// without activation (offline probes) counts as active.
static bool g_window_inactive = false;

void application_animation_activity_synchronize() noexcept {
    const auto now = application_now_us();
    // The official client holds avatar, server icon, emoji, GIF
    // and sticker animations while its window is inactive. The Settings
    // modal keeps the shell beneath it live, animations included.
    if (application_reduced_motion() || g_app.renderer.live_resize || g_window_inactive ||
        application_window_minimized())
        animation_visual_runtime_suspend(&g_app.animations, now);
    else animation_visual_runtime_resume(&g_app.animations, now);
}
bool application_window_inactive() noexcept { return g_window_inactive; }
void application_animation_window_active(bool active) noexcept {
    if (g_window_inactive == !active) return;
    g_window_inactive = !active;
    application_animation_activity_synchronize();
    // A hovered role gradient moves only while the window is in focus; the retained text keys on it while such a
    // name is hovered (retention_shell_inputs).
    g_app.renderer.window_inactive = !active;
}
void application_preferences_apply() noexcept {
    application_theme_follow_preferences();
    g_app.member_pane_visible = g_app.preferences.member_pane_visible;
    g_ui_display_name_styles_off = !g_app.preferences.display_name_styles;
    g_ui_profile_decorations_off = !g_app.preferences.profile_decorations;
    application_user_settings_apply_display();
    if (g_app.renderer.reduced_motion != g_app.preferences.reduced_motion)
        content_text_retention_invalidate(&g_app.renderer.content_text_retention);
    g_app.renderer.reduced_motion = g_app.preferences.reduced_motion;
    const bool immediate = !g_app.preferences.smooth_scroll || application_reduced_motion();
    if (g_app.scroll_host.immediate != immediate) ui_scroll_host_cancel(&g_app.scroll_host);
    g_app.scroll_host.immediate = immediate;
    application_animation_activity_synchronize();
    g_app.renderer.retained_presentation.valid = false;
    application_image_zoom_configure();
}
void application_streamer_mode_synchronize() noexcept {
    if constexpr (!kStreamerMode)
        return;
    static bool g_window_excluded, g_active;
    g_streamer_tool_running = application_activity_streamer_tool_running();
    const bool active = application_streamer_mode_active();
    const bool exclude = active && g_app.preferences.streamer_hide_window;
    if (g_app.window && exclude != g_window_excluded) {
        g_window_excluded = exclude;
        if (!window_set_capture_excluded(g_app.window, exclude))
            log_write(LogLevel::warning, "streamer_mode", "capture_exclusion_failed");
    }
    if (active == g_active) return;
    g_active = active;
    if (g_app.account_ui && g_app.renderer_ready) (void)refresh_account_text(true);
    if (g_app.settings) project(*g_app.settings);
    application_request_frame();
}
bool application_streamer_mode_toggle() noexcept {
    g_app.preferences.streamer_mode = !g_app.preferences.streamer_mode;
    persist();
    application_streamer_mode_synchronize();
    return true;
}
void application_zoom_apply() noexcept {
    if (!g_app.renderer_ready || !g_app.window) return;
    const u32 dpi = application_zoomed_dpi(application_window_dpi(g_app.window));
    if (dpi == g_app.renderer.dpi) return;
    popup_scene_close(&g_app.popup_scene);
    g_app.popup_owner_kind = PopupOwnerKind::none;
    renderer_set_dpi(&g_app.renderer, dpi);
    if (!synchronize_shell_layout() || !refresh_account_text_for_layout() ||
        (g_app.login.visible && !application_synchronize_login_view()))
        log_write(LogLevel::warning, "settings", "zoom_layout_failed");
    application_request_frame();
}
bool application_zoom_shortcut(ShortcutChord chord) noexcept {
    const bool in = shortcut_matches(ShortcutAction::zoom_in, chord), out = shortcut_matches(ShortcutAction::zoom_out, chord);
    if (!in && !out && !shortcut_matches(ShortcutAction::zoom_reset, chord)) return false;
    // The next mark up or down from the one nearest the current zoom, or 100%.
    constexpr u32 count = sizeof(kClientPreferencesZoomScales);
    const u32 at = client_preferences_nearest_mark(kClientPreferencesZoomScales, g_app.preferences.zoom);
    const u8 zoom = in    ? kClientPreferencesZoomScales[at + 1 < count ? at + 1 : at]
                    : out ? kClientPreferencesZoomScales[at ? at - 1 : 0]
                          : u8{100};
    if (zoom == g_app.preferences.zoom) return true;
    g_app.preferences.zoom = zoom;
    persist();
    application_zoom_apply();
    if (g_app.settings) {
        project(*g_app.settings);
        if (g_app.settings->scene.active) (void)update_scene(*g_app.settings, application_viewport_dips());
    }
    return true;
}
bool application_preferences_member_visibility(bool visible) noexcept {
    g_app.preferences.member_pane_visible = visible;
    g_app.member_pane_visible = visible;
    persist();
    if (g_app.settings) project(*g_app.settings);
    return synchronize_shell_layout() && refresh_account_text(true) && application_request_frame();
}
bool application_preferences_dm_profile_visibility(bool visible) noexcept {
    g_app.preferences.dm_profile_visible = visible;
    persist();
    return synchronize_shell_layout() && refresh_account_text(true) && application_request_frame();
}
bool application_preferences_image_zoom(u8 factor, u8 size) noexcept {
    auto& preferences = g_app.preferences;
    if (preferences.image_zoom_factor == factor && preferences.image_zoom_size == size) return true;
    preferences.image_zoom_factor = factor;
    preferences.image_zoom_size = size;
    const bool saved = persist();
    if (g_app.settings) project(*g_app.settings);
    return saved;
}
bool application_settings_commit_preferences() noexcept {
    const bool accepted = persist();
    if (g_app.settings) {
        project(*g_app.settings);
        if (g_app.settings->scene.active && !update_scene(*g_app.settings, g_app.settings->scene.viewport))
            return false;
    }
    application_request_frame();
    return accepted;
}
void application_settings_cancel_pointer() noexcept {
    auto* settings = g_app.settings;
    if (!settings) return;
    const bool restore = settings->slider_preview &&
                         settings->pressed_account_serial == g_app.plugin_account_scope_serial &&
                         settings->pressed_profile == g_app.account.status.profile_id;
    settings->slider_preview = false;
    settings->preference_key = 0;
    if (restore) {
        SettingBinding binding{};
        control_node(settings->slider_target.control_id, &binding);
        if (theme_binding(binding)) {
            g_app.preferences.theme = settings->slider_baseline.theme;
            g_app.preferences.gradient = settings->slider_baseline.gradient;
            copy_bytes(g_app.preferences.effect_profiles, settings->slider_baseline.effect_profiles,
                       sizeof(g_app.preferences.effect_profiles));
            application_custom_theme_preferences_changed(false, false);
        } else if (binding == SettingBinding::output_volume)
            g_app.preferences.output_volume = settings->slider_baseline.output_volume;
        application_preferences_apply();
        project(*settings);
        refresh();
    }
    close_choice();
    reset_value(&settings->pressed);
    settings->slider_dragging = false;
    settings->search_selecting = false;
    settings->backdrop_pressed = false;
    ui_button_pointer(&settings->scene.widgets, UiButtonPointerEvent::cancel, {});
    application_release_capture();
}
UiPageRegistry* application_settings_pages() noexcept {
    auto* settings = ensure();
    return settings ? &settings->registry : nullptr;
}
u64 application_settings_lifetime() noexcept { return g_app.settings_lifetime_serial; }
bool application_settings_open_key(Utf8View key) noexcept {
    UiSettingsSchemaLocation location{};
    if (!ui_settings_schema_find(settings_catalog(), key, &location) || !application_settings_open())
        return false;
    return navigate(*g_app.settings, {kSettingsNativeOwner, location.panel + 1},
                    location.node == kUiSettingsNoChoice ? 0 : settings_control_id(location.panel, location.node));
}
bool application_settings_open_page(UiPageKey page) noexcept {
    if (page.owner_id != kSettingsNativeOwner) return false;
    const auto* pages = application_settings_pages();
    if (!pages || !ui_page_registry_find(*pages, page) || !application_settings_open()) return false;
    if (!page_allowed(page)) return true;
    return navigate(*g_app.settings, page, 0);
}
bool application_settings_focus_search() noexcept {
    auto* settings = g_app.settings;
    if (!settings || !settings->scene.active) return false;
    return ui_settings_scene_focus(&settings->scene, {UiSettingsTargetKind::search, {}, 0}) && refresh();
}
void application_settings_refresh_pages() noexcept {
    if (!g_app.settings) return;
    project(*g_app.settings);
    if (g_app.settings->scene.active && !refresh())
        log_write(LogLevel::warning, "plugins", "settings_refresh_failed");
}
void application_settings_drop_borrowed() noexcept {
    auto* settings = g_app.settings;
    if (!settings) return;
    // The pages' last controls borrow texts from the owner about to free them: forget them all, so the next projection
    // compares against nothing, releases every native page and rebuilds the shown one.
    reset_value(&settings->controls);
    settings->native_page = 0;
}
bool application_settings_active() noexcept {
    return application_channel_overview_active() || (g_app.settings && g_app.settings->scene.active);
}
bool application_settings_appearance_selected() noexcept {
    const auto* selected = g_app.settings ? ui_page_registry_selected(g_app.settings->registry) : nullptr;
    return selected && (theme_panel(selected->key) ||
                        ui_page_key_equal(selected->key, {kSettingsNativeOwner, kSettingsSearchPage}));
}
HANDLE application_preferences_notification() noexcept {
    return client_preferences_writer_completion_event(g_app.preferences_writer);
}
void application_preferences_poll() noexcept {
    if (!g_app.preferences_writer) return;
    u64 revision = 0;
    ClientPreferencesResult result{};
    bool ready = false;
    if (!client_preferences_writer_poll(g_app.preferences_writer, &revision, &result, &ready) || !ready ||
        revision != g_app.preferences_request_revision)
        return;
    g_app.preferences_save_pending = false;
    g_app.preferences_save_failed = !result.ok();
    if (!result.ok()) {
        LogEvent("save_failed")
            .field("error", static_cast<u64>(result.error))
            .error("native_error", static_cast<u32>(result.native_error))
            .write(LogLevel::warning, "preferences");
    }
    if (g_app.settings) {
        // Only the retry row reads the save flags, and it exists while a save has failed.
        const bool retry_visible = g_app.settings->save_failed || !result.ok();
        g_app.settings->save_failed = !result.ok();
        if (retry_visible) {
            project(*g_app.settings);
            if (g_app.settings->scene.active) refresh();
        }
    }
}
// Waits for the newest submitted preferences to be on disk, at most timeout_ms; the writer keeps running (Android's
// onStop, after which the process may end without a desktop exit's shutdown).
bool application_preferences_flush(u32 timeout_ms) noexcept {
    const u64 deadline = clock_monotonic_milliseconds() + timeout_ms;
    while (g_app.preferences_save_pending) {
        const u64 now = clock_monotonic_milliseconds();
        if (!g_app.preferences_writer || now >= deadline ||
            wait_one(application_preferences_notification(), static_cast<u32>(deadline - now)) != WAIT_OBJECT_0)
            return false;
        application_preferences_poll();
    }
    return true;
}
void application_preferences_shutdown() noexcept {
    if (!client_preferences_writer_stop(&g_app.preferences_writer, kAccountStopTimeoutMs))
        log_write(LogLevel::warning, "preferences", "shutdown_write_still_pending");
}
bool application_settings_open() noexcept {
    if (application_channel_overview_active()) return false;
    if (!g_app.renderer_ready || g_app.text_form || !begin_signed_out()) return false;
    auto* settings = ensure();
    if (!settings) {
        end_signed_out();
        return false;
    }
    if (settings->scene.active) return true;
    application_friends_close_requests();
    settings->previous_focus = g_app.context_focus;
    settings->previous_composer_focus = g_app.message_composer.focused;
    application_composer_text_input_suspend();
    dismiss_popup();
    application_image_viewer_close();
    if (!application_profile_close()) return false;
    end_scrollbar_drag();
    g_app.pane_resize = PaneResizeKind::none;
    ui_scroll_host_cancel(&g_app.scroll_host);
    ui_button_keyboard_cancel(&g_app.button_keyboard);
    ui_button_pointer(&g_app.message_composer_scene.widgets, UiButtonPointerEvent::cancel, {});
    ui_button_pointer(&g_app.shell_scene.widgets, UiButtonPointerEvent::cancel, {});
    application_release_capture();
    g_app.button_pointer_owner = nullptr;
    g_app.message_composer_pointer_selection = false;
    g_app.message_text_pointer_selection = false;
    g_app.message_composer.focused = false;
    reset_message_composer_caret_timing(false);
    g_app.context_focus = nullptr;
    message_composer_clear(&settings->search_edit);
    settings->search_revision = settings->search_edit.text_revision;
    settings->search_bytes = 0;
    const auto* selected = ui_page_registry_selected(settings->registry);
    if (searching(*settings) || !selected || !page_allowed(selected->key))
        ui_page_registry_select(&settings->registry, {kSettingsNativeOwner, static_cast<u64>(SettingsPanel::appearance) + 1});
    // Before sign-in Settings fills the window: there is no shell beneath it.
    ui_settings_scene_set_presentation(&settings->scene, g_signed_out.active
                                                              ? UiSettingsPresentation::layer
                                                              : UiSettingsPresentation::modal);
#if defined(MAICORD_TOUCH_SHELL)
    // A touch screen (Android, or a window laid out as the touch shell) raises its keyboard for a focused field: the
    // selected page's row takes the focus, and the search field takes it only on a tap there.
    const auto* shown = ui_page_registry_selected(settings->registry);
    settings->scene.focus = (kUiTouchShell || (g_app.shell_scene.layout_flags & ui_shell_layout_touch)) && shown
                                ? UiSettingsTarget{UiSettingsTargetKind::page, shown->key, 0}
                                : UiSettingsTarget{UiSettingsTargetKind::search, {}, 0};
    // Opened away from the stack (a sheet, Edit Profile): the settings page's push starts before the first layout, so
    // the list lays out in its pane space and the push is its one entrance.
    if constexpr (kUiTouchShell)
        application_touch_shell_settings_opening();
#else
    settings->scene.focus = {UiSettingsTargetKind::search, {}, 0};
#endif
    project(*settings);
    ui_settings_scene_set_focus_visible(&settings->scene, g_app.keyboard_focus_visible);
    if (!update_scene(*settings, application_viewport_dips())) {
        g_app.context_focus = settings->previous_focus;
        if (settings->previous_composer_focus) focus_message_composer_control(MessageComposerControl::edit);
        end_signed_out();
        return false;
    }
    renderer_bind_settings_scene(&g_app.renderer, &settings->scene);
    synchronize_member_subscription(clock_monotonic_milliseconds());
    application_preferences_apply();
    application_sync_attachment_drop_target();
    if (refresh()) return true;
    application_settings_close();
    return false;
}
bool application_settings_resume() noexcept {
    if (!application_settings_open()) return false;
    auto& settings = *g_app.settings;
    settings.entrance_opens = settings.scene.opens;
    settings.entrance_started_ms = 0;
    renderer_set_settings_modal_progress(&g_app.renderer, 1);
    return true;
}
UiSettingsScene* application_settings_scene() noexcept {
    return g_app.settings && g_app.settings->scene.active ? &g_app.settings->scene : nullptr;
}
bool application_settings_select_page(const UiPageKey& page) noexcept {
    return g_app.settings && ui_page_registry_select(&g_app.settings->registry, page).ok() && refresh();
}
void application_settings_close(bool restore_focus) noexcept {
    application_custom_theme_cancel_interaction();
    if (application_channel_overview_active()) {
        application_channel_overview_close(restore_focus);
        return;
    }
    application_theme_editor_close(true);
    if (application_theme_editor_active()) return;
    close_choice();
    application_store_visible(false, CatalogKind::plugin);
    auto* settings = g_app.settings;
    if (!settings || !settings->scene.active) return;
    ui_scroll_host_cancel(&g_app.scroll_host);
    application_voice_settings_visible(false);
    application_settings_cancel_pointer();
    const auto* previous = settings->previous_focus;
    const bool composer = settings->previous_composer_focus;
    settings->notifications_active = false;
    renderer_bind_settings_scene(&g_app.renderer, nullptr);
    renderer_set_settings_modal_progress(&g_app.renderer, 1);
    ui_settings_scene_release(&settings->scene);
    application_preferences_apply();
    application_sync_attachment_drop_target();
    if (restore_focus && g_app.account_ui && !g_app.login.visible) {
        g_app.context_focus = const_cast<UiWidgetManager*>(previous);
        if (composer) focus_message_composer_control(MessageComposerControl::edit);
        refresh_account_text(true);
    }
    synchronize_member_subscription(clock_monotonic_milliseconds());
    end_signed_out();
    application_request_frame();
}
UiScrollBinding application_settings_scroll_binding(bool sidebar) noexcept {
    // Look up the lazily created holder on every sample, rather than keeping a pointer
    // that could outlive closing Settings or unloading a contributed page.
    return {nullptr, sidebar ? 1u : 0u,
            [](void*, u64 key, UiScrollRange* range) noexcept {
                auto* settings = g_app.settings;
                if (!settings || !settings->scene.active || settings->choice.active || settings->slider_dragging ||
                    settings->scrollbar_dragging || g_app.theme_editor || g_app.text_form ||
                    !settings_allowed())
                    return false;
                const auto& scene = settings->scene;
                const bool left = key != 0;
                UiRect viewport{};
                if (!ui_settings_scene_scroll_viewport(scene, left, &viewport)) return false;
                const auto geometry = ui_settings_scene_scrollbar(scene, left);
                *range = {viewport,
                          left ? scene.sidebar_offset : scene.content_offset,
                          geometry.maximum_scroll,
                          32,
                          1,
                          0,
                          left ? g_app.settings_lifetime_serial : scene.page_generation};
                return true;
            },
            [](void*, u64 key, double offset, bool* changed) noexcept {
                auto* settings = g_app.settings;
                if (!settings || !settings->scene.active) return false;
                auto& scene = settings->scene;
                const float before = key ? scene.sidebar_offset : scene.content_offset;
                const bool ok = ui_settings_scene_scroll(&scene, key != 0, static_cast<float>(offset) - before);
                *changed = before != (key ? scene.sidebar_offset : scene.content_offset);
                return ok;
            }};
}

#if defined(MAICORD_TOUCH_SHELL)
bool application_settings_touch_back(bool go) noexcept {
    auto* settings = g_app.settings;
    if (!settings || !settings->scene.active || g_app.renderer.settings_scene != &settings->scene) return false;
    const auto* selected = ui_page_registry_selected(settings->registry);
    if (!selected || selected->key.owner_id != kSettingsNativeOwner || selected->key.page_id < 1 ||
        selected->key.page_id > kSettingsPanelCount)
        return false;
    const SettingsPanel parent = settings_touch_parent(static_cast<SettingsPanel>(selected->key.page_id - 1));
    if (parent == SettingsPanel::count) return false;
    if (go) navigate(*settings, {kSettingsNativeOwner, static_cast<u64>(parent) + 1}, 0);
    return true;
}
UiScrollBinding application_settings_touch_scroll_list(float x, float y) noexcept {
    // A host page (the store) draws and scrolls its own column: the finger holds that list, not the settings page,
    // which has no rows of its own there.
    if (const UiScrollBinding store = application_store_scroll_list(x, y); store.read) return store;
    const UiSettingsScene* settings = application_settings_scene();
    for (u32 sidebar = 0; settings && sidebar < 2; ++sidebar) {
        UiRect viewport{};
        if (ui_settings_scene_scroll_viewport(*settings, sidebar == 0, &viewport) && ui_rect_contains(viewport, x, y))
            return application_settings_scroll_binding(sidebar == 0);
    }
    return {};
}
#endif

bool application_settings_synchronize() noexcept {
    application_preferences_persist_pane_widths();
    if (!application_custom_theme_synchronize()) return false;
    if (application_channel_overview_active()) return application_channel_overview_synchronize();
    finish_signed_out();
    auto* settings = g_app.settings;
    if (!settings || !settings->scene.active) return true;
    if (g_signed_out.active && !g_app.login.visible) {
        reset_value(&g_signed_out);
        ui_settings_scene_set_presentation(&settings->scene, UiSettingsPresentation::modal);
        if (!application_login_view_suspend(false))
            log_write(LogLevel::warning, "ui", "login_view_resume_failed");
    }
    if (!settings_allowed()) {
        application_settings_close(false);
        return true;
    }
    const u32 native_page = native_page_of(*settings);
    // A connection change (READY, a stop) or a blocked/ignored account change re-projects the account pages by itself.
    const bool connection = application_account_settings_changed();
    if (settings->native_page != native_page ||
        settings->custom_theme_revision != application_custom_theme_view().revision || connection)
        project(*settings);
    const bool notifications = native_page == static_cast<u32>(SettingsPanel::notifications) + 1 ||
                               native_page == kSettingsSearchPage;
    if (notifications && !settings->notifications_active) {
        settings->notifications_active = true;
        application_notifications_settings_refresh(&g_app);
        project(*settings);
    } else if (!notifications) settings->notifications_active = false;
#if defined(__ANDROID__)
    // The permission's answer, and a change in Android's settings that the activity's focus brought
    // (application_notifications_settings_refresh), show on the page.
    if (notifications && settings->notifications_blocked != application_notifications_blocked(&g_app)) {
        settings->notifications_blocked = !settings->notifications_blocked;
        project(*settings);
    }
#endif
    if (settings->choice.active && !choice_popup_current(settings->choice)) close_choice();
    ui_settings_scene_set_focus_visible(&settings->scene, g_app.keyboard_focus_visible);
    if (!update_scene(*settings, application_viewport_dips())) return recover_rejected_page(*settings);
    const u64 now = application_motion_now_ms();
    bool animating = ui_settings_scene_tick(&settings->scene, now, application_reduced_motion());
    animating = application_store_synchronize(&settings->scene) || animating;
    const auto& timing = ui_theme_settings(application_theme().styles);
    if (settings->scene.flash_control) {
        const u64 elapsed = now - settings->flash_started_ms;
        const u64 total = timing.flash_ms, fade = minimum<u64>(timing.flash_fade_ms, total);
        float strength = 0;
        if (elapsed < total)
            strength = elapsed < fade ? maximum(.001f, static_cast<float>(elapsed) / static_cast<float>(fade))
                       : elapsed > total - fade ? static_cast<float>(total - elapsed) / static_cast<float>(fade)
                                                : 1.f;
        ui_settings_scene_set_flash(&settings->scene, settings->scene.flash_control, strength);
        animating = animating || settings->scene.flash_control;
    }
    {
        const bool motion = g_app.window && !application_reduced_motion() && !g_app.renderer.live_resize;
        if (settings->entrance_opens != settings->scene.opens) {
            settings->entrance_opens = settings->scene.opens;
            settings->entrance_started_ms = motion ? now : 0;
        }
        const u64 duration = maximum<u64>(1, timing.modal_enter_ms);
        const u64 elapsed = now - settings->entrance_started_ms;
        const bool running = motion && settings->entrance_started_ms && elapsed < duration;
        renderer_set_settings_modal_progress(&g_app.renderer,
                                             running ? ui_settings_modal_entrance(timing.modal_enter_ms, elapsed) : 1.f);
        animating = animating || running;
    }
    if (animating) application_request_frame();
    auto palette_revision =
        hash64_counted_bytes(kHash64Seed, &g_app.preferences.gradient, sizeof(g_app.preferences.gradient));
#if defined(MAICORD_TOUCH_SHELL)
    // The Customize Theme page's colours row shows the editor's colours, an installed theme's too.
    palette_revision = hash64_mix(palette_revision, application_theme_page_revision());
#endif
    ui_settings_scene_bind_palette(&settings->scene, {settings, resolve_palette, palette_revision});
    if (settings->choice.active) {
        UiRect anchor{};
        if (!ui_settings_scene_control_anchor(
                settings->scene, {UiSettingsTargetKind::control, settings->choice.token.page, settings->choice.control_id},
                &anchor) ||
            !ui_rect_equal(anchor, settings->choice.anchor) ||
            !ui_rect_equal(g_app.popup_scene.viewport, application_viewport_dips()))
            close_choice();
    }
    return (g_app.renderer.interaction_text_settings_revision == settings->scene.revision &&
            g_app.renderer.interaction_text_popup_revision ==
                (g_app.popup_scene.active && g_app.popup_scene.kind == PopupKind::settings_choice
                     ? g_app.popup_scene.revision
                     : 0)) ||
           renderer_rebuild_content_text(&g_app.renderer, application_theme());
}
void application_settings_choice_account_invalidated() noexcept { close_choice(); }
void application_settings_release() noexcept {
    application_store_release();
    application_theme_editor_release();
    application_channel_overview_release();
    application_settings_close(false);
    auto* settings = g_app.settings;
    if (!settings) return;
    application_settings_cancel_pointer();
    renderer_bind_settings_scene(&g_app.renderer, nullptr);
    ui_settings_scene_release(&settings->scene);
    ui_page_registry_clear(&settings->registry);
    message_composer_release(&settings->search_edit);
    g_app.settings = nullptr;
    g_app.settings_held_key = 0;
    pages_release(settings);
}

}
