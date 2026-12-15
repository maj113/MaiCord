#include "../../media/downloads.hpp"
#include "../../shell/content_point.hpp"
#include "text_geometry.hpp"
#include "text_input_state.hpp"
#include "text_input.hpp"
#include "../../account/profile.hpp"
#include "composer.hpp"
#include "../../shell/state.hpp"
#include "../../shell/window_state.hpp"
#include "../../shell/window_events.hpp"
#include "../../account/friends.hpp"
#include "../search/search.hpp"
#include "../../media/picker.hpp"
#include "../../shell/quick_switcher.hpp"
#include "../messages/forward.hpp"
#include "../../guild/channel_overview.hpp"
#include "../../settings/settings.hpp"
#include "../../store/store_host.hpp"
#include "../threads/browser.hpp"
#include "maicord/core/log.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "maicord/core/win32_kernel.hpp"
#include "maicord/ui/chat/messages/forward_scene.hpp"
#include "maicord/ui/voice/call_scene.hpp"
#include "maicord/render/text/forum_post_surface.hpp"

#include "maicord/platform/window/key.hpp"
#include "maicord/platform/window/window.hpp"
#include "maicord/ui/account/friends_scene.hpp"
#include "maicord/ui/media/picker.hpp"
#include "maicord/ui/settings/scene.hpp"
#include "maicord/ui/chat/threads/forum_post_scene.hpp"

