#include "theme_editor.hpp"
#include "../shell/cursor.hpp"
#include "settings.hpp"
#include "../effects/effects.hpp"
#include "../store/store_host.hpp"
#include "custom_theme.hpp"
#include "../account/account_presentation.hpp"
#include "../shell/state.hpp"
#include "../chat/composer/text_form.hpp"
#include "../shell/surface_motion.hpp"
#include "../shell/tooltip.hpp"
#include "../shell/modal_scroll.hpp"
#include "../shell/input.hpp"
#include "../shell/window_events.hpp"
#include "../shell/overlay_input.hpp"
#include "maicord/ui/widgets/button.hpp"
#include "maicord/core/time.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "maicord/ui/layout/widget_scroll.hpp"
#include "maicord/ui/theme/style_projection.hpp"
#include "maicord/platform/window/key.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/ui/theme/background_color_math.hpp"
#endif

namespace maicord::app_detail {
struct ApplicationThemeEditor {
    UiThemeEditorScene scene;
    ClientPreferences baseline;
    ClientPreferences gesture_preferences;
    ClientThemeStorageSnapshot theme_baseline, gesture_theme;
    bool theme_captured, gesture_theme_captured;
    BackgroundTheme gesture_draft;
    BackgroundEffectSettings gesture_profiles[kBackgroundEffectProfileCount];
    float gesture_hue, gesture_saturation, gesture_value, scrollbar_grab;
    u64 gesture_lifetime;
    u8 gesture_selected_stop;
    bool gesture_light_mode, gesture_active, scrollbar_dragging;
    UiWidgetManager* previous_focus;
    u64 settings_lifetime, account_scope, profile, lifetime, foreground_published;
    UiThemeEditorElement pressed;
    u16 captured_generation;
    u32 edit_revision, held_key, range_key;
    bool dragging, dirty;
    char package_name[kMcfxNameBytes + 1];
};
static_assert(sizeof(ApplicationThemeEditor) +
                  kUiThemeEditorElements * (sizeof(UiWidget) + sizeof(UiLayoutNode)) <
              32 * 1024);
namespace {
bool current(const ApplicationThemeEditor& e) noexcept {
    if (!g_app.settings) return false;
    return e.scene.active && g_app.account_ui && !g_app.login.visible &&
           application_settings_lifetime() == e.settings_lifetime && application_settings_appearance_selected() &&
           application_settings_active() &&
           plugin_ui_scope_current(g_app.plugin_account_scope_serial, e.account_scope) &&
           g_app.account.status.profile_id == e.profile;
}
bool publish_foreground(ApplicationThemeEditor& e) noexcept {
    const u64 signature = content_text_theme_signature(application_theme());
    if (signature == e.foreground_published) return true;
    if (!refresh_account_text(true)) return false;
    e.foreground_published = signature;
    return true;
}
void begin_gesture(ApplicationThemeEditor& e) noexcept {
    if (e.gesture_active) return;
    e.gesture_preferences = g_app.preferences;
    e.gesture_theme_captured = application_custom_theme_snapshot(&e.gesture_theme);
    e.gesture_draft = e.scene.draft;
    copy_bytes(e.gesture_profiles, e.scene.effect_profiles, sizeof(e.gesture_profiles));
    e.gesture_hue = e.scene.hue;
    e.gesture_saturation = e.scene.saturation;
    e.gesture_value = e.scene.value;
    e.gesture_lifetime = e.lifetime;
    e.gesture_selected_stop = e.scene.selected_stop;
    e.gesture_light_mode = e.scene.light_mode;
    e.gesture_active = true;
}
void cancel_capture(ApplicationThemeEditor& e, bool rollback = true) noexcept {
    const bool restore = rollback && e.gesture_active && e.gesture_lifetime == e.lifetime &&
                         g_app.theme_editor == &e && current(e);
    e.gesture_active = false;
    e.range_key = 0;
    e.dragging = false;
    e.scrollbar_dragging = false;
    e.pressed = UiThemeEditorElement::count;
    e.captured_generation = 0;
    if (restore) {
        g_app.preferences = e.gesture_preferences;
        if (e.gesture_theme_captured) application_custom_theme_restore(e.gesture_theme);
        application_preferences_apply();
        const auto style = ui_theme_editor_style(application_theme());
        ui_theme_editor_update(&e.scene, e.gesture_draft, e.gesture_selected_stop,
                               application_viewport_dips(), &style, e.gesture_profiles);
        e.scene.light_mode = e.gesture_light_mode;
        e.scene.hue = e.gesture_hue;
        e.scene.saturation = e.gesture_saturation;
        e.scene.value = e.gesture_value;
        e.dirty = !client_preferences_equal(g_app.preferences, e.baseline);
        ++e.edit_revision;
        ++e.scene.revision;
        application_request_frame();
    }
    ui_button_pointer(&e.scene.widgets, UiButtonPointerEvent::cancel, {});
    application_release_capture();
}
bool commit(ApplicationThemeEditor& e) noexcept {
    if (!current(e)) return false;
    if (!e.dirty && !e.scene.save_failed) return true;
    if (!application_settings_commit_preferences()) {
        e.scene.save_failed = true;
        ++e.scene.revision;
        application_request_frame();
        return false;
    }
    e.baseline = g_app.preferences;
    e.theme_captured = application_custom_theme_snapshot(&e.theme_baseline);
    e.dirty = false;
    e.scene.save_failed = false;
    return true;
}
bool builtin_effect(UiThemeEditorElement element) noexcept {
    return element >= UiThemeEditorElement::effect_none && element <= UiThemeEditorElement::effect_both;
}
bool effect_control(UiThemeEditorElement element) noexcept {
    return element == UiThemeEditorElement::speed || element == UiThemeEditorElement::strength ||
           element == UiThemeEditorElement::density || builtin_effect(element);
}
inline bool flat_theme(ClientTheme theme) noexcept {
    return theme == ClientTheme::dark || theme == ClientTheme::amoled || theme == ClientTheme::light;
}
void sync_packages(ApplicationThemeEditor& e) noexcept {
    const u32 count = application_effects_count();
    const i32 chosen = application_effects_selected_index();
    const EffectInfo* info = chosen >= 0 ? application_effects_info(static_cast<u32>(chosen)) : nullptr;
    const u32 bytes = info ? c_string_length(info->name) : 0;
    const bool knobs = info && info->knob_count;
    if (count == e.scene.package_count && knobs == e.scene.package_knobs && bytes == e.scene.package_name.bytes &&
        (!bytes || bytes_equal(e.package_name, info->name, bytes)))
        return;
    if (bytes) copy_bytes(e.package_name, info->name, bytes);
    e.scene.package_name = {e.package_name, bytes};
    e.scene.package_count = count;
    e.scene.package_knobs = knobs;
    ++e.scene.revision;
}
void preview(ApplicationThemeEditor& e, const BackgroundTheme& draft, bool color_edit = true) noexcept {
    if (!current(e)) return;
    copy_bytes(g_app.preferences.effect_profiles, e.scene.effect_profiles, sizeof(e.scene.effect_profiles));
    if (const auto* document = application_custom_theme_document()) {
        // An installed theme is edited as itself (forked on the first edit); the built-in gradient stays as it was.
        BackgroundTheme background = color_edit ? draft : document->theme.background;
        if (!color_edit) {
            background.effect = draft.effect;
            background.speed = draft.speed;
            background.strength = draft.strength;
            background.density = draft.density;
        }
        if (!application_custom_theme_edit_background(background)) return;
        e.dirty = true;
    } else {
        if (color_edit) g_app.preferences.gradient = draft;
        else {
            // The displayed preset palette is only an editor view. Effects must
            // not replace the user's custom colors beneath that preset.
            g_app.preferences.gradient.effect = draft.effect;
            g_app.preferences.gradient.speed = draft.speed;
            g_app.preferences.gradient.strength = draft.strength;
            g_app.preferences.gradient.density = draft.density;
        }
        if (color_edit)
            g_app.preferences.theme =
                e.scene.light_mode ? ClientTheme::custom_light_gradient : ClientTheme::custom_gradient;
        if (!application_custom_theme_preferences_changed(false, false))
            return application_theme_follow_preferences();
        e.dirty = !client_preferences_equal(g_app.preferences, e.baseline);
    }
    ++e.edit_revision;
    application_preferences_apply();
    application_request_frame();
}
bool hex_valid(TextFormOwnerKey key) noexcept {
    const auto* e = g_app.theme_editor;
    return e && current(*e) && key.scope == e->lifetime &&
           key.collection == (static_cast<u64>(e->scene.widgets.generation) << 32 | e->edit_revision) &&
           key.item == e->scene.selected_stop;
}
bool hex_save(TextFormOwnerKey key, Utf8View text) noexcept {
    if (!hex_valid(key)) return false;
    BackgroundTheme parsed = g_app.theme_editor->scene.draft;
    // The native text form edits one selected color. A pasted color
    // list must not silently change only its first entry.
    if (!text.data || text.bytes > 14 || !background_theme_parse_colors(text, &parsed) ||
        parsed.color_count != 1)
        return false;
    auto& e = *g_app.theme_editor;
    auto draft = e.scene.draft;
    draft.colors[e.scene.selected_stop] = parsed.colors[0];
    const auto style = ui_theme_editor_style(application_theme());
    if (!ui_theme_editor_update(&e.scene, draft, e.scene.selected_stop, application_viewport_dips(), &style,
                                e.scene.effect_profiles))
        return false;
    preview(e, draft);
    return commit(e);
}
bool action(ApplicationThemeEditor& e, UiThemeEditorElement element) noexcept {
    if (!current(e)) return false;
    e.gesture_active = false;
    e.range_key = 0;
    if (element == UiThemeEditorElement::close || element == UiThemeEditorElement::apply) {
        application_theme_editor_close(true);
        return true;
    }
    if (element == UiThemeEditorElement::hex) {
        ApplicationTextFormRequest request{utf8_literal("Edit color"),
                                           utf8_literal("Enter a hex color such as #5865F2 or #58F."),
                                           utf8_literal("Color"),
                                           utf8_literal("Apply"),
                                           {e.scene.hex, 7},
                                           {e.lifetime,
                                            static_cast<u64>(e.scene.widgets.generation) << 32 | e.edit_revision,
                                            e.scene.selected_stop},
                                           hex_valid,
                                           hex_save,
                                           14};
        request.single_line = true;
        request.placeholder = utf8_literal("#RRGGBB");
        request.check = application_text_form_color_check;
        request.rejected = utf8_literal("That isn't a hex color. Use #RGB or #RRGGBB.");
        request.swatch = true;
        request.picker = true;
        request.suggested_colors = {e.scene.draft.colors, e.scene.draft.color_count};
        return application_text_form_open(request);
    }
    if (element == UiThemeEditorElement::dark || element == UiThemeEditorElement::light) {
        const bool light = element == UiThemeEditorElement::light;
        // An installed theme's base is its own; the switch picks the built-in Custom or Custom light theme.
        if (light != e.scene.light_mode && !application_custom_theme_document()) {
            const bool was_flat = flat_theme(g_app.preferences.theme);
            e.scene.light_mode = light;
            ++e.scene.revision;
            if (was_flat) g_app.preferences.theme = light ? ClientTheme::light : ClientTheme::dark;
            else
                g_app.preferences.theme =
                    light ? ClientTheme::custom_light_gradient : ClientTheme::custom_gradient;
            preview(e, e.scene.draft, !was_flat);
            return commit(e);
        }
        return true;
    }
    if (element == UiThemeEditorElement::effect_previous || element == UiThemeEditorElement::effect_next ||
        element == UiThemeEditorElement::effect_installed) {
        const u32 count = application_effects_count();
        if (!count) return true;
        const i32 chosen = application_effects_selected_index();
        const u32 index = element == UiThemeEditorElement::effect_previous
                              ? (chosen <= 0 ? count - 1 : static_cast<u32>(chosen) - 1)
                              : (chosen < 0 ? 0 : (static_cast<u32>(chosen) + 1) % count);
        application_effects_select(index);
        sync_packages(e);
        return true;
    }
    if (element == UiThemeEditorElement::effect_knobs) {
        const i32 chosen = application_effects_selected_index();
        const EffectInfo* info = chosen >= 0 ? application_effects_info(static_cast<u32>(chosen)) : nullptr;
        if (!info) return true;
        char slug[sizeof(info->slug)];
        const u32 bytes = c_string_length(info->slug);
        copy_bytes(slug, info->slug, bytes);
        application_theme_editor_close(true);
        return application_store_open_effect_knobs({slug, bytes});
    }
    if (builtin_effect(element) && application_effects_selected_index() >= 0) {
        application_effects_select_none();
        sync_packages(e);
    }
    BackgroundTheme next{};
    if (ui_theme_editor_action(&e.scene, element, static_cast<u32>(clock_now()), &next)) {
        if (element >= UiThemeEditorElement::stop0 && element <= UiThemeEditorElement::stop4) {
            ++e.edit_revision;
            application_request_frame();
            return true;
        }
        preview(e, next, !effect_control(element));
        if (element == UiThemeEditorElement::surprise || element == UiThemeEditorElement::reset ||
            element == UiThemeEditorElement::add || element == UiThemeEditorElement::remove || builtin_effect(element))
            return commit(e);
    }
    return true;
}
}
bool application_theme_editor_active() noexcept {
    return g_app.theme_editor && current(*g_app.theme_editor);
}
bool application_theme_editor_open() noexcept {
    if (g_app.theme_editor) return application_theme_editor_active();
    if (!g_app.renderer_ready || !g_app.account_ui || g_app.login.visible ||
        !application_settings_active() || g_app.text_form)
        return false;
    application_settings_cancel_pointer();
    application_tooltip_clear();
    auto* e = static_cast<ApplicationThemeEditor*>(
        commit_pages(sizeof(ApplicationThemeEditor)));
    if (!e) return false;
    ui_scroll_host_cancel(&g_app.scroll_host);
    e->baseline = g_app.preferences;
    e->theme_captured = application_custom_theme_snapshot(&e->theme_baseline);
    e->foreground_published = content_text_theme_signature(application_theme());
    e->previous_focus = g_app.context_focus;
    e->settings_lifetime = application_settings_lifetime();
    e->account_scope = g_app.plugin_account_scope_serial;
    e->profile = g_app.account.status.profile_id;
    e->pressed = UiThemeEditorElement::count;
    e->edit_revision = 1;
    e->lifetime = g_app.theme_editor_lifetime_serial + 1;
    // An installed theme starts from its own look, never from the built-in gradient.
    const auto* document = application_custom_theme_document();
    auto draft = document ? client_theme_document_swatch(*document) : application_theme().background;
    if (!background_theme_valid(draft)) draft = g_app.preferences.gradient;
    sync_packages(*e);
    const auto style = ui_theme_editor_style(application_theme());
    if (!ui_theme_editor_update(&e->scene, draft, 0, application_viewport_dips(), &style,
                                g_app.preferences.effect_profiles)) {
        ui_theme_editor_release(&e->scene);
        pages_release(e);
        return false;
    }
    e->scene.light_mode = document ? document->base == ClientThemeBase::light
                                   : g_app.preferences.theme == ClientTheme::light ||
                                         g_app.preferences.theme == ClientTheme::custom_light_gradient;
    g_app.theme_editor = e;
    if (!current(*e)) {
        application_theme_editor_close(false);
        return false;
    }
    renderer_bind_theme_editor_scene(&g_app.renderer, &e->scene);
    ++g_app.theme_editor_lifetime_serial;
    g_app.context_focus = &e->scene.widgets;
    ui_theme_editor_focus(&e->scene, UiThemeEditorElement::hex);
    application_request_frame();
    return true;
}
void application_theme_editor_close(bool save) noexcept {
    auto* e = g_app.theme_editor;
    if (!e) return;
    cancel_capture(*e, !save);
    if (g_app.theme_editor != e) return;
    if (save && current(*e) && !commit(*e)) return;
    application_text_form_cancel_owner(hex_valid);
    if (!save && current(*e)) {
        g_app.preferences = e->baseline;
        if (e->theme_captured) application_custom_theme_restore(e->theme_baseline);
        application_preferences_apply();
    }
    // Closing releases the lazily created editor, so carry its final foreground
    // state into the chat view before the last committed signature is lost.
    if (current(*e) && !publish_foreground(*e)) {
        application_request_frame();
        return;
    }
    auto* focus = e->previous_focus;
    const auto* editor_focus = &e->scene.widgets;
    const bool restore_owner = current(*e);
    if (e->held_key) g_app.settings_held_key = e->held_key;
    application_tooltip_clear();
    application_surface_motion_retire(RendererLayerSurface::theme_editor);
    ui_scroll_host_cancel(&g_app.scroll_host);
    renderer_bind_theme_editor_scene(&g_app.renderer, nullptr);
    g_app.theme_editor = nullptr;
    ui_theme_editor_release(&e->scene);
    pages_release(e);
    if (restore_owner && g_app.settings && application_settings_active()) g_app.context_focus = focus;
    else if (g_app.context_focus == editor_focus) g_app.context_focus = nullptr;
    application_request_frame();
}
void application_theme_editor_release() noexcept { application_theme_editor_close(false); }
UiScrollBinding application_theme_editor_scroll_binding() noexcept {
    return {nullptr, 0,
            [](void*, u64, UiScrollRange* range) noexcept {
                auto* e = g_app.theme_editor;
                if (!e || !current(*e) || g_app.text_form || e->dragging || e->scrollbar_dragging)
                    return false;
                const auto body = e->scene.elements[static_cast<u32>(UiThemeEditorElement::body)];
                const auto* node = ui_widget_manager_layout_node(e->scene.widgets, body);
                UiWidgetScrollGeometry geometry{};
                if (!node || !ui_widget_scroll_geometry(e->scene.widgets, body, &geometry)) return false;
                *range = {ui_rect_intersection(node->rectangle, node->clip_rectangle),
                          geometry.offset.y,
                          geometry.maximum.y,
                          32,
                          1,
                          0,
                          g_app.theme_editor_lifetime_serial};
                return true;
            },
            [](void*, u64, double offset, bool* changed) noexcept {
                const auto binding = application_theme_editor_scroll_binding();
                UiScrollRange before{}, after{};
                if (!binding.read(nullptr, 0, &before)) return false;
                const float target = static_cast<float>(minimum(maximum(offset, 0.0), before.maximum));
                if (target == before.offset) {
                    *changed = false;
                    return true;
                }
                if (!ui_theme_editor_scroll(&g_app.theme_editor->scene,
                                            target - static_cast<float>(before.offset)) ||
                    !binding.read(nullptr, 0, &after))
                    return false;
                *changed = before.offset != after.offset;
                return true;
            }};
}
bool application_theme_editor_synchronize() noexcept {
    auto* e = g_app.theme_editor;
    if (!e) return true;
    if (!current(*e)) {
        application_theme_editor_close(false);
        return true;
    }
    const auto generation = e->scene.widgets.generation;
    sync_packages(*e);
    const auto style = ui_theme_editor_style(application_theme());
    if (!ui_theme_editor_update(&e->scene, e->scene.draft, e->scene.selected_stop,
                                application_viewport_dips(), &style, e->scene.effect_profiles)) {
        application_theme_editor_close(false);
        return false;
    }
    if (generation != e->scene.widgets.generation) cancel_capture(*e);
    const bool save_failed = g_app.preferences_save_failed || application_custom_theme_view().save_failed;
    if (e->scene.save_failed != save_failed) {
        e->scene.save_failed = save_failed;
        ++e->scene.revision;
    }
    if (!g_app.text_form && !g_app.context_focus) g_app.context_focus = &e->scene.widgets;
    return true;
}
bool application_theme_editor_publish_foreground() noexcept {
    auto* e = g_app.theme_editor;
    return !e || !current(*e) || publish_foreground(*e);
}
bool application_theme_editor_input(UiInputKind kind, u32 key, bool repeated) noexcept {
    auto* e = g_app.theme_editor;
    if (!e) return false;
    if (!current(*e)) {
        application_theme_editor_close(false);
        return true;
    }
    if (application_alt_f4(kind, key)) return false;
    if (ui_input_consume_key_tail(&e->held_key, {kind, key, repeated})) return true;
    if (kind == UiInputKind::key_up && e->range_key == key) {
        e->range_key = 0;
        e->gesture_active = false;
        commit(*e);
        return true;
    }
    if (kind != UiInputKind::key_down)
        return kind == UiInputKind::character || kind == UiInputKind::system_key_down ||
               kind == UiInputKind::key_up;
    if (key == key::escape) {
        e->held_key = key;
        application_theme_editor_close(false);
        return true;
    }
    if (key == key::tab) {
        ui_theme_editor_move_focus(&e->scene, application_shift_down());
        application_request_frame();
        return true;
    }
    const auto element = ui_theme_editor_element(e->scene, e->scene.widgets.focused);
    if (key == key::enter || key == key::space) {
        if (!repeated) {
            e->held_key = key;
            action(*e, element);
        }
        return true;
    }
    BackgroundTheme next{};
    if (ui_theme_editor_range(element) && (key == key::home || key == key::end || key == key::left ||
                                           key == key::right || key == key::up || key == key::down))
        begin_gesture(*e);
    if (ui_theme_editor_key(&e->scene, element, key, &next)) {
        e->range_key = key;
        preview(*e, next, !effect_control(element));
    }
    return true;
}
bool application_theme_editor_window_event(const WindowEvent& event) noexcept {
    auto* e = g_app.theme_editor;
    if (!e) return false;
    if (!current(*e)) {
        application_theme_editor_close(false);
        return true;
    }
    if (window_event_sent(EventType::cursor_query) && event.type == EventType::cursor_query) {
        // The drawer is modal: its controls declare hands; the scrollbar stays an arrow.
        UiPoint point{};
        if (!client_cursor_dip(event, &point)) return false;
        application_set_cursor(e->dragging ? UiCursor::hand
                               : ui_theme_editor_hit_test(e->scene, point) == UiThemeEditorElement::scrollbar
                                   ? UiCursor::arrow
                                   : ui_widget_manager_cursor(e->scene.widgets, point.x, point.y));
        return true;
    }
    if (event.type == EventType::cancel_input || event.type == EventType::capture_lost || input_focus_lost(event) ||
        event.type == EventType::resize || event.type == EventType::scale_changed) {
        cancel_capture(*e);
        return false;
    }
    if (event.type == EventType::pointer_leave) {
        ui_button_pointer(&e->scene.widgets, UiButtonPointerEvent::move, {-1, -1});
        application_request_frame();
        return true;
    }
    if (input_vertical_wheel(event)) {
        application_modal_scroll_wheel(application_theme_editor_scroll_binding(), client_wheel_dip(event), event);
        application_request_frame();
        return true;
    }
    const PointerStep step = input_pointer_step(event);
    if (step == PointerStep::none)
        return input_side_button(event) || event.type == EventType::context_menu || input_horizontal_wheel(event);
    const UiPoint p{client_dip_x(event), client_dip_y(event)};
    const auto hit = ui_theme_editor_hit_test(e->scene, p);
    if (step == PointerStep::move) {
        if (e->scrollbar_dragging && e->captured_generation == e->scene.widgets.generation &&
            application_pointer_captured()) {
            const auto geometry = ui_theme_editor_scrollbar(e->scene);
            UiWidgetScrollGeometry scroll{};
            if (ui_widget_scroll_geometry(e->scene.widgets,
                                          e->scene.elements[static_cast<u32>(UiThemeEditorElement::body)],
                                          &scroll) &&
                ui_theme_editor_scroll(&e->scene,
                                       ui_scrollbar_scroll_from_pointer(geometry, p.y, e->scrollbar_grab) -
                                           scroll.offset.y))
                application_request_frame();
            return true;
        }
        if (e->dragging && e->captured_generation == e->scene.widgets.generation &&
            application_pointer_captured()) {
            BackgroundTheme next{};
            if (ui_theme_editor_pointer(&e->scene, e->pressed, p, &next))
                preview(*e, next, !effect_control(e->pressed));
        } else if (ui_button_pointer(&e->scene.widgets, UiButtonPointerEvent::move, p).changed)
            application_request_frame();
        return true;
    }
    if (step == PointerStep::press) {
        application_focus_window();
        if (g_app.theme_editor != e || !current(*e)) return true;
        e->gesture_active = false;
        e->range_key = 0;
        const auto pointer = ui_button_pointer(&e->scene.widgets, UiButtonPointerEvent::press, p);
        if (!pointer.handled || hit == UiThemeEditorElement::count) return true;
        e->pressed = hit;
        e->captured_generation = e->scene.widgets.generation;
        e->dragging = ui_theme_editor_range(hit);
        if (e->dragging) begin_gesture(*e);
        ui_theme_editor_focus(&e->scene, hit);
        application_capture_pointer();
        if (g_app.theme_editor != e || !current(*e) || !application_pointer_captured()) {
            if (g_app.theme_editor == e) cancel_capture(*e);
            return true;
        }
        if (e->dragging || hit == UiThemeEditorElement::gradient) {
            BackgroundTheme next{};
            if (ui_theme_editor_pointer(&e->scene, hit, p, &next)) {
                if (e->dragging) preview(*e, next, !effect_control(hit));
                else {
                    ++e->edit_revision;
                    application_request_frame();
                }
            }
        }
        if (hit == UiThemeEditorElement::scrollbar) {
            ui_scroll_host_cancel(&g_app.scroll_host);
            const auto geometry = ui_theme_editor_scrollbar(e->scene);
            e->scrollbar_dragging = ui_scrollbar_thumb_hit(geometry, p.x, p.y);
            e->scrollbar_grab = p.y - geometry.thumb.top;
            if (!e->scrollbar_dragging && ui_scrollbar_track_hit(geometry, p.x, p.y))
                ui_theme_editor_scroll(&e->scene, (p.y < geometry.thumb.top ? -.8f : .8f) *
                                                      ui_rect_height(geometry.track));
        }
        application_request_frame();
        return true;
    }
    const auto pressed = e->pressed;
    const bool dragging = e->dragging;
    const bool accepted =
        e->captured_generation == e->scene.widgets.generation && application_pointer_captured();
    const auto pointer = ui_button_pointer(&e->scene.widgets, UiButtonPointerEvent::release, p);
    cancel_capture(*e, false);
    if (g_app.theme_editor != e || !current(*e) || !accepted) return true;
    if (dragging) commit(*e);
    else if (pointer.activate && hit == pressed) action(*e, pressed);
    return true;
}
#if defined(MAICORD_TOUCH_SHELL)
namespace {
// The touch Customize Theme page's draft, as the desktop editor's scene holds it: the colours, the base and each
// built-in effect's knobs. It belongs to one Settings lifetime; open starts it again from the theme in use. The
// colour picker edits colour `picked`, which was `picked_rgb` when it opened: Cancel puts that back.
struct ThemePage {
    BackgroundTheme draft;
    BackgroundEffectSettings profiles[kBackgroundEffectProfileCount];
    u64 settings_lifetime, revision;
    u32 picked, picked_rgb;
    bool light, picker_saved;
};
ThemePage g_theme_page;
constexpr Utf8View kThemePageCaptions[]{utf8_literal("Color 1"), utf8_literal("Color 2"), utf8_literal("Color 3"),
                                        utf8_literal("Color 4"), utf8_literal("Color 5")};
static_assert(sizeof(kThemePageCaptions) / sizeof(kThemePageCaptions[0]) == sizeof(BackgroundTheme::colors) /
                                                                               sizeof(BackgroundTheme::colors[0]));

void theme_page_start() noexcept {
    auto& t = g_theme_page;
    // As the desktop editor opens: an installed theme from its own look, else the theme in use.
    const auto* document = application_custom_theme_document();
    t.draft = document ? client_theme_document_swatch(*document) : application_theme().background;
    if (!background_theme_valid(t.draft)) t.draft = g_app.preferences.gradient;
    t.light = document ? document->base == ClientThemeBase::light
                       : g_app.preferences.theme == ClientTheme::light ||
                             g_app.preferences.theme == ClientTheme::custom_light_gradient;
    copy_bytes(t.profiles, g_app.preferences.effect_profiles, sizeof(t.profiles));
    t.settings_lifetime = application_settings_lifetime();
    ++t.revision;
}
ThemePage& theme_page() noexcept {
    if (g_theme_page.settings_lifetime != application_settings_lifetime()) theme_page_start();
    return g_theme_page;
}
// The desktop editor's preview: the draft becomes the theme in use (an installed theme's own background, which forks it
// on the first edit), or only its effect and knobs (`color_edit` false). The preferences apply at once.
void theme_page_preview(const BackgroundTheme& next, bool color_edit) noexcept {
    auto& t = g_theme_page;
    if (!background_theme_valid(next)) return;
    t.draft = next;
    if (const u32 profile = background_effect_profile_index(next.effect); profile < kBackgroundEffectProfileCount)
        t.profiles[profile] = background_effect_settings(next);
    ++t.revision;
    copy_bytes(g_app.preferences.effect_profiles, t.profiles, sizeof(t.profiles));
    if (const auto* document = application_custom_theme_document()) {
        BackgroundTheme background = color_edit ? next : document->theme.background;
        if (!color_edit) {
            background.effect = next.effect;
            background.speed = next.speed;
            background.strength = next.strength;
            background.density = next.density;
        }
        if (!application_custom_theme_edit_background(background)) return;
    } else {
        auto& gradient = g_app.preferences.gradient;
        if (color_edit) {
            gradient = next;
            g_app.preferences.theme = t.light ? ClientTheme::custom_light_gradient : ClientTheme::custom_gradient;
        } else {
            gradient.effect = next.effect;
            gradient.speed = next.speed;
            gradient.strength = next.strength;
            gradient.density = next.density;
        }
        if (!application_custom_theme_preferences_changed(false, false)) {
            application_theme_follow_preferences();
            return;
        }
    }
    application_preferences_apply();
    application_request_frame();
}
bool theme_page_picker_valid(TextFormOwnerKey key) noexcept {
    return key.scope == g_theme_page.settings_lifetime && key.scope == application_settings_lifetime() &&
           application_settings_active() && key.item == g_theme_page.picked &&
           key.item < g_theme_page.draft.color_count;
}
void theme_page_pick(TextFormOwnerKey key, u32 rgb) noexcept {
    auto next = g_theme_page.draft;
    next.colors[key.item] = rgb;
    theme_page_preview(next, true);
    application_settings_refresh_pages();
}
void theme_page_picker_preview(TextFormOwnerKey key, u32 rgb) noexcept {
    if (theme_page_picker_valid(key)) theme_page_pick(key, rgb);
}
bool theme_page_picker_save(TextFormOwnerKey key, u32 rgb) noexcept {
    if (!theme_page_picker_valid(key)) return false;
    theme_page_pick(key, rgb);
    g_theme_page.picker_saved = true;
    return application_settings_commit_preferences();
}
void theme_page_picker_closed(TextFormOwnerKey key) noexcept {
    if (theme_page_picker_valid(key) && !g_theme_page.picker_saved) theme_page_pick(key, g_theme_page.picked_rgb);
}
// The colour picker on colour `index`, the draft's other colours its suggestions.
bool theme_page_edit_color(u32 index) noexcept {
    auto& t = g_theme_page;
    t.picked = index;
    t.picked_rgb = t.draft.colors[index];
    t.picker_saved = false;
    ApplicationColorPickerRequest request{};
    request.title = utf8_literal("Theme Color");
    request.label = kThemePageCaptions[index];
    request.owner = {t.settings_lifetime, 0, index};
    request.valid = theme_page_picker_valid;
    request.rgb = t.picked_rgb;
    request.suggested = {t.draft.colors, t.draft.color_count};
    request.preview = theme_page_picker_preview;
    request.save = theme_page_picker_save;
    request.closed = theme_page_picker_closed;
    return application_color_picker_open(request);
}
}

bool application_theme_page_open() noexcept {
    if (!g_app.account_ui || g_app.login.visible || g_app.text_form || !application_settings_active()) return false;
    theme_page_start();
    return application_settings_open_page({kSettingsNativeOwner, static_cast<u64>(SettingsPanel::customize_theme) + 1});
}

bool application_theme_page_project(SettingBinding binding, UiSettingsControl* control) noexcept {
    if (!g_app.account_ui) return false;
    const auto& t = theme_page();
    // An effect from the Effects page is in use: no built-in effect is chosen, and its knobs are the package's.
    const bool package = application_effects_selected_index() >= 0;
    switch (binding) {
    case SettingBinding::theme_editor_base:
        // An installed theme's base is its own.
        control->selected_choice = t.light ? 1 : 0;
        control->enabled = !application_custom_theme_document();
        return true;
    case SettingBinding::theme_editor_colors:
        control->choices = {kThemePageCaptions, t.draft.color_count};
        control->selected_choice = kUiSettingsNoChoice;
        control->action_label = t.draft.color_count < sizeof(t.draft.colors) / sizeof(t.draft.colors[0])
                                    ? utf8_literal("Add")
                                    : Utf8View{};
        return true;
    case SettingBinding::theme_editor_direction:
        control->selected_choice = t.draft.angle_degrees;
        control->enabled = t.draft.color_count > 1;
        return true;
    case SettingBinding::theme_editor_intensity: control->selected_choice = t.draft.intensity; return true;
    case SettingBinding::theme_editor_effect:
        control->selected_choice = package ? kUiSettingsNoChoice : static_cast<u32>(t.draft.effect);
        return true;
    case SettingBinding::theme_editor_speed:
    case SettingBinding::theme_editor_strength:
    case SettingBinding::theme_editor_density:
        if (package || t.draft.effect == BackgroundEffect::none) return false;
        control->selected_choice = binding == SettingBinding::theme_editor_speed      ? t.draft.speed
                                   : binding == SettingBinding::theme_editor_strength ? t.draft.strength
                                                                                      : t.draft.density;
        return true;
    case SettingBinding::theme_editor_actions: return true;
    default: return false;
    }
}

bool application_theme_page_activate(SettingBinding binding, u32 choice, bool save) noexcept {
    if (!g_app.account_ui || g_app.login.visible) return false;
    auto& t = theme_page();
    auto next = t.draft;
    bool color_edit = true;
    switch (binding) {
    case SettingBinding::theme_editor_base: {
        // As the editor's Dark and Light: a flat theme takes the other flat one, a gradient the other custom gradient.
        const bool light = choice == 1;
        if (choice > 1 || light == t.light || application_custom_theme_document()) return true;
        const bool was_flat = flat_theme(g_app.preferences.theme);
        t.light = light;
        if (was_flat) g_app.preferences.theme = light ? ClientTheme::light : ClientTheme::dark;
        color_edit = !was_flat;
        break;
    }
    case SettingBinding::theme_editor_colors:
        if (choice < next.color_count) return theme_page_edit_color(choice);
        if (BackgroundTheme added{}; choice == next.color_count && background_theme_add_color(next, &added))
            next = added;
        else return false;
        break;
    case SettingBinding::theme_editor_direction:
        if (choice > 360) return false;
        next.angle_degrees = static_cast<u16>(choice);
        break;
    case SettingBinding::theme_editor_intensity:
        if (choice > 100) return false;
        next.intensity = static_cast<u8>(choice);
        break;
    case SettingBinding::theme_editor_effect: {
        if (choice >= kBackgroundEffectCount) return false;
        if (application_effects_selected_index() >= 0) application_effects_select_none();
        // Each built-in effect keeps its own knobs: the one left keeps the draft's, the one chosen brings its own.
        const auto effect = static_cast<BackgroundEffect>(choice);
        if (const u32 previous = background_effect_profile_index(next.effect); previous < kBackgroundEffectProfileCount)
            t.profiles[previous] = background_effect_settings(next);
        const u32 profile = background_effect_profile_index(effect);
        const auto knobs = profile < kBackgroundEffectProfileCount ? t.profiles[profile]
                                                                   : background_effect_settings_defaults(effect);
        next.effect = effect;
        next.speed = knobs.speed;
        next.strength = knobs.strength;
        next.density = knobs.density;
        color_edit = false;
        break;
    }
    case SettingBinding::theme_editor_speed:
    case SettingBinding::theme_editor_strength:
    case SettingBinding::theme_editor_density:
        if (choice > 100) return false;
        (binding == SettingBinding::theme_editor_speed      ? next.speed
         : binding == SettingBinding::theme_editor_strength ? next.strength
                                                            : next.density) = static_cast<u8>(choice);
        color_edit = false;
        break;
    case SettingBinding::theme_editor_actions:
        if (choice == 0) {
            if (BackgroundTheme randomized{};
                background_theme_randomized(next, static_cast<u32>(clock_now()), &randomized))
                next = randomized;
        } else if (choice == 1) {
            // Remove color takes the last colour; one stays.
            if (next.color_count == 1) return true;
            next.colors[--next.color_count] = 0;
        } else if (choice == 2) {
            next = background_theme_defaults();
            for (u32 i = 0; i < kBackgroundEffectProfileCount; ++i)
                t.profiles[i] = background_effect_settings_defaults(static_cast<BackgroundEffect>(i + 1));
        } else return false;
        break;
    default: return false;
    }
    theme_page_preview(next, color_edit);
    return !save || application_settings_commit_preferences();
}

bool application_theme_page_color(u32 choice, BackgroundTheme* output) noexcept {
    const auto& t = g_theme_page;
    if (choice >= t.draft.color_count) return false;
    reset_value(output);
    output->colors[0] = output->colors[1] = t.draft.colors[choice];
    output->color_count = 2;
    return true;
}

u64 application_theme_page_revision() noexcept { return g_theme_page.revision; }
#endif
}
