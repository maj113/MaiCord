#include "maicord/ui/voice/audio_controls.hpp"
#include "control_keys.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/ui/core/paint.hpp"
#include "maicord/ui/theme/foreground_color.hpp"
#include "maicord/ui/voice/video_controls.hpp"
#include "maicord/core/utf.hpp"

namespace maicord {
namespace {
bool positive(float value) noexcept { return paint_coordinate_valid(value) && value > 0; }
// The request of a range at `point`, which the caller has checked. Volume ends at the thumb centres.
bool range_action(const UiAudioControlsProjection& projection, const UiAudioControlDescriptor& descriptor,
                  UiPoint point, UiAudioAction* out) noexcept {
    const auto track = ui_audio_controls_range_track(projection, descriptor.id);
    if (!positive(ui_rect_width(track))) return false;
    const float ratio = maximum(0.0f, minimum(1.0f, (point.x - track.left) / ui_rect_width(track)));
    return ui_audio_controls_action(projection, descriptor.id, static_cast<u32>(ratio * descriptor.maximum + .5f),
                                    out);
}
} // namespace
// A style is always theme-derived (ui_theme_audio_style keeps every extent positive and the widths ordered) or the
// default, so it needs no validation here.
bool ui_audio_controls_action(const UiAudioControlsProjection& projection, UiAudioControl id, u32 value,
                              UiAudioAction* out) noexcept {
    const auto* descriptor = ui_audio_controls_find(projection, id);
    if (!descriptor || !descriptor->enabled) return false;
    const auto& state = projection.playback;
    UiAudioAction request{id, state.owner, state.generation, state.revision};
    switch (id) {
    case UiAudioControl::play_pause:
        request.value = state.error || !state.playing;
        break;
    case UiAudioControl::mute:
        request.value = !state.muted;
        break;
    case UiAudioControl::seek:
        request.position_ms = ui_video_seek_position(state.duration_ms, minimum(value, 10000u));
        break;
    case UiAudioControl::volume:
        request.volume = minimum(value, 100u);
        break;
    case UiAudioControl::download: break;
    default: return false;
    }
    *out = request;
    return true;
}

float ui_audio_card_height(const UiAudioControlsStyle& style, float width, bool voice) noexcept {
    if (!positive(width) || width < style.minimum_width) return 0;
    return 2 * style.padding + 2 * style.target + style.gap + (voice ? 0 : style.title_height + style.gap);
}
UiAudioPageLayout ui_audio_page_layout(const UiRect& stage, const UiAudioControlsStyle& style) noexcept {
    constexpr float kArt = 240, kArtMinimum = 96, kGap = 16, kTitle = 24, kSource = 18;
    UiAudioPageLayout out{};
    const float width = minimum(style.maximum_width, ui_rect_width(stage));
    const float height = ui_audio_card_height(style, width);
    if (!height || height > ui_rect_height(stage)) return out;
    const float text = kTitle + kSource + 2 * kGap;
    const float art = minimum(kArt, minimum(width, ui_rect_height(stage) - height - text));
    const bool full = art >= kArtMinimum;
    const float middle = (stage.left + stage.right) * .5f, left = middle - width * .5f;
    float top = (stage.top + stage.bottom - height - (full ? art + text : 0)) * .5f;
    if (full) {
        out.art = {middle - art * .5f, top, middle + art * .5f, top + art};
        top += art + kGap;
        out.title = {left, top, left + width, top + kTitle};
        out.source = {left, top + kTitle, left + width, top + kTitle + kSource};
        top += kTitle + kSource + kGap;
    }
    out.card = {left, top, left + width, top + height};
    return out;
}
bool ui_audio_card_geometry(const UiRect& bounds, const UiAudioControlsStyle& style, UiAudioCardGeometry* out,
                            bool voice) noexcept {
    if (!(ui_coordinate_valid(bounds.left) & ui_coordinate_valid(bounds.top) &
          ui_coordinate_valid(bounds.right) & ui_coordinate_valid(bounds.bottom)))
        return false;
    const float width = minimum(ui_rect_width(bounds), style.maximum_width);
    const float height = ui_audio_card_height(style, width, voice);
    if (!height || ui_rect_height(bounds) < height) return false;
    UiAudioCardGeometry geometry{};
    geometry.bounds = {bounds.left, bounds.top, bounds.left + width, bounds.top + height};
    geometry.voice = voice;
    geometry.footer_rows = 1;
    const float left = bounds.left + style.padding, right = geometry.bounds.right - style.padding;
    float top = bounds.top + style.padding;
    if (!voice) {
        geometry.title = {left, top, right, top + style.title_height};
        top += style.title_height + style.gap;
    }
    geometry.play_pause = {left, top, left + style.target, top + style.target};
    geometry.seek = {left + style.target + style.gap, top, right, top + style.target};
    geometry.status = geometry.seek;
    top += style.target + style.gap;
    geometry.download = {right - style.target, top, right, top + style.target};
    geometry.mute = {geometry.download.left - style.gap - style.target, top,
                     geometry.download.left - style.gap, top + style.target};
    const float remaining = geometry.mute.left - style.gap - left;
    geometry.compact = remaining < style.time_width + style.gap + style.volume_width;
    const float time_width = geometry.compact ? minimum(style.time_width, remaining) : style.time_width;
    geometry.time = {left, top, left + time_width, top + style.target};
    geometry.volume = geometry.compact ? UiRect{left, top, left + minimum(style.volume_width, remaining),
                                                top + style.target}
                                       : UiRect{geometry.mute.left - style.gap - style.volume_width, top,
                                                geometry.mute.left - style.gap, top + style.target};
    // A compact card expands its volume only for the pointer or the keyboard (see expand_volume).
    geometry.volume_expanded = !geometry.compact;
    if (ui_rect_width(geometry.seek) < style.target || ui_rect_width(geometry.time) < style.target ||
        ui_rect_width(geometry.volume) < style.target)
        return false;
    *out = geometry;
    return true;
}
bool ui_audio_controls_project(const UiAudioPlaybackState& state, const UiRect& bounds,
                               const UiAudioControlsStyle& style, const Theme& theme,
                               UiAudioControlsProjection* out) noexcept {
    if (!state.owner || !state.generation || !state.revision || state.volume > 100 ||
        (state.has_duration && state.elapsed_ms > state.duration_ms) ||
        state.waveform.count > kUiAudioWaveformMaximum || (state.waveform.count && !state.waveform.data) ||
        state.title.bytes > 512 ||
        (state.title.bytes && (!state.title.data || !utf8_validate(state.title).valid)))
        return false;
    UiAudioCardGeometry card{};
    if (!ui_audio_card_geometry(bounds, style, &card, state.voice)) return false;
    // Built in place once nothing can reject it, so a rejected projection leaves *out as it was.
    auto& projection = *out;
    reset_value(&projection);
    projection.geometry = card;
    projection.playback = state;
    projection.volume_thumb_inset = style.volume_thumb_extent * .5f;
    projection.surface = theme.surface;
    projection.focus = theme.tokens.border.focus;
    projection.track = theme.interactive;
    projection.waveform = theme.text_secondary;
    projection.played = theme.tokens.emphasis.outline;
    ui_video_append_clock(projection.time_text, projection.time_bytes, state.elapsed_ms, false);
    if (projection.geometry.compact) projection.time_text[projection.time_bytes++] = '\n';
    else {
        projection.time_text[projection.time_bytes++] = ' ';
        projection.time_text[projection.time_bytes++] = '/';
        projection.time_text[projection.time_bytes++] = ' ';
    }
    if (state.has_duration)
        ui_video_append_clock(projection.time_text, projection.time_bytes, state.duration_ms, false);
    else {
        static constexpr char unknown[] = "--:--";
        for (u32 i = 0; i < 5; ++i) projection.time_text[projection.time_bytes++] = unknown[i];
    }
    const auto& geometry = projection.geometry;
    const UiAudioControl ids[]{UiAudioControl::play_pause, UiAudioControl::seek,   UiAudioControl::time,
                               UiAudioControl::mute,       UiAudioControl::volume, UiAudioControl::download,
                               UiAudioControl::status,     UiAudioControl::title};
    const UiRect rectangles[]{geometry.play_pause, geometry.seek,     geometry.time,   geometry.mute,
                              geometry.volume,     geometry.download, geometry.status, geometry.title};
    for (u32 i = 0; i < kUiAudioControlCount; ++i) {
        auto& descriptor = projection.controls[i];
        descriptor.id = ids[i];
        descriptor.bounds = rectangles[i];
        descriptor.text_style = style.text_style;
        descriptor.foreground = theme.text_primary;
        descriptor.background = theme.interactive;
        descriptor.kind = i == 1 || i == 4   ? UiAudioControlKind::range
                          : i == 2 || i >= 6 ? UiAudioControlKind::label
                                             : UiAudioControlKind::button;
    }
    auto& play = projection.controls[0];
    play.label = state.error ? style.retry : state.playing ? style.pause : style.play;
    play.enabled = state.can_play && !state.loading;
    play.selected = state.playing;
    auto& seek = projection.controls[1];
    seek.enabled =
        state.can_seek && state.has_duration && state.duration_ms && !state.error && !state.loading;
    seek.maximum = 10000;
    seek.value = state.has_duration ? ui_video_seek_value(state.elapsed_ms, state.duration_ms) : 0;
    seek.hidden = state.loading || state.error;
    auto& mute = projection.controls[3];
    mute.label = state.muted ? style.unmute : style.mute;
    mute.enabled = state.can_volume && !state.error;
    mute.selected = state.muted;
    auto& volume = projection.controls[4];
    volume.enabled = state.can_volume && !state.error;
    volume.value = state.volume;
    volume.maximum = 100;
    volume.hidden = !geometry.volume_expanded || !volume.enabled;
    projection.controls[2].hidden = geometry.compact && !volume.hidden;
    auto& download = projection.controls[5];
    download.label = style.download;
    download.enabled = state.can_download;
    auto& status = projection.controls[6];
    status.label = state.error     ? (state.sound_server ? style.sound_server : style.error)
                   : state.loading ? style.loading
                                   : Utf8View{};
    status.hidden = status.label.bytes == 0;
    status.foreground = state.error ? ui_foreground_color(theme, theme.notification) : theme.text_secondary;
    auto& title = projection.controls[7];
    title.label = state.voice ? style.voice_title : state.title;
    title.hidden = state.voice || title.label.bytes == 0;
    for (auto& descriptor : projection.controls)
        if (!descriptor.enabled && descriptor.kind != UiAudioControlKind::label)
            descriptor.foreground = theme.text_secondary;
    return true;
}
const UiAudioControlDescriptor* ui_audio_controls_find(const UiAudioControlsProjection& projection,
                                                       UiAudioControl id) noexcept {
    for (const auto& descriptor : projection.controls)
        if (descriptor.id == id) return &descriptor;
    return nullptr;
}
Utf8View ui_audio_controls_label(const UiAudioControlsProjection& projection, UiAudioControl id) noexcept {
    if (id == UiAudioControl::time) return {projection.time_text, projection.time_bytes};
    const auto* descriptor = ui_audio_controls_find(projection, id);
    return descriptor ? descriptor->label : Utf8View{};
}
UiAudioControl ui_audio_controls_hit(const UiAudioControlsProjection& projection, UiPoint point) noexcept {
    if (!(ui_coordinate_valid(point.x) & ui_coordinate_valid(point.y))) return UiAudioControl::none;
    for (const auto& descriptor : projection.controls)
        if (!descriptor.hidden & descriptor.enabled & ui_rect_contains(descriptor.bounds, point.x, point.y))
            return descriptor.id;
    return UiAudioControl::none;
}
UiRect ui_audio_controls_range_track(const UiAudioControlsProjection& projection,
                                     UiAudioControl id) noexcept {
    const auto* descriptor = ui_audio_controls_find(projection, id);
    if (!descriptor || descriptor->kind != UiAudioControlKind::range) return {};
    auto track = descriptor->bounds;
    if (id == UiAudioControl::volume) {
        track.left += projection.volume_thumb_inset;
        track.right -= projection.volume_thumb_inset;
    }
    return track;
}
bool ui_audio_controls_pointer_action(const UiAudioControlsProjection& projection, UiPoint point,
                                      UiAudioAction* out) noexcept {
    const auto id = ui_audio_controls_hit(projection, point);
    const auto* descriptor = ui_audio_controls_find(projection, id);
    if (!descriptor) return false;
    return descriptor->kind == UiAudioControlKind::range
               ? range_action(projection, *descriptor, point, out)
               : ui_audio_controls_action(projection, id, descriptor->value, out);
}
bool ui_audio_controls_key(const UiAudioControlsProjection& projection, UiAudioKey key,
                           UiAudioControl* focus, UiAudioAction* out) noexcept {
    static constexpr UiAudioControl order[]{UiAudioControl::play_pause, UiAudioControl::seek, UiAudioControl::mute,
                                     UiAudioControl::volume, UiAudioControl::download};
    return ui_control_keys::key<UiAudioControlKind>(
        projection, key, focus, out, ConstSlice<UiAudioControl>{order, 5}, ui_audio_controls_find,
        ui_audio_controls_action, [](UiAudioControl id) noexcept { return id == UiAudioControl::seek ? 500u : 5u; });
}
// A request comes from a projection, whose owner, generation and revision are never zero.
bool ui_audio_action_current(const UiAudioPlaybackState& state, const UiAudioAction& request) noexcept {
    if (request.owner != state.owner || request.generation != state.generation || request.revision != state.revision)
        return false;
    switch (request.control) {
    case UiAudioControl::play_pause: return state.can_play && !state.loading;
    case UiAudioControl::seek:
        return state.can_seek && state.has_duration && state.duration_ms && !state.loading &&
               !state.error && request.position_ms <= state.duration_ms;
    case UiAudioControl::mute: return state.can_volume && !state.error;
    case UiAudioControl::volume: return state.can_volume && !state.error && request.volume <= 100;
    case UiAudioControl::download: return state.can_download;
    default: return false;
    }
}

namespace {
// The owner widget takes input.
bool owner_current(UiWidgetReference owner) noexcept {
    const auto* widget = ui_widget_reference_resolve(owner);
    return widget && (widget->flags & ui_widget_enabled) && !(widget->flags & ui_widget_block_input);
}
bool scene_current(const UiAudioScene& scene) noexcept { return scene.active && owner_current(scene.owner); }
bool eligible(const UiAudioScene& scene, UiAudioControl id, bool require_visible = true) noexcept {
    const auto* descriptor = ui_audio_controls_find(scene.projection, id);
    return scene_current(scene) && descriptor && descriptor->enabled &&
           (!require_visible || !descriptor->hidden) &&
           ui_rect_usable(ui_rect_overlap(descriptor->bounds, scene.clip));
}
void expand_volume(UiAudioScene& scene) noexcept {
    auto& projection = scene.projection;
    auto& volume = projection.controls[4];
    const bool expanded = !projection.geometry.compact || scene.capture == UiAudioControl::volume ||
                          scene.hover == UiAudioControl::mute || scene.hover == UiAudioControl::volume ||
                          (scene.keyboard_focus &&
                           (scene.focus == UiAudioControl::mute || scene.focus == UiAudioControl::volume));
    projection.geometry.volume_expanded = expanded;
    volume.hidden = !volume.enabled || !expanded;
    projection.controls[2].hidden = projection.geometry.compact && !volume.hidden;
}
// A captured range drag clamps the pointer into the range and never admits another control.
bool captured_action(const UiAudioScene& scene, UiPoint point, UiAudioAction* out) noexcept {
    const auto* descriptor = ui_audio_controls_find(scene.projection, scene.capture);
    if (!eligible(scene, scene.capture) || descriptor->kind != UiAudioControlKind::range ||
        !paint_coordinate_valid(point.x) || !paint_coordinate_valid(point.y))
        return false;
    const auto visible = ui_rect_overlap(descriptor->bounds, scene.clip);
    point.x = maximum(visible.left, minimum(visible.right, point.x));
    return range_action(scene.projection, *descriptor, point, out);
}
} // namespace
bool ui_audio_scene_project(UiAudioScene* scene, const UiAudioPlaybackState& state, UiRect bounds,
                            UiRect clip, UiWidgetReference owner, UiAudioSourceSurface surface,
                            const UiAudioControlsStyle& style, const Theme& theme) noexcept {
    UiAudioControlsProjection projection; // Written whole by ui_audio_controls_project before any read.
    const bool same_source = scene->active && scene->surface == surface &&
                             scene->owner.manager == owner.manager &&
                             ui_widget_handle_equal(scene->owner.handle, owner.handle) &&
                             scene->projection.playback.owner == state.owner &&
                             scene->projection.playback.generation == state.generation &&
                             scene->projection.playback.revision == state.revision;
    if (!owner_current(owner) || !ui_rect_usable(clip) ||
        !ui_audio_controls_project(state, bounds, style, theme, &projection) ||
        !ui_rect_usable(ui_rect_overlap(projection.geometry.bounds, clip))) {
        reset_value(scene);
        return false;
    }
    const auto old_focus = scene->focus, old_hover = scene->hover, old_capture = scene->capture;
    const bool keyboard_focus = scene->keyboard_focus;
    const UiRect effective = ui_rect_overlap(projection.geometry.bounds, clip);
    const bool same_geometry =
        same_source && ui_rect_equal(scene->clip, effective) &&
        ui_rect_equal(scene->projection.geometry.bounds, projection.geometry.bounds) &&
        scene->projection.volume_thumb_inset == projection.volume_thumb_inset;
    bool preserve_capture = false;
    if (same_geometry) {
        const auto* previous = ui_audio_controls_find(scene->projection, old_capture);
        const auto* current = ui_audio_controls_find(projection, old_capture);
        preserve_capture =
            previous && current && ui_rect_equal(previous->bounds, current->bounds) && current->enabled;
    }
    reset_value(scene);
    copy_value(&scene->projection, projection);
    scene->style = style;
    scene->clip = effective;
    scene->owner = owner;
    scene->surface = surface;
    scene->active = true;
    if (same_source && eligible(*scene, old_focus, false)) {
        scene->focus = old_focus;
        scene->keyboard_focus = keyboard_focus;
    }
    if (same_geometry && eligible(*scene, old_hover, false)) scene->hover = old_hover;
    if (preserve_capture) scene->capture = old_capture;
    expand_volume(*scene);
    return true;
}
UiAudioControl ui_audio_scene_hit(const UiAudioScene& scene, UiPoint point) noexcept {
    return scene_current(scene) && ui_rect_hit(scene.clip, point)
               ? ui_audio_controls_hit(scene.projection, point)
               : UiAudioControl::none;
}
bool ui_audio_scene_hover(UiAudioScene* scene, UiPoint point) noexcept {
    const auto previous = scene->hover;
    const bool previous_volume = scene->projection.controls[4].hidden;
    scene->hover = ui_audio_scene_hit(*scene, point);
    expand_volume(*scene);
    return scene->hover != previous || scene->projection.controls[4].hidden != previous_volume;
}
bool ui_audio_scene_focus(UiAudioScene* scene, UiAudioControl id, bool keyboard) noexcept {
    if (!eligible(*scene, id, false)) return false;
    scene->focus = id;
    scene->keyboard_focus = keyboard;
    expand_volume(*scene);
    return true;
}
void ui_audio_scene_blur(UiAudioScene* scene) noexcept {
    scene->focus = scene->hover = scene->capture = UiAudioControl::none;
    scene->keyboard_focus = false;
    expand_volume(*scene);
}
UiAudioSceneResult ui_audio_scene_pointer(UiAudioScene* scene, UiAudioPointerEvent event,
                                          UiPoint point) noexcept {
    UiAudioSceneResult result{};
    if (event == UiAudioPointerEvent::cancel || !scene_current(*scene)) {
        result.handled = scene->capture != UiAudioControl::none;
        result.release_capture = result.handled;
        ui_audio_scene_blur(scene);
        return result;
    }
    if (event == UiAudioPointerEvent::leave) {
        scene->hover = UiAudioControl::none;
        expand_volume(*scene);
        result.handled = scene->capture != UiAudioControl::none;
        return result;
    }
    if (event == UiAudioPointerEvent::move) {
        ui_audio_scene_hover(scene, point);
        result.handled = scene->capture != UiAudioControl::none;
        if (result.handled) result.action_requested = captured_action(*scene, point, &result.action);
        return result;
    }
    if (event == UiAudioPointerEvent::down) {
        const auto id = ui_audio_scene_hit(*scene, point);
        if (id == UiAudioControl::none) return result;
        scene->focus = scene->capture = id;
        scene->keyboard_focus = false;
        scene->hover = id;
        expand_volume(*scene);
        result.handled = result.request_capture = true;
        result.action_requested = captured_action(*scene, point, &result.action);
        return result;
    }
    if (event == UiAudioPointerEvent::up && scene->capture != UiAudioControl::none) {
        const auto id = scene->capture;
        result.handled = result.release_capture = true;
        const auto* descriptor = ui_audio_controls_find(scene->projection, id);
        if (descriptor->kind == UiAudioControlKind::range)
            result.action_requested = captured_action(*scene, point, &result.action);
        else if (ui_audio_scene_hit(*scene, point) == id)
            result.action_requested =
                ui_audio_controls_action(scene->projection, id, descriptor->value, &result.action);
        scene->capture = UiAudioControl::none;
        ui_audio_scene_hover(scene, point);
        return result;
    }
    return result;
}
UiAudioSceneResult ui_audio_scene_key(UiAudioScene* scene, UiAudioKey key) noexcept {
    UiAudioSceneResult result{};
    if (!scene_current(*scene)) return result;
    if (key == UiAudioKey::next || key == UiAudioKey::previous) {
        for (u32 i = 0; i < 5; ++i) {
            if (!ui_audio_controls_key(scene->projection, key, &scene->focus, &result.action)) break;
            if (eligible(*scene, scene->focus, false)) {
                result.handled = true;
                break;
            }
        }
        if (!result.handled) {
            scene->focus = UiAudioControl::none;
            expand_volume(*scene);
        }
    } else if (eligible(*scene, scene->focus, false))
        result.handled = ui_audio_controls_key(scene->projection, key, &scene->focus, &result.action);
    if (result.handled) {
        scene->keyboard_focus = true;
        expand_volume(*scene);
        result.action_requested = result.action.control != UiAudioControl::none &&
                                  ui_audio_action_current(scene->projection.playback, result.action);
    }
    return result;
}
} // namespace maicord