namespace maicord::app_detail {
namespace {
void cancel_native_groups(TextInputTarget target) noexcept {
    application_message_forward_edit_cancel_native_group(target);
    application_quick_switcher_edit_cancel_native_group(target);
    application_friends_search_cancel_native_group(target);
    application_search_edit_cancel_native_group(target);
    application_media_picker_edit_cancel_native_group(target);
    application_channel_overview_edit_cancel_native_group(target);
}

inline bool profile_edit() noexcept {
    return g_app.profile && g_app.profile->scene.active && g_app.profile->scene.edit.active;
}
// The field that takes native text input. The first field that matches wins.
enum class Field : u8 { forward, quick, overview, profile, friends, gallery, search, composer };
Field base_field() noexcept {
    if (profile_edit()) return Field::profile;
    if (!(g_app.profile && g_app.profile->scene.active) && application_friends_active() &&
        application_friends_search_model())
        return Field::friends;
    if (application_media_picker_edit_focused() && application_media_picker_edit_model())
        return Field::gallery;
    return application_search_edit_focused() && application_search_edit_model() ? Field::search : Field::composer;
}
// Settings' own editor that has the focus: the store page's search editor, else the settings search. One copy: field()
// and the field's model, target, bounds and refresh all ask.
__declspec(noinline) MessageComposer* page_edit() noexcept {
    MessageComposer* store = application_store_edit_model();
    return store ? store : application_settings_search_model();
}
// Field::overview is the editor of Settings or of a modal: a modal's focused editor, else page_edit().
__declspec(noinline) bool settings_edit() noexcept {
    return application_channel_overview_edit_focused() || page_edit();
}
Field field() noexcept {
    return application_message_forward_edit_focused()      ? Field::forward
           : application_quick_switcher_edit_focused()     ? Field::quick
           : settings_edit()                               ? Field::overview
                                                           : base_field();
}
const TextEditLayoutOwner& edit_layout(Field f) noexcept {
    return f == Field::forward
               ? (application_message_forward_caption_focused() ? g_app.renderer.popup_edit_layout
                                                                : g_app.renderer.media_picker_layout)
           : f == Field::quick || f == Field::overview || f == Field::gallery ? g_app.renderer.media_picker_layout
           : f == Field::profile ? g_app.renderer.profile_edit_layout
           : f == Field::search  ? g_app.renderer.search_layout
                                 : g_app.renderer.composer_layout;
}
MessageComposer& edit_model(Field f) noexcept {
    return f == Field::forward    ? *application_message_forward_edit_model()
           : f == Field::quick    ? *application_quick_switcher_edit_model()
           : f == Field::overview ? (application_channel_overview_edit_focused()
                                         ? *application_channel_overview_edit_model()
                                         : *page_edit())
           : f == Field::profile  ? *application_profile_edit_model()
           : f == Field::friends  ? *application_friends_search_model()
           : f == Field::gallery  ? *application_media_picker_edit_model()
           : f == Field::search   ? *application_search_edit_model()
                                  : g_app.message_composer;
}
TextInputTarget edit_target(Field f) noexcept {
    return f == Field::forward    ? application_message_forward_edit_target()
           : f == Field::quick    ? application_quick_switcher_edit_target()
           : f == Field::overview && application_channel_overview_edit_focused()
               ? application_channel_overview_edit_target()
           : f == Field::friends  ? application_friends_search_target()
           : f == Field::gallery  ? application_media_picker_edit_target()
           : f == Field::search   ? application_search_edit_target()
                                  : message_composer_input_target(&edit_model(f));
}
UiRect edit_bounds(Field f) noexcept {
    if (f == Field::forward) return application_message_forward_edit_bounds();
    if (f == Field::quick) return application_quick_switcher_edit_bounds();
    // Settings' own editors are measured in the media picker's layout (d3d11_renderer_measure_settings_edit).
    if (f == Field::overview) {
        const auto& layout = g_app.renderer.media_picker_layout;
        return application_channel_overview_edit_focused()
                   ? application_channel_overview_edit_bounds()
                   : UiRect{layout.viewport_left, layout.viewport_top, layout.viewport_left + layout.width,
                            layout.viewport_top + layout.height};
    }
    if (f == Field::profile) return g_app.profile->scene.edit_content;
    if (f == Field::friends && g_app.renderer.friends_scene)
        return ui_friends_scene_edit_field(*g_app.renderer.friends_scene).text;
    if (f == Field::gallery) return application_media_picker_edit_bounds();
    if (f == Field::search) return application_search_edit_bounds();
    const auto* node =
        message_composer_scene_layout_node(g_app.message_composer_scene, MessageComposerControl::edit);
    return node ? node->content_rectangle : UiRect{};
}
bool eligible() noexcept {
    if (g_app.renderer.forum_form && g_app.renderer.forum_form->scene &&
        g_app.renderer.forum_form->scene->active)
        return false;
    if (application_downloads_active()) return false;
    if (application_message_forward_active())
        return g_app.window && application_message_forward_edit_focused() && application_window_keyboard_focus();
    if (application_quick_switcher_active())
        return g_app.window && application_quick_switcher_edit_focused() && application_window_keyboard_focus();
    if (g_app.renderer.settings_scene && g_app.renderer.settings_scene->active)
        return settings_edit() && !g_app.text_form && !g_app.popup_scene.active && application_window_keyboard_focus();
    if (!g_app.window || !g_app.renderer_ready || !g_app.account_ui || g_app.login.visible ||
        g_app.text_form || g_app.image_viewer.scene.active || g_app.reaction_viewer.active)
        return false;
    if (g_app.profile && g_app.profile->scene.active)
        return profile_edit() && application_profile_edit_focused() &&
               !g_app.popup_scene.active && application_window_keyboard_focus();
    if (application_friends_active())
        return base_field() == Field::friends && application_friends_search_focused() && !g_app.popup_scene.active &&
               application_window_keyboard_focus();
    if (g_app.renderer.friends_scene && g_app.renderer.friends_scene->active) return false;
    // The call view covers the composer: keys must not edit or send through
    // it. Beside its text chat (split) the composer is visible and editable.
    if (g_app.renderer.call_scene && ui_call_scene_covers_chat(*g_app.renderer.call_scene)) return false;
#if defined(__ANDROID__)
    // The expression keyboard leaves the composer its text input until its own search field takes it.
    if (application_media_picker_active() && (base_field() == Field::gallery || !application_media_picker_docked()))
#else
    if (application_media_picker_active())
#endif
        return base_field() == Field::gallery && application_window_keyboard_focus();
    // The thread browser covers the composer; the header search bar is the
    // only text field while it is open.
    const bool search = base_field() == Field::search;
    if (application_thread_browser_read_blocked() || search)
        return search && !g_app.popup_scene.active && application_window_keyboard_focus();
    return g_app.message_composer.focused && g_app.message_composer_scene.active &&
           g_app.message_composer.channel_id &&
           message_composer_scene_focused_control(g_app.message_composer_scene) ==
               MessageComposerControl::edit &&
           (!g_app.popup_scene.active || (g_app.popup_owner_kind == PopupOwnerKind::autocomplete ||
                                          g_app.popup_owner_kind == PopupOwnerKind::commands)) &&
           application_window_keyboard_focus();
}
// Whether input still owns the focused field. *f receives that field.
bool current_owner(const ApplicationComposerTextInput* input, Field* f) noexcept {
    if (!input || input != g_app.composer_text_input || !eligible()) return false;
    *f = field();
    return input->target == edit_target(*f) && text_input_ready(input->target);
}
bool current_layout(Field f) noexcept {
    const auto& layout = edit_layout(f);
    const bool plain = f != Field::composer;
    const auto system = plain ? g_app.renderer.glyph_text.system
                              : renderer_text_system(&g_app.renderer, ui_text_face_chat(UiTextFace::normal));
    if (!text_edit_layout_current_font(layout, system)) return false;
    if (!plain)
        return g_app.message_composer_scene.model == &g_app.message_composer &&
               text_composer_layout_current(layout, g_app.message_composer_scene, system);
    const auto& model = edit_model(f);
    const auto text = message_composer_text(model);
    if (layout.text_bytes != text.bytes || layout.text_signature != text_edit_signature(text)) return false;
    if (f == Field::profile) return true;
    const auto bounds = edit_bounds(f);
    u32 anchor = 0, caret = 0;
    return ui_rect_has_area(bounds) && utf8_utf16_position_for_byte_offset(text, model.anchor, &anchor) &&
           utf8_utf16_position_for_byte_offset(text, model.caret, &caret) && layout.anchor == anchor &&
           layout.caret_offset == caret && layout.viewport_left == bounds.left &&
           layout.viewport_top == bounds.top && layout.width == ui_rect_width(bounds) &&
           layout.height == ui_rect_height(bounds);
}
// Whether input owns the focused field and the layout of that field is current.
bool current_view(void* opaque, Field* f) noexcept {
    return current_owner(static_cast<ApplicationComposerTextInput*>(opaque), f) && current_layout(*f);
}
void project(ApplicationComposerTextInput* input, Field f) noexcept {
    secure_text_store_composition(input->store, &input->composition);
    if (f != Field::composer) return;
    auto& scene = g_app.message_composer_scene;
    scene.composition = {input->composition.spans,
                         input->composition.active ? input->composition.span_count : 0};
    ++scene.composition_revision;
}
bool field_geometry(void* opaque, Field* f, SecureTextStoreGeometry* output) noexcept {
    if (!current_view(opaque, f)) return false;
    const auto bounds = edit_bounds(*f);
    return ui_rect_has_area(bounds) && g_app.renderer.dpi && text_store_geometry(bounds, output);
}
bool geometry(void* opaque, SecureTextStoreGeometry* output) noexcept {
    Field f;
    return field_geometry(opaque, &f, output);
}
void changed(void* context) noexcept {
    auto* input = static_cast<ApplicationComposerTextInput*>(context);
    if (input != g_app.composer_text_input) return;
    input->dirty = true;
    if (input->busy) return;
    input->dirty = false;
    Field f;
    if (!current_owner(input, &f)) return;
    const u32 text_revision = edit_model(f).text_revision;
    const bool content = input->observed_text_revision != text_revision;
    input->observed_text_revision = text_revision;
    project(input, f);
    input->busy = true;
    const bool refreshed = f == Field::forward    ? application_message_forward_edit_changed(content)
                           : f == Field::quick    ? application_quick_switcher_edit_changed()
                           : f == Field::overview ? (application_channel_overview_edit_focused()
                                                         ? application_channel_overview_edit_changed(content)
                                                         : application_store_edit_changed(content) ||
                                                               application_settings_search_changed(content))
                           : f == Field::profile  ? application_profile_refresh_message()
                           : f == Field::friends  ? application_friends_search_changed(content)
                           : f == Field::gallery  ? application_media_picker_edit_changed(content)
                           : f == Field::search   ? application_search_edit_changed()
                                                  : composer_apply_result(MessageComposerResult::changed, content);
    if (g_app.composer_text_input == input) input->busy = false;
    if (!refreshed) log_write(LogLevel::warning, "ui", "composer_native_text_refresh_failed");
    application_request_frame();
}
bool point_geometry(void* opaque, SecureTextPoint client, bool round, u32* position, bool* inside) noexcept {
    Field f;
    if (!current_view(opaque, &f)) return false;
    const auto& scene = g_app.message_composer_scene;
    const auto& layout = edit_layout(f);
    const auto model = message_composer_text(edit_model(f));
    const bool plain = f != Field::composer;
    u32 hit = 0, byte = 0;
    const auto display = plain ? model : message_composer_scene_display_text(scene);
    if (!text_store_point_geometry(layout, client, round, &hit, inside) ||
        !utf8_byte_offset_for_utf16_position(display, hit, &byte))
        return false;
    if (!plain) byte = message_composer_scene_model_offset_from_display(scene, byte);
    return utf8_utf16_position_for_byte_offset(model, byte, position);
}
bool range_geometry(void* opaque, u32 first, u32 last, SecureTextRect* output, bool* clipped) noexcept {
    Field f;
    if (!current_view(opaque, &f)) return false;
    const auto& scene = g_app.message_composer_scene;
    const auto& layout = edit_layout(f);
    const auto bounds = edit_bounds(f);
    if (!layout.active || !ui_rect_has_area(bounds)) return false;
    const bool plain = f != Field::composer;
    u32 begin = 0, end = 0;
    const auto model = message_composer_text(edit_model(f));
    if (!utf8_byte_offset_for_utf16_position(model, first, &begin) ||
        !utf8_byte_offset_for_utf16_position(model, last, &end))
        return false;
    *clipped = !plain && end > scene.display_source_last;
    const auto display = plain ? model : message_composer_scene_display_text(scene);
    u32 a = 0, b = 0;
    if (!utf8_utf16_position_for_byte_offset(
            display, plain ? begin : message_composer_scene_display_offset_from_model(scene, begin), &a) ||
        !utf8_utf16_position_for_byte_offset(
            display, plain ? end : message_composer_scene_display_offset_from_model(scene, end), &b))
        return false;
    UiRect rectangle{};
    if (a == b) {
        TextEditMetric metric{};
        if (!text_edit_layout_position_geometry(layout, a, &metric)) return false;
        const float left = minimum(maximum(metric.left, bounds.left), bounds.right - 1);
        *clipped = *clipped || left != metric.left;
        rectangle = {left, metric.top, left + 1, metric.top + metric.height};
    } else {
        TextEditMetric metrics[kTextEditSelectionCapacity];
        u32 count = 0;
        if (!text_edit_layout_range_geometry(layout, a, b, {metrics, kTextEditSelectionCapacity},
                                               &count) ||
            !count)
            return false;
        rectangle = text_metrics_bounds(metrics, count);
    }
    const auto visible = ui_rect_intersection(rectangle, bounds);
    if (!ui_rect_has_area(visible)) return false;
    *clipped = *clipped || !ui_rect_equal(rectangle, visible);
    POINT origin{};
    application_content_to_client(&origin);
    const float scale = static_cast<float>(g_app.renderer.dpi) / 96.0f;
    output->left = origin.x + static_cast<i32>(visible.left * scale);
    output->top = origin.y + static_cast<i32>(visible.top * scale);
    output->right = origin.x + static_cast<i32>(visible.right * scale + 0.999f);
    output->bottom = origin.y + static_cast<i32>(visible.bottom * scale + 0.999f);
    return true;
}
}
bool application_composer_text_input_range_bounds(Utf8View text, u32 begin, u32 end, UiRect* output) noexcept {
    auto* input = g_app.composer_text_input;
    Field f;
    if (!output || !current_owner(input, &f) || !g_app.renderer.dpi) return false;
    const auto model = message_composer_text(edit_model(f));
    u32 first = 0, last = 0;
    if (model.bytes != text.bytes || !bytes_equal(model.data, text.data, text.bytes) ||
        !utf8_utf16_position_for_byte_offset(model, minimum(begin, model.bytes), &first) ||
        !utf8_utf16_position_for_byte_offset(model, minimum(end, model.bytes), &last))
        return false;
    SecureTextRect screen{};
    bool clipped = false;
    if (!range_geometry(input, first, last, &screen, &clipped)) return false;
    POINT origin{};
    application_content_to_client(&origin);
    const float scale = 96.0f / static_cast<float>(g_app.renderer.dpi);
    *output = {(screen.left - origin.x) * scale, (screen.top - origin.y) * scale, (screen.right - origin.x) * scale,
               (screen.bottom - origin.y) * scale};
    return true;
}

void application_composer_text_input_suspend() noexcept {
    auto* input = g_app.composer_text_input;
    if (!input || !input->target) return;
    const bool busy = input->busy;
    input->busy = true;
    cancel_native_groups(input->target);
    secure_text_store_unbind(&input->store);
    secure_text_store_detach(&input->store);
    reset_value(&input->target);
    reset_value(&input->composition);
    input->dirty = false;
    input->busy = busy;
    input->geometry_valid = false;
    reset_value(&g_app.message_composer_scene.composition);
    ++g_app.message_composer_scene.composition_revision;
}
void application_composer_text_input_release() noexcept {
    auto* input = g_app.composer_text_input;
    if (!input) return;
    application_composer_text_input_suspend();
    g_app.composer_text_input = nullptr;
    secure_text_store_release(&input->store);
    SecureZeroMemory(input, sizeof(*input));
    pages_release(input);
}
bool application_composer_text_input_synchronize() noexcept {
    if (!eligible()) {
        application_composer_text_input_suspend();
        return true;
    }
    auto* input = g_app.composer_text_input;
    if (!input) {
        input = commit_pages<ApplicationComposerTextInput>();
        if (!input) return false;
        g_app.composer_text_input = input;
        input->failed = !secure_text_store_initialize(
            &input->store, {g_app.window, geometry, changed, input, range_geometry, point_geometry});
        if (input->failed) log_write(LogLevel::warning, "ui", "composer_native_text_unavailable");
    }
    if (input->busy || input->failed) return true;
    input->busy = true;
    const Field f = field();
    const auto& model = edit_model(f);
    const auto target = edit_target(f);
    if (target != input->target) {
        cancel_native_groups(input->target);
        input->target = target;
        input->geometry_valid = false;
        input->observed_text_revision = model.text_revision;
        if (!secure_text_store_bind_target(&input->store, target, SecureTextInputScope::text) ||
            !secure_text_store_attach(&input->store)) {
            input->failed = true;
            application_composer_text_input_suspend();
            log_write(LogLevel::warning, "ui", "composer_native_text_unavailable");
        } else {
            secure_text_store_set_window_focus(&input->store, true);
            project(input, f);
        }
    }
    // Application edits have already committed their draft/typing state.
    if (!input->dirty) input->observed_text_revision = model.text_revision;
    secure_text_store_synchronize(&input->store);
    input->busy = false;
    if (input->dirty) changed(input);
    return true;
}
void application_composer_text_input_notify_layout() noexcept {
    auto* input = g_app.composer_text_input;
    if (!input || !input->target || input->busy || input->failed) return;
    Field f;
    SecureTextStoreGeometry current{};
    if (!field_geometry(input, &f, &current)) return;
    const auto& layout = edit_layout(f);
    const u32 revision = f == Field::forward    ? g_app.renderer.message_forward_scene->revision
                         : f == Field::quick    ? g_app.renderer.quick_switcher_scene->revision
                         : f == Field::overview ? g_app.renderer.settings_scene->revision
                         : f == Field::profile  ? g_app.profile->scene.revision
                         : f == Field::friends  ? g_app.renderer.friends_scene->revision
                         : f == Field::gallery  ? g_app.renderer.media_picker_scene->revision
                         : f == Field::search   ? g_app.renderer.search_scene->revision
                                                : g_app.message_composer_scene.observed_revision;
    if (input->geometry_valid && input->observed_layout_revision == revision &&
        input->observed_layout_builds == layout.builds &&
        bytes_equal(&current, &input->observed_geometry, sizeof(current)))
        return;
    input->observed_geometry = current;
    input->observed_layout_revision = revision;
    input->observed_layout_builds = layout.builds;
    input->geometry_valid = true;
    secure_text_store_notify_layout(&input->store);
}
bool application_composer_text_input_composing() noexcept {
    Field f;
    auto* input = g_app.composer_text_input;
    return current_owner(input, &f) && secure_text_store_composing(input->store);
}
bool application_composer_text_input_filter(const WindowEvent& event) noexcept {
    if (application_downloads_filter(event)) return true;
    if (application_message_forward_filter(event)) return true;
    if (application_quick_switcher_filter(event)) return true;
    if (!input_plain_key(event)) return false;
    application_composer_text_input_synchronize();
    auto* input = g_app.composer_text_input;
    if (!input) return false;
    const bool down = event.type == EventType::key_down;
    if (down && !input_key_was_down(event)) input->held_key = 0;
    const bool held = input->held_key && input->held_key == event.key.key;
    if (!down && held) input->held_key = 0;
    if (!input->target || input->failed) return held;
    const bool composing = application_composer_text_input_composing();
    const bool eaten = secure_text_store_filter_key(&input->store, event);
    // Enter may finish composition during TestKeyDown without being marked
    // eaten. Do not translate that same key into the application's send action.
    const u32 code = event.key.key;
    const bool command =
        code == key::enter || code == key::escape || code == key::tab ||
        ((code == 'Z' || code == 'Y' || code == key::backspace ||
          code == key::del || code == key::left || code == key::right) &&
         window_key_down(key::ctrl) && !window_key_down(key::alt));
    if (down && command && (composing || eaten) && input == g_app.composer_text_input)
        input->held_key = code;
    return eaten || held || (composing && command);
}
#if defined(__ANDROID__)
ImeField application_composer_text_input_field() noexcept {
    switch (field()) {
    case Field::composer: return ImeField::message;
    // The forward dialog's caption and the profile's message are one line sent by Enter.
    case Field::forward:
        return application_message_forward_caption_focused() ? ImeField::text : ImeField::search;
    case Field::profile: return ImeField::text;
    case Field::overview: {
        if (!application_channel_overview_edit_focused()) return ImeField::search;
        const UiSettingsScene* scene = g_app.renderer.settings_scene;
        const UiSettingsControl* control =
            scene ? ui_settings_scene_control(*scene, ui_settings_scene_focused(*scene)) : nullptr;
        return control && control->kind == UiSettingsControlKind::multiline ? ImeField::lines : ImeField::text;
    }
    default: return ImeField::search;
    }
}
bool application_composer_text_input_page() noexcept {
    const Field f = field();
    return f == Field::composer || f == Field::friends || f == Field::gallery || f == Field::search;
}
#endif
}
