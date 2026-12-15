#include "maicord/ui/voice/video_scene.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/deadline.hpp"
#include "maicord/core/decimal.hpp"
#include "maicord/core/hash.hpp"
#include "maicord/core/utf.hpp"
#include "maicord/ui/controls/settings_controls.hpp"
#include "maicord/ui/controls/settings_tokens.hpp"
#include "maicord/ui/kit/scene_kit.hpp"

namespace maicord {
namespace {
const UiVideoControlDescriptor* descriptor(const UiVideoScene& scene, UiVideoControl id) noexcept {
    for (const auto& control : scene.projection.controls)
        if (control.id == id) return &control;
    return nullptr;
}
inline bool eligible(const UiVideoScene& scene, UiVideoControl id) noexcept {
    const auto* control = descriptor(scene, id);
    return scene.active && control && control->enabled && !control->hidden &&
           ui_rect_usable(ui_rect_overlap(control->bounds, scene.clip));
}
// The keyboard also reaches an enabled volume slider while it is collapsed: focus opens it.
inline bool keyboard_volume(const UiVideoScene& scene, const UiVideoControlDescriptor& control) noexcept {
    return control.id == UiVideoControl::volume && control.enabled &&
           ui_rect_usable(ui_rect_overlap(control.bounds, scene.clip));
}
inline bool same_playback_source(const UiVideoScene& scene, const UiVideoPlaybackState& playback) noexcept {
    return scene.active && scene.projection.playback.owner == playback.owner &&
           scene.projection.playback.generation == playback.generation &&
           scene.projection.playback.revision == playback.revision;
}
inline bool controls_requested(const UiVideoScene& scene) noexcept {
    return scene.projection.playback.error || (scene.preview_hovered && !scene.idle) ||
           scene.capture != UiVideoControl::none || (scene.keyboard_focus && eligible(scene, scene.focus));
}
inline bool idle_countdown(const UiVideoScene& scene) noexcept {
    const auto& playback = scene.projection.playback;
    return scene.style.idle_ms && scene.preview_hovered && playback.playing && !playback.buffering &&
           !playback.error && scene.capture == UiVideoControl::none &&
           !(scene.keyboard_focus && eligible(scene, scene.focus));
}
// The controls' fade: a linear motion transition in one scope (a zeroed one has none until its first tick).
constexpr UiMotionScope kControlsScope{1, 1};
void reset_controls(UiVideoScene& scene) noexcept {
    ui_motion_transition_reset(&scene.controls_transition, kControlsScope, controls_requested(scene) ? 1.0f : 0.0f);
}
void settle_immediate_controls(UiVideoScene& scene) noexcept {
    if (!scene.style.fade_ms) reset_controls(scene);
}
struct ControlsPresentationState {
    UiMotionTransition transition{};
    u64 activity_ms{};
    float hover_x{};
    bool preview_hovered{}, idle{};
};
ControlsPresentationState controls_presentation_state(const UiVideoScene& scene) noexcept {
    return {scene.controls_transition, scene.activity_ms, scene.hover_x, scene.preview_hovered, scene.idle};
}
void restore_controls_presentation(UiVideoScene& scene, const ControlsPresentationState& previous,
                                   bool same_source, bool same_geometry) noexcept {
    if (same_source) {
        scene.controls_transition = previous.transition;
        scene.activity_ms = previous.activity_ms;
        scene.preview_hovered = same_geometry && previous.preview_hovered;
        scene.idle = previous.idle && idle_countdown(scene);
        scene.hover_x = previous.hover_x;
    } else {
        reset_controls(scene);
    }
    settle_immediate_controls(scene);
}
bool volume_expanded(const UiVideoScene& scene) noexcept {
    if (scene.capture == UiVideoControl::seek) return scene.projection.volume_expanded;
    return scene.capture == UiVideoControl::volume || scene.capture == UiVideoControl::mute ||
           scene.hover == UiVideoControl::volume || scene.hover == UiVideoControl::mute ||
           (scene.keyboard_focus &&
            (scene.focus == UiVideoControl::volume || scene.focus == UiVideoControl::mute));
}
inline UiRect range_track(UiRect bounds, const UiVideoSceneStyle& style, bool collection = false) noexcept {
    if (collection) bounds.top = (bounds.top + bounds.bottom) * .5f;
    const float center_y = (bounds.top + bounds.bottom) * .5f;
    const float half_thumb = style.thumb_size * .5f;
    return {bounds.left + half_thumb, center_y - style.track_height * .5f,
            bounds.right - half_thumb, center_y + style.track_height * .5f};
}
constexpr u32 kVolumeSteps = 101;
// The shared settings slider with the player's thumb and track sizes, so seek
// and volume match. The media chrome is light on black in every appearance.
struct VolumeTokens : UiSettingsThemeTokens {
    explicit VolumeTokens(const UiVideoSceneStyle& style) noexcept : UiSettingsThemeTokens(kDefaultTheme) {
        metric.slider_grabber = style.thumb_size;
        metric.slider_bar = style.track_height;
    }
};
// Centred in the volume control; its grabber sets the pill behind it.
UiSliderGeometry volume_slider(const UiSettingsTokens& tokens, const UiRect& bounds, u32 value) noexcept {
    const float middle = (bounds.top + bounds.bottom) * .5f, half = ui_slider_height(tokens, false) * .5f;
    return ui_slider_geometry(tokens, {bounds.left, middle - half, bounds.right, middle + half}, kVolumeSteps,
                              value, false);
}
u32 track_label(char* output, u16 track) noexcept {
    copy_bytes(output, "Track ", 6);
    return 6 + decimal_write(output + 6, track);
}
// The bubble follows the hovered second rather than the raw pointer, so
// its glyphs move only when the label changes.
void update_hover_time(UiVideoScene& scene) noexcept {
    const u16 previous_track = scene.hover_track;
    scene.hover_track = 0;
    if ((scene.hover == UiVideoControl::track || scene.capture == UiVideoControl::track) && eligible(scene, UiVideoControl::track)) {
        const auto* selected = descriptor(scene, UiVideoControl::track);
        const auto track = range_track(selected->bounds, scene.style, true);
        const float ratio = maximum(0.0f, minimum(1.0f, (scene.hover_x - track.left) / ui_rect_width(track)));
        scene.hover_track = static_cast<u16>(minimum(selected->maximum, static_cast<u32>(ratio * selected->maximum + .5f)) + 1);
        if (previous_track != scene.hover_track) {
            scene.track_hover_since_ms = 0; scene.track_hover_requested = false;
            scene.hover_time_bytes = track_label(scene.hover_time, scene.hover_track);
        }
        scene.hover_x = track.left + ui_rect_width(track) * (scene.hover_track - 1) / maximum(1u, selected->maximum);
        return;
    }
    scene.track_hover_since_ms = 0; scene.track_hover_requested = false;
    scene.hover_time_bytes = 0;
    const auto* control = descriptor(scene, UiVideoControl::seek);
    const u64 duration = scene.projection.playback.duration_ms;
    // eligible() implies the descriptor exists.
    if ((scene.hover != UiVideoControl::seek && scene.capture != UiVideoControl::seek) ||
        !eligible(scene, UiVideoControl::seek) || !duration)
        return;
    const auto track = range_track(control->bounds, scene.style);
    if (track.right <= track.left) return;
    const float ratio = maximum(0.0f, minimum(1.0f, (scene.hover_x - track.left) / ui_rect_width(track)));
    const u64 at = static_cast<u64>(static_cast<double>(duration) * ratio) / 1000 * 1000;
    ui_video_append_clock(scene.hover_time, scene.hover_time_bytes, at, duration >= 3'600'000);
    scene.hover_x = track.left + ui_rect_width(track) * static_cast<float>(static_cast<double>(at) / duration);
}
bool range_request(UiVideoScene& scene, UiVideoControl id, UiPoint point,
                   UiVideoAction* out) noexcept {
    const auto* control = descriptor(scene, id);
    if (!eligible(scene, id) || control->kind != UiVideoControlKind::range ||
        !paint_coordinate_valid(point.x) || !paint_coordinate_valid(point.y))
        return false;
    const auto visible = ui_rect_overlap(control->bounds, scene.clip);
    const float clamped_x = maximum(visible.left, minimum(visible.right, point.x));
    // Requests follow the painted thumb centers. The larger rectangle remains
    // the pointer target, so its end gutters also reach the exact endpoints.
    const auto track = range_track(control->bounds, scene.style, id == UiVideoControl::track);
    if (track.right <= track.left) return false;
    const float ratio =
        maximum(0.0f, minimum(1.0f, (clamped_x - track.left) / ui_rect_width(track)));
    const u32 value = id == UiVideoControl::volume
                          ? ui_slider_index_at(volume_slider(VolumeTokens(scene.style), control->bounds,
                                                             control->value),
                                               kVolumeSteps, clamped_x)
                          : minimum(control->maximum, static_cast<u32>(ratio * control->maximum + .5f));
    UiVideoAction request{id, scene.projection.playback.owner, scene.projection.playback.generation,
                          scene.projection.playback.revision};
    u64 requested = value;
    if (id == UiVideoControl::seek)
        requested = request.position_ms = ui_video_seek_position(scene.projection.playback.duration_ms, value);
    else if (id == UiVideoControl::track) requested = request.collection_track = static_cast<u16>(value + 1);
    else request.volume = value;
    if (scene.capture_value_valid && scene.capture_value == requested) return false;
    scene.capture_value = requested;
    scene.capture_value_valid = true;
    *out = request;
    return true;
}
bool symbol(PaintStream* paint, const UiRect& bounds, UiVideoControl id, const UiVideoPlaybackState& playback,
            float extent, const Color& color, bool error, float offset) noexcept {
    const float size = minimum(extent, minimum(ui_rect_width(bounds), ui_rect_height(bounds)));
    const float left = (bounds.left + bounds.right - size) * .5f;
    const float top = (bounds.top + bounds.bottom - size) * .5f + offset;
    const UiIcon icon =
        error                              ? UiIcon::warning
        : id == UiVideoControl::play_pause ? (playback.playing ? UiIcon::pause : UiIcon::play)
        : id == UiVideoControl::previous_track ? UiIcon::chevron_left
        : id == UiVideoControl::next_track ? UiIcon::chevron_right
        : id == UiVideoControl::expand     ? (playback.expanded ? UiIcon::minimize : UiIcon::maximize)
        : playback.muted || !playback.has_audio || !playback.volume ? UiIcon::speaker_muted
        : playback.volume < 50                                       ? UiIcon::volume_low
                                                                     : UiIcon::speaker;
    return ui_icon_paint(paint, icon, {left, top, left + size, top + size}, color);
}
// ui_video_scene_text_output reads two theme colours (the status line); its other colours are kDefaultTheme's. One
// span from the first to the second (the syntax colours lie between them) keeps the single hash call.
u64 text_revision(const UiVideoScene& scene, const Theme& theme) noexcept {
    u64 hash = hash64_words(kHash64Seed, &theme.notification, __builtin_offsetof(Theme, text_secondary) +
                                                                  sizeof(Color) - __builtin_offsetof(Theme, notification));
    hash = hash64_words(hash, &scene.projection.bounds, sizeof(UiRect));
    hash = hash64_words(hash, &scene.clip, sizeof(UiRect));
    for (const auto& control : scene.projection.controls) {
        hash = hash64_words(hash, &control.bounds, sizeof(UiRect));
        hash = hash64_mix(hash, control.text_style);
        hash = hash64_mix(hash, !control.hidden);
        if (!control.hidden &&
            (control.id == UiVideoControl::time || control.id == UiVideoControl::status || control.id == UiVideoControl::track)) {
            const auto label = ui_video_scene_label(scene, control.id);
            hash = hash64_words(hash, label.data, label.bytes);
        }
    }
    hash = hash64_mix(hash, scene.projection.playback.error);
    return hash ? hash : 1;
}
} // namespace

bool ui_video_scene_project(UiVideoScene* scene, const UiVideoPlaybackState& playback, UiRect preview,
                            UiRect clip, const UiVideoControlsStyle& controls,
                            const UiVideoSceneStyle& style, const Theme& theme) noexcept {
    UiVideoControlsProjection projected_controls;
    const float width = ui_rect_width(preview) - 2 * style.inset;
    const float height = ui_video_controls_height(controls, width, playback.collection_count != 0);
    const UiRect bounds{preview.left + style.inset, preview.bottom - style.inset - height,
                        preview.right - style.inset, preview.bottom - style.inset};
    const bool same_source = same_playback_source(*scene, playback);
    if (!ui_rect_usable(clip) || !ui_rect_usable(preview) ||
        ui_rect_height(preview) < height + 2 * style.inset ||
        !ui_video_controls_project(playback, bounds, controls, theme, &projected_controls,
                                   same_source && volume_expanded(*scene)) ||
        !ui_rect_usable(ui_rect_overlap(preview, clip))) {
        reset_value(scene);
        return false;
    }
    auto& status = projected_controls.controls[5];
    // The descriptor retains its semantic loading label; this visual scene
    // renders loading as native geometry and keeps error text available.
    status.hidden = !playback.error || status.label.bytes == 0;
    const float status_bottom = bounds.top - maximum(controls.gap, 4.0f);
    status.bounds = {bounds.left + controls.padding + 8, status_bottom - controls.status_height,
                     bounds.right - controls.padding - 8, status_bottom};
    if (!status.hidden && status.bounds.top < preview.top + style.inset) {
        status.bounds = {
            projected_controls.controls[2].bounds.left, projected_controls.controls[2].bounds.top,
            projected_controls.controls[1].bounds.right, projected_controls.controls[2].bounds.bottom};
        projected_controls.controls[2].hidden = true;
        projected_controls.controls[1].hidden = true;
        projected_controls.controls[4].hidden = true;
    }
    const UiRect effective = ui_rect_overlap(preview, clip);
    const bool geometry_same = same_source && ui_rect_equal(scene->clip, effective) &&
                               ui_rect_equal(scene->projection.bounds, bounds);
    const auto old_focus = scene->focus, old_hover = scene->hover, old_capture = scene->capture;
    const u64 old_capture_value = scene->capture_value;
    const bool old_capture_value_valid = scene->capture_value_valid;
    const auto previous_presentation = controls_presentation_state(*scene);
    const bool keyboard_focus = scene->keyboard_focus;
    const auto control_geometry_same = [&](UiVideoControl id) noexcept {
        const auto* previous = descriptor(*scene, id);
        for (const auto& control : projected_controls.controls) {
            if (control.id == id)
                return geometry_same && previous && ui_rect_equal(previous->bounds, control.bounds);
        }
        return false;
    };
    const bool preserve_hover = control_geometry_same(old_hover);
    const bool preserve_capture = control_geometry_same(old_capture);
    char old_title[sizeof(scene->track_title)];
    const u16 old_title_bytes = same_source && scene->projection.playback.collection_track == playback.collection_track ? scene->track_title_bytes : 0;
    copy_bytes(old_title, scene->track_title, old_title_bytes);
    char old_tip[sizeof(scene->hover_time)];
    const u32 old_tip_bytes = preserve_hover ? scene->hover_time_bytes : 0;
    copy_bytes(old_tip, scene->hover_time, old_tip_bytes);
    const u16 old_track = preserve_hover ? scene->hover_track : 0;
    const u64 old_since = preserve_hover ? scene->track_hover_since_ms : 0;
    const bool old_requested = preserve_hover && scene->track_hover_requested;
    reset_value(scene);
    copy_bytes(scene->track_title, old_title, old_title_bytes); scene->track_title_bytes = old_title_bytes;
    copy_bytes(scene->hover_time, old_tip, old_tip_bytes); scene->hover_time_bytes = old_tip_bytes;
    scene->hover_track = old_track; scene->track_hover_since_ms = old_since; scene->track_hover_requested = old_requested;
    copy_value(&scene->projection, projected_controls);
    scene->style = style;
    scene->clip = effective;
    scene->preview = preview;
    scene->text_advance = controls.time_advance;
    scene->active = true;
    if (playback.buffering && !playback.error)
        scene->buffering_indicator = ui_video_play_affordance_rectangle(preview, {});
#if defined(MAICORD_TOUCH_SHELL)
    // A finger's player keeps the centre button while it plays: Pause, shown with the controls (ui_video_scene_hit).
    if ((!playback.playing || controls.touch) && playback.can_play && !playback.error && !playback.buffering) {
#else
    if (!playback.playing && playback.can_play && !playback.error && !playback.buffering) {
#endif
        scene->center_play = ui_video_play_affordance_rectangle(preview, {});
        if (ui_rect_usable(ui_rect_overlap(scene->center_play, bounds))) reset_value(&scene->center_play);
    }
    u32 label_cursor = 0;
    for (u32 i = 0; i < kUiVideoControlCount; ++i) {
        const auto label = ui_video_controls_label(projected_controls, projected_controls.controls[i].id);
        if (label.bytes > 128 || label.bytes > sizeof(scene->labels) - label_cursor) {
            reset_value(scene);
            return false;
        }
        if (label.bytes) copy_bytes(scene->labels + label_cursor, label.data, label.bytes);
        scene->label_offsets[i] = static_cast<u16>(label_cursor); label_cursor += label.bytes;
        scene->label_bytes[i] = label.bytes;
        reset_value(&scene->projection.controls[i].label);
    }
    if (same_source && eligible(*scene, old_focus)) {
        scene->focus = old_focus;
        scene->keyboard_focus = keyboard_focus;
    }
    if (preserve_hover && eligible(*scene, old_hover)) scene->hover = old_hover;
    if (preserve_capture && eligible(*scene, old_capture)) {
        scene->capture = old_capture;
        scene->capture_value = old_capture_value;
        scene->capture_value_valid = old_capture_value_valid;
    }
    restore_controls_presentation(*scene, previous_presentation, same_source, geometry_same);
    update_hover_time(*scene);
    scene->text_revision = text_revision(*scene, theme);
    return true;
}
UiRect ui_video_play_affordance_rectangle(const UiRect& preview,
                                          const UiVideoPlayAffordanceStyle& style) noexcept {
    if (!ui_rect_usable(preview)) return {};
    const float size =
        minimum(style.target, minimum(ui_rect_width(preview), ui_rect_height(preview)) - 2 * style.inset);
    if (size < style.minimum_target) return {};
    const float x = (preview.left + preview.right - size) * .5f,
                y = (preview.top + preview.bottom - size) * .5f;
    return {x, y, x + size, y + size};
}
bool ui_video_play_affordance_paint(const UiRect& preview, const UiRect& clip, const UiVideoPlayAffordanceStyle& style,
                                    const Theme& theme, PaintStream* paint) noexcept {
    if (!ui_rect_usable(preview) || !ui_rect_valid_or_empty(clip)) return false;
    const UiRect button = ui_video_play_affordance_rectangle(preview, style),
                 visible = ui_rect_overlap(preview, clip);
    if (!ui_rect_usable(button) || !ui_rect_usable(visible) || !ui_rect_usable(ui_rect_overlap(button, visible)))
        return true;
    UiPaint p{paint, theme};
    if (!p.clip(visible)) return false;
    Color background = theme.tokens.overlay.media;
    background.alpha = style.opacity;
    return p.rounded(button, background, style.radius)
        .use<symbol>(button, UiVideoControl::play_pause, UiVideoPlaybackState{}, kUiMediaControlTarget,
                     kDefaultTheme.text_primary, false, 0.f)
        .end();
}
namespace {
// The embed pill's sizes follow the client's pill (48 high, 12 inside padding, 24 icons, 2 + 4 around the second
// icon).
struct EmbedActionsStyle {
    float height{48}, padding{12}, icon{24}, gap{6}, inset{8};
    float opacity{kUiMediaSurfaceOpacity}, icon_opacity{.6f};
};
} // namespace
UiVideoEmbedActions ui_video_embed_actions(const UiRect& preview) noexcept {
    constexpr EmbedActionsStyle style{};
    if (!ui_rect_usable(preview)) return {};
    const float width = 2 * style.padding + 2 * style.icon + style.gap;
    if (width > ui_rect_width(preview) - 2 * style.inset || style.height > ui_rect_height(preview) - 2 * style.inset)
        return {};
    const float left = (preview.left + preview.right - width) * .5f,
                top = (preview.top + preview.bottom - style.height) * .5f,
                icon_top = top + (style.height - style.icon) * .5f;
    UiVideoEmbedActions actions{};
    actions.pill = {left, top, left + width, top + style.height};
    actions.play = {left + style.padding, icon_top, left + style.padding + style.icon, icon_top + style.icon};
    actions.open = {actions.play.right + style.gap, icon_top, actions.play.right + style.gap + style.icon,
                    icon_top + style.icon};
    return actions;
}
bool ui_video_embed_actions_paint(UiRect preview, UiRect clip, const Theme& theme, PaintStream* paint) noexcept {
    constexpr EmbedActionsStyle style{};
    if (!ui_rect_usable(preview) || !ui_rect_valid_or_empty(clip)) return false;
    const UiVideoEmbedActions actions = ui_video_embed_actions(preview);
    const UiRect visible = ui_rect_overlap(preview, clip);
    if (!ui_rect_usable(actions.pill) || !ui_rect_usable(visible) ||
        !ui_rect_usable(ui_rect_overlap(actions.pill, visible)))
        return true;
    UiPaint p{paint, theme};
    if (!p.clip(visible)) return false;
    // The media scrim's black at the pill's own opacity; the controls rest at
    // the client's idle icon opacity.
    Color background = theme.tokens.overlay.media;
    background.alpha = style.opacity;
    const Color icon = ui_theme_color_alpha(kDefaultTheme.text_primary, style.icon_opacity);
    return p.rounded(actions.pill, background, style.height * .5f)
        .use<symbol>(actions.play, UiVideoControl::play_pause, UiVideoPlaybackState{}, style.icon, icon, false, 0.f)
        .icon(UiIcon::external_link, actions.open, icon)
        .end();
}
bool ui_video_scene_covers_preview(const UiVideoScene& scene, const UiRect& preview) noexcept {
    const auto bounds = scene.projection.bounds;
    return scene.active && ui_rect_usable(preview) && ui_rect_usable(bounds) && ui_rect_covers(preview, bounds) &&
           ui_rect_usable(ui_rect_overlap(scene.clip, preview));
}
bool ui_video_scene_project_play_only(UiVideoScene* scene, const UiVideoPlaybackState& playback,
                                      UiRect preview, UiRect clip, const UiVideoControlsStyle& controls,
                                      const UiVideoSceneStyle& style,
                                      const UiVideoPlayAffordanceStyle& affordance,
                                      const Theme& theme) noexcept {
    const UiRect button = ui_video_play_affordance_rectangle(preview, affordance),
                 visible = ui_rect_overlap(preview, clip);
    UiVideoControlsProjection validated;
    const float height = ui_video_controls_height(controls, controls.minimum_width, playback.collection_count != 0);
    if (!ui_rect_usable(clip) || !ui_rect_usable(button) || !ui_rect_usable(ui_rect_overlap(button, visible)) ||
        !ui_video_controls_project(playback, {0, 0, controls.minimum_width, height}, controls, theme,
                                   &validated)) {
        reset_value(scene);
        return false;
    }
    const bool same_source = scene->active && scene->play_only && same_playback_source(*scene, playback);
    const bool same_geometry = same_source && ui_rect_equal(scene->projection.bounds, button) &&
                               ui_rect_equal(scene->clip, visible);
    const auto focus = scene->focus, hover = scene->hover, capture = scene->capture;
    const auto previous_presentation = controls_presentation_state(*scene);
    const bool keyboard_focus = scene->keyboard_focus;
    const auto descriptor = validated.controls[0];
    const auto label =
        playback.error ? controls.error : ui_video_controls_label(validated, UiVideoControl::play_pause);
    if (label.bytes > 128) {
        reset_value(scene);
        return false;
    }
    reset_value(scene);
    scene->active = true;
    scene->play_only = true;
    scene->play_opacity = affordance.opacity;
    scene->clip = visible;
    scene->style = style;
    scene->preview = preview;
    scene->center_play = button;
    if (playback.buffering && !playback.error) scene->buffering_indicator = button;
    scene->style.radius = affordance.radius;
    scene->style.focus_width = affordance.stroke;
    scene->projection.playback = playback;
    scene->projection.bounds = button;
    scene->projection.controls[0] = descriptor;
    scene->projection.controls[0].bounds = button;
    reset_value(&scene->projection.controls[0].label);
    scene->label_bytes[0] = label.bytes;
    copy_bytes(scene->labels, label.data, label.bytes);
    if (same_source && eligible(*scene, focus)) {
        scene->focus = focus;
        scene->keyboard_focus = keyboard_focus;
    }
    if (same_geometry && eligible(*scene, hover)) scene->hover = hover;
    if (same_geometry && eligible(*scene, capture)) scene->capture = capture;
    restore_controls_presentation(*scene, previous_presentation, same_source, same_geometry);
    scene->text_revision = text_revision(*scene, theme);
    return true;
}
Utf8View ui_video_scene_label(const UiVideoScene& scene, UiVideoControl id) noexcept {
    for (u32 i = 0; i < kUiVideoControlCount; ++i)
        if (scene.projection.controls[i].id == id)
            return {scene.labels + scene.label_offsets[i], scene.label_bytes[i]};
    return {};
}
UiVideoControl ui_video_scene_hit(const UiVideoScene& scene, UiPoint point) noexcept {
    if (!scene.active || !ui_rect_hit(scene.clip, point)) return UiVideoControl::none;
    if (eligible(scene, UiVideoControl::play_pause) && ui_rect_hit(scene.center_play, point)) {
        if (!scene.projection.playback.playing || scene.projection.playback.error ||
            controls_requested(scene))
            return UiVideoControl::play_pause;
    }
    if (!controls_requested(scene)) return UiVideoControl::none;
    return ui_video_controls_hit(scene.projection, point);
}
bool ui_video_scene_hover(UiVideoScene* scene, UiPoint point) noexcept {
    const bool previous_preview = scene->preview_hovered;
    const auto previous_control = scene->hover;
    scene->preview_hovered = scene->active && ui_rect_hit(ui_rect_overlap(scene->preview, scene->clip), point);
    scene->hover = ui_video_scene_hit(*scene, point);
    if (scene->hover == UiVideoControl::seek || scene->capture == UiVideoControl::seek || scene->hover == UiVideoControl::track || scene->capture == UiVideoControl::track)
        scene->hover_x = point.x;
    update_hover_time(*scene);
    settle_immediate_controls(*scene);
    return previous_preview != scene->preview_hovered || previous_control != scene->hover;
}
void ui_video_scene_titles(UiVideoScene* scene, Utf8View current, u16 track, Utf8View hovered) noexcept {
    if (!scene->active) return;
    scene->track_title_bytes = static_cast<u16>(utf8_copy_truncated(scene->track_title, sizeof(scene->track_title), current));
    if (track && track == scene->hover_track && hovered.bytes) {
        scene->hover_time_bytes = track_label(scene->hover_time, track);
        copy_bytes(scene->hover_time + scene->hover_time_bytes, " - ", 3); scene->hover_time_bytes += 3;
        scene->hover_time_bytes += utf8_copy_truncated(scene->hover_time + scene->hover_time_bytes, sizeof(scene->hover_time) - scene->hover_time_bytes, hovered);
    }
}
bool ui_video_scene_focus(UiVideoScene* scene, UiVideoControl id, bool keyboard) noexcept {
    const auto* control = descriptor(*scene, id);
    if (!eligible(*scene, id) && !(keyboard && control && keyboard_volume(*scene, *control))) return false;
    scene->focus = id;
    scene->keyboard_focus = keyboard;
    settle_immediate_controls(*scene);
    return true;
}
void ui_video_scene_blur(UiVideoScene* scene) noexcept {
    scene->focus = UiVideoControl::none;
    scene->keyboard_focus = false;
    ui_video_scene_pointer(scene, UiVideoPointerEvent::cancel, {});
}
UiVideoSceneResult ui_video_scene_pointer(UiVideoScene* scene, UiVideoPointerEvent event,
                                          UiPoint point) noexcept {
    UiVideoSceneResult result{};
    if (event == UiVideoPointerEvent::leave || event == UiVideoPointerEvent::cancel) {
        if (event == UiVideoPointerEvent::cancel) {
            result.handled = result.release_capture = scene->capture != UiVideoControl::none;
            scene->capture = UiVideoControl::none;
        }
        scene->preview_hovered = false;
        scene->hover = UiVideoControl::none;
        update_hover_time(*scene);
        settle_immediate_controls(*scene);
        return result;
    }
    if (!scene->active) return result;
    // Hover leaves the hit under the point in scene->hover.
    ui_video_scene_hover(scene, point);
    const auto hit = scene->hover;
    if (event == UiVideoPointerEvent::down) {
        if (scene->capture != UiVideoControl::none) return result;
        if (hit == UiVideoControl::none) {
            // The shown bar's inert parts (a disabled speaker on a silent
            // video, the gaps between controls) are not the picture: a press
            // there must not fall through and toggle playback.
            result.handled =
                controls_requested(*scene) && ui_rect_hit(ui_rect_overlap(scene->projection.bounds, scene->clip), point);
            return result;
        }
        scene->capture = hit;
        scene->capture_value_valid = false;
        ui_video_scene_focus(scene, hit, false);
        result.handled = result.request_capture = true;
        if (descriptor(*scene, hit)->kind == UiVideoControlKind::range) {
            result.action_requested = range_request(*scene, hit, point, &result.action);
            if (hit == UiVideoControl::track) result.action_requested = false;
        }
    } else if (scene->capture != UiVideoControl::none) {
        result.handled = true;
        const auto captured = scene->capture;
        const auto* control = descriptor(*scene, captured);
        if (control->kind == UiVideoControlKind::range) {
            if (captured == UiVideoControl::track && event == UiVideoPointerEvent::up) scene->capture_value_valid = false;
            result.action_requested = range_request(*scene, captured, point, &result.action);
            if (captured == UiVideoControl::track && event != UiVideoPointerEvent::up) result.action_requested = false;
        }
        if (event == UiVideoPointerEvent::up) {
            if (control->kind == UiVideoControlKind::button && hit == captured)
                result.action_requested =
                    ui_video_controls_pointer_action(scene->projection,
                                                     {(control->bounds.left + control->bounds.right) * .5f,
                                                      (control->bounds.top + control->bounds.bottom) * .5f},
                                                     &result.action);
            scene->capture = UiVideoControl::none;
            result.release_capture = true;
        }
    } else result.handled = hit != UiVideoControl::none;
    settle_immediate_controls(*scene);
    return result;
}
UiVideoSceneResult ui_video_scene_player_key(UiVideoScene* scene, UiVideoPlayerKey key, u32 percent,
                                             u64 now_ms) noexcept {
    UiVideoSceneResult result{};
    if (!scene->active) return result;
    ui_video_scene_activity(scene, now_ms);
    result.action_requested = ui_video_controls_player_key(scene->projection, key, percent, &result.action);
    if (result.action_requested && result.action.control == scene->capture)
        scene->capture_value_valid = false;
    result.handled = true;
    return result;
}
UiVideoSceneResult ui_video_scene_key(UiVideoScene* scene, UiVideoKey key) noexcept {

    UiVideoSceneResult result{};
    if (!scene->active) return result;
    // Descriptor navigation is filtered through the scene's visible clip.
    auto projection = scene->projection;
    for (auto& control : projection.controls)
        if (!eligible(*scene, control.id) && !keyboard_volume(*scene, control)) control.enabled = false;
    result.handled = ui_video_controls_key(projection, key, &scene->focus, &result.action);
    if (result.handled) scene->keyboard_focus = true;
    settle_immediate_controls(*scene);
    result.action_requested = result.handled && result.action.control != UiVideoControl::none;
    if (result.action_requested && result.action.control == scene->capture)
        scene->capture_value_valid = false;
    return result;
}
u64 ui_video_scene_paint_revision(const UiVideoScene& scene) noexcept {
    u64 hash = hash64_mix(kHash64Seed, scene.active);
    if (!scene.active) return hash;
    hash = hash64_mix(hash, scene.text_revision);
    hash = hash64_mix(hash, scene.play_only);
    hash = hash64_mix(hash, __builtin_bit_cast(u32, scene.play_opacity));
    hash = hash64_words(hash, &scene.style, sizeof(scene.style));
    // preview, center_play and buffering_indicator are adjacent members.
    hash = hash64_words(hash, &scene.preview, 3 * sizeof(UiRect));
    hash = hash64_mix(hash, scene.spinner_phase);
    hash = hash64_mix(hash, static_cast<u8>(scene.focus));
    hash = hash64_mix(hash, static_cast<u8>(scene.hover));
    hash = hash64_mix(hash, static_cast<u8>(scene.capture));
    if (scene.capture == UiVideoControl::track) hash = hash64_mix(hash, scene.capture_value_valid ? scene.capture_value : 0);
    hash = hash64_mix(hash, scene.keyboard_focus);
    hash = hash64_mix(hash, scene.preview_hovered);
    hash = hash64_mix(hash, scene.idle);
    if (scene.hover_time_bytes) hash = hash64_mix(hash, __builtin_bit_cast(u32, scene.hover_x));
    hash = hash64_mix(hash, __builtin_bit_cast(u32, scene.controls_transition.value));
    hash = hash64_mix(hash, scene.projection.playback.playing);
    hash = hash64_mix(hash, scene.projection.playback.muted);
    hash = hash64_mix(hash, scene.projection.playback.has_audio);
    hash = hash64_mix(hash, scene.projection.playback.expanded);
    hash = hash64_mix(hash, scene.projection.playback.buffered_count);
    // buffered_begin and buffered_end are adjacent members.
    hash = hash64_words(hash, scene.projection.playback.buffered_begin,
                        sizeof(scene.projection.playback.buffered_begin) * 2);
    for (const auto& control : scene.projection.controls) {
        hash = hash64_mix(hash, control.value);
        hash = hash64_mix(hash, control.maximum);
        hash = hash64_mix(hash, control.enabled);
    }
    hash = hash64_words(hash, scene.hover_time, scene.hover_time_bytes);
    return hash64_words(hash, scene.track_title, scene.track_title_bytes);
}
u64 ui_video_scene_text_paint_revision(const UiVideoScene& scene) noexcept {
    u64 hash = hash64_mix(scene.text_revision, __builtin_bit_cast(u32, scene.controls_transition.value));
    if (scene.hover_time_bytes)
        hash = hash64_mix(hash64_words(hash, scene.hover_time, scene.hover_time_bytes),
                          __builtin_bit_cast(u32, scene.hover_x));
    return hash64_words(hash, scene.track_title, scene.track_title_bytes);
}
float ui_video_scene_chrome_opacity(const UiVideoScene& scene) noexcept {
    return scene.active && !scene.play_only && scene.preview_hovered ? scene.controls_transition.value : 1.0f;
}
UiRect ui_video_scene_hover_bubble(const UiVideoScene& scene) noexcept {
    if (!scene.active || !scene.hover_time_bytes) return {};
    constexpr float padding = 8, height = 20, gap = 4;
    const UiRect bounds = ui_rect_overlap(scene.preview, scene.clip);
    const float width = minimum(ui_rect_width(bounds), scene.hover_time_bytes * scene.text_advance + 2 * padding);
    const float left = maximum(bounds.left, minimum(bounds.right - width, scene.hover_x - width * .5f));
    const float bottom = scene.projection.bounds.top - gap;
    return {left, bottom - height, left + width, bottom};
}
u64 ui_video_scene_next_wake(const UiVideoScene& scene, u64 now_ms, bool reduced_motion) noexcept {
    if (!scene.active) return 0;
    // Idleness changes visibility, not motion, so it also wakes reduced motion.
    u64 wake = 0;
    if (!scene.idle && scene.activity_ms && idle_countdown(scene) &&
        ui_rect_usable(ui_rect_overlap(scene.projection.bounds, scene.clip))) {
        const u64 deadline = scene.activity_ms + scene.style.idle_ms;
        wake = deadline > now_ms ? deadline : now_ms + 1;
    }
    if (scene.hover_track && scene.track_hover_since_ms && !scene.track_hover_requested) {
        const u64 due = scene.track_hover_since_ms + 150;
        wake = earliest_deadline(wake, maximum(due, now_ms + 1));
    }
    if (reduced_motion) return wake;
    const u64 spinner =
        ui_spinner_next_wake(now_ms, ui_rect_usable(ui_rect_overlap(scene.buffering_indicator, scene.clip)), false);
    const u64 transition = ui_rect_usable(ui_rect_overlap(scene.projection.bounds, scene.clip))
                               ? ui_motion_transition_next_wake(scene.controls_transition, kControlsScope, false)
                               : 0;
    return earliest_deadline(earliest_deadline(wake, spinner), transition);
}
bool ui_video_scene_activity(UiVideoScene* scene, u64 now_ms) noexcept {
    if (!scene->active || !now_ms) return false;
    const bool was_idle = scene->idle;
    scene->activity_ms = now_ms;
    scene->idle = false;
    settle_immediate_controls(*scene);
    return was_idle;
}
#if defined(MAICORD_TOUCH_SHELL)
void ui_video_scene_touch_hover(UiVideoScene* scene) noexcept {
    if (!scene->active) return;
    scene->preview_hovered = true;
    if (scene->capture == UiVideoControl::none) scene->hover = UiVideoControl::none;
    update_hover_time(*scene);
    settle_immediate_controls(*scene);
}
bool ui_video_scene_tap(UiVideoScene* scene, UiPoint point, u64 now_ms) noexcept {
    if (!scene->active || !now_ms || !ui_rect_hit(ui_rect_overlap(scene->preview, scene->clip), point))
        return false;
    const bool shown = controls_requested(*scene);
    if (shown && (ui_video_scene_hit(*scene, point) != UiVideoControl::none ||
                  ui_rect_hit(ui_rect_overlap(scene->projection.bounds, scene->clip), point)))
        return false;
    scene->preview_hovered = true;
    // Shown controls of a playing player hide at once: the idle countdown has run out.
    scene->idle = shown && idle_countdown(*scene);
    scene->activity_ms = scene->idle ? now_ms - minimum<u64>(now_ms, scene->style.idle_ms) : now_ms;
    settle_immediate_controls(*scene);
    return true;
}
void ui_video_touch_styles(UiVideoControlsStyle* controls, UiVideoSceneStyle* scene) noexcept {
    controls->touch = true;
    controls->target = controls->range_height = 48;
    controls->padding = 4;
    // Play, the time, the shortest seek range, Mute and Full screen in one row.
    controls->minimum_width = 2 * controls->padding + 3 * controls->target + 3 * controls->gap + controls->time_width +
                              controls->range_height;
    controls->expand = utf8_literal("Full screen");
    controls->collapse = utf8_literal("Exit full screen");
    scene->track_height = 4;
    scene->thumb_size = 14;
}
#endif
bool ui_video_scene_tick(UiVideoScene* scene, u64 now_ms, bool reduced_motion) noexcept {
    if (!scene->active) return false;
    if (scene->hover_track && !scene->track_hover_since_ms) scene->track_hover_since_ms = now_ms ? now_ms : 1;
    if (!scene->activity_ms) scene->activity_ms = now_ms ? now_ms : 1;
    const bool idle = idle_countdown(*scene) && now_ms >= scene->activity_ms &&
                      now_ms - scene->activity_ms >= scene->style.idle_ms;
    bool changed = idle != scene->idle;
    scene->idle = idle;
    settle_immediate_controls(*scene);
    auto& fade = scene->controls_transition;
    if (!fade.scope.owner) ui_motion_transition_reset(&fade, kControlsScope);
    changed = ui_motion_transition_tick(&fade, kControlsScope, controls_requested(*scene) ? 1.0f : 0.0f, now_ms,
                                        {scene->style.fade_ms, UiMotionCurve::linear},
                                        reduced_motion ||
                                            !ui_rect_usable(ui_rect_overlap(scene->projection.bounds, scene->clip))) ||
              changed;
    if (ui_rect_usable(ui_rect_overlap(scene->buffering_indicator, scene->clip))) {
        const u8 phase = ui_spinner_phase(now_ms, reduced_motion);
        changed = changed || scene->spinner_phase != phase;
        scene->spinner_phase = phase;
    }
    return changed;
}
bool ui_video_scene_paint(const UiVideoScene& scene, const Theme& theme, PaintStream* paint) noexcept {
    if (!scene.active) return true;
    UiPaint p{paint, theme};
    if (!p.clip(scene.clip)) return false;
    const float opacity =
        scene.play_only && (!scene.projection.playback.playing || scene.projection.playback.error ||
                            scene.projection.playback.buffering)
            ? 1.0f
            : scene.controls_transition.value;
    // Media chrome sits on video pixels: a black scrim with light glyphs in
    // every appearance; only the accent follows the active theme.
    const Theme& ink = kDefaultTheme;
    Color surface = theme.tokens.overlay.media;
    surface.alpha = scene.style.surface_opacity * opacity;
    const auto bar = scene.projection.bounds;
    if (scene.track_title_bytes)
        p.rounded({scene.preview.left, scene.preview.top, scene.preview.right,
                   scene.preview.top + kUiVideoControlBarHeight},
                  surface, scene.style.radius);
    if (!scene.play_only && opacity > 0) {
        const float lead = minimum(scene.style.scrim_lead, maximum(0.0f, bar.top - scene.preview.top));
        // The bar shares the preview's rounded bottom edge; its top stays square.
        const float radius = bar.bottom >= scene.preview.bottom - .5f ? scene.style.preview_radius : 0;
        if (lead > 0)
            p.use<paint_stream_push_gradient>(UiRect{bar.left, bar.top - lead, bar.right, bar.top}, Color{}, surface, 0.f);
        p.clip(bar).rounded({bar.left, bar.top - radius, bar.right, bar.bottom}, surface, radius).unclip();
    }
    for (const auto& control : scene.projection.controls) {
        if (!p || opacity == 0 || control.hidden || !ui_rect_usable(ui_rect_overlap(control.bounds, scene.clip)))
            continue;
        const bool engaged = scene.hover == control.id || scene.capture == control.id;
        if (control.kind == UiVideoControlKind::button) {
            if (scene.play_only && !ui_rect_usable(scene.buffering_indicator)) {
                Color fill = theme.base_lowest;
                fill.alpha = scene.play_opacity * opacity;
                p.rounded(control.bounds, fill, scene.style.radius);
            }
            if (p && !(scene.play_only && ui_rect_usable(scene.buffering_indicator))) {
                Color color = scene.play_only && scene.projection.playback.error ? theme.notification
                              : control.enabled                                  ? ink.text_primary
                                                                                 : ink.text_secondary;
                if (control.enabled && !engaged && !scene.play_only) color.alpha *= .82f;
                p.use<symbol>(control.bounds, control.id, scene.projection.playback,
                              scene.play_only ? kUiMediaControlTarget : scene.style.icon_extent,
                              ui_theme_color_alpha(color, opacity), scene.play_only && scene.projection.playback.error,
                              scene.capture == control.id && scene.hover == control.id ? 1.0f : 0.0f);
            }
        } else if (control.kind == UiVideoControlKind::range) {
            const float center_y = control.id == UiVideoControl::track ? (control.bounds.top + 3 * control.bounds.bottom) * .25f :
                (control.bounds.top + control.bounds.bottom) * .5f;
#if defined(MAICORD_TOUCH_SHELL)
            // A finger's thumb always shows, and grows while it drags.
            const bool touch = scene.projection.touch;
#else
            constexpr bool touch = false;
#endif
            const float knob = scene.style.thumb_size * (touch && engaged ? .75f : .5f);
            const auto track = range_track(control.bounds, scene.style, control.id == UiVideoControl::track);
            const float left = track.left, right = track.right;
            const u32 selected = control.id == UiVideoControl::track && scene.capture == control.id && scene.capture_value_valid
                ? static_cast<u32>(scene.capture_value - 1) : control.value;
            const float value = control.maximum ? static_cast<float>(selected) / control.maximum : 0;
            const float position = left + (right - left) * value;
            const float round = scene.style.track_height * .5f;
            if (control.id == UiVideoControl::volume) {
                VolumeTokens tokens(scene.style);
                tokens.color.brand = tokens.color.brand_hover = theme.tokens.emphasis.fill;
                const auto slider = volume_slider(tokens, control.bounds, control.value);
                const float inset = theme.scale.space_2;
                const UiRect pill{control.bounds.left, slider.grabber.top - inset, control.bounds.right,
                                  slider.grabber.bottom + inset};
                // The resting slider: its pill already marks hover, and a grown
                // grabber would leave the pill.
                const u32 first = paint->count;
                const float radius = ui_rect_height(pill) * .5f;
                p.rounded(pill, theme.tokens.overlay.dense, radius)
                    .use<ui_slider_paint>(tokens, slider, kVolumeSteps, kVolumeSteps, UiControlState{control.enabled});
                if (p && scene.keyboard_focus && scene.focus == control.id) {
                    const float gap = scene.style.focus_width;
                    p.rounded_border({pill.left - gap, pill.top - gap, pill.right + gap, pill.bottom + gap}, Color{},
                                     theme.tokens.border.focus, radius + gap, scene.style.focus_width);
                }
                for (u32 i = first; i < paint->count; ++i) {
                    paint->quads[i].fill.alpha *= opacity;
                    paint->quads[i].border.alpha *= opacity;
                }
                continue;
            }
            Color track_color = ink.text_primary;
            track_color.alpha *= scene.style.track_opacity * opacity;
            p.rounded(track, track_color, round);
            if (control.id == UiVideoControl::seek) {
                // Buffered ranges sit between the empty track and the played fill.
                const auto& playback = scene.projection.playback;
                const float scale = (right - left) / 10000.0f;
                for (u32 i = 0; p && i < minimum<u32>(playback.buffered_count, 4); ++i) {
                    const float from = left + scale * minimum(playback.buffered_begin[i], u16{10000});
                    const float to = left + scale * minimum(playback.buffered_end[i], u16{10000});
                    if (to > from)
                        p.rounded({from, track.top, to, track.bottom},
                                  ui_theme_color_alpha(ink.text_primary, .25f * opacity), round);
                }
            }
            if (p && control.id == UiVideoControl::seek && scene.hover == UiVideoControl::seek &&
                scene.capture == UiVideoControl::none && scene.hover_x > left) {
                // Hover preview: the would-be position, below the played fill.
                p.rounded({left, track.top, minimum(right, scene.hover_x), track.bottom},
                          ui_theme_color_alpha(ink.text_primary, .3f * opacity), round);
            }
            if (p && position > left)
                p.rounded({left, track.top, position, track.bottom},
                          ui_theme_color_alpha(control.enabled ? theme.tokens.emphasis.fill : ink.text_secondary, opacity), round);
            if (p && (engaged || touch || (scene.keyboard_focus && scene.focus == control.id)))
                p.rounded({position - knob, center_y - knob, position + knob, center_y + knob},
                          ui_theme_color_alpha(theme.tokens.emphasis.outline, opacity), knob);
            if (p && (control.id == UiVideoControl::seek && !scene.hover_track || control.id == UiVideoControl::track && scene.hover_track) && scene.hover_time_bytes)
                p.rounded(ui_video_scene_hover_bubble(scene), ui_theme_color_alpha(theme.tokens.overlay.dense, opacity),
                          theme.scale.radius_sm);
        } else if (control.id == UiVideoControl::status && ui_video_scene_label(scene, control.id).bytes) {
            p.rounded(control.bounds, surface, scene.style.radius);
        }
        if (p && scene.keyboard_focus && scene.focus == control.id && control.enabled)
            p.rounded_border(control.bounds, Color{}, ui_theme_color_alpha(theme.tokens.border.focus, opacity),
                             scene.style.radius, scene.style.focus_width);
    }
#if defined(MAICORD_TOUCH_SHELL)
    // A finger's centre button fades with the controls and shows Pause while the video plays.
    if (p && scene.projection.touch && ui_rect_usable(scene.center_play)) {
        Color background = theme.tokens.overlay.media;
        background.alpha = kUiMediaSurfaceOpacity * opacity;
        p.rounded(scene.center_play, background, ui_rect_width(scene.center_play) * .5f)
            .use<symbol>(scene.center_play, UiVideoControl::play_pause, scene.projection.playback,
                         kUiMediaControlTarget, ui_theme_color_alpha(ink.text_primary, opacity), false, 0.f);
    } else
#endif
    if (p && !scene.play_only && ui_rect_usable(scene.center_play) &&
        !ui_video_play_affordance_paint(scene.preview, scene.clip, {}, theme, paint))
        p.fail();
    if (p && ui_rect_usable(ui_rect_overlap(scene.buffering_indicator, scene.clip))) {
        const auto backdrop = scene.buffering_indicator;
        Color background = theme.base_lowest;
        background.alpha *= scene.style.surface_opacity;
        const float size = minimum(scene.style.spinner_extent,
                                   minimum(ui_rect_width(backdrop), ui_rect_height(backdrop)) * .6f);
        const float x = (backdrop.left + backdrop.right - size) * .5f;
        const float y = (backdrop.top + backdrop.bottom - size) * .5f;
        auto spinner = scene.style.spinner;
        spinner.stroke = minimum(spinner.stroke, size * .25f);
        p.rounded(backdrop, background, ui_rect_width(backdrop) * .5f)
            .use<ui_spinner_paint>(UiRect{x, y, x + size, y + size}, theme.text_primary, scene.spinner_phase, spinner);
    }
    return p.end();
}
bool ui_video_scene_text_output(const UiVideoScene& scene, const Theme& theme, UiTextOutput* out,
                                UiWidgetReference text_owner) noexcept {
    if (!scene.active) return true;
    if (!text_owner.manager) return false;
    UiTextPen<UiTextClip::label> text{out, *text_owner.manager, scene.clip};
    const auto owner = text_owner.handle;
    if (scene.track_title_bytes) {
        const UiRect title{scene.preview.left + 8, scene.preview.top, scene.preview.right - 8, scene.preview.top + kUiVideoControlBarHeight};
        Color color = kDefaultTheme.text_primary; color.alpha *= scene.controls_transition.value;
        // Clamped: a title strip scrolled out of the visible clip is an empty command, not an invalid one.
        text.in(ui_rect_intersection(title, scene.clip))(owner, {scene.track_title, scene.track_title_bytes}, title, color,
                                                         text_style_subtext);
    }
    if (const auto bubble = ui_video_scene_hover_bubble(scene); ui_rect_has_area(bubble)) {
        Color color = kDefaultTheme.text_primary;
        color.alpha *= scene.controls_transition.value;
        text.in(scene.clip)(owner, {scene.hover_time, scene.hover_time_bytes}, bubble, color, text_style_subtext,
                            ui_text_center);
    }
    for (const auto& control : scene.projection.controls) {
        const auto label = ui_video_scene_label(scene, control.id);
        const auto clip = ui_rect_overlap(control.bounds, scene.clip);
        if (control.hidden || !label.bytes || !ui_rect_usable(clip) ||
            control.kind == UiVideoControlKind::button)
            continue;
        Color color = control.enabled || control.kind == UiVideoControlKind::label
                          ? kDefaultTheme.text_primary
                          : kDefaultTheme.text_secondary;

        if (control.id == UiVideoControl::status)
            color = scene.projection.playback.error ? theme.notification : theme.text_secondary;
        color.alpha *= scene.controls_transition.value;
        auto label_bounds = control.bounds;
        if (control.id == UiVideoControl::track) label_bounds.bottom = (label_bounds.top + label_bounds.bottom) * .5f;
        text.in(ui_rect_intersection(label_bounds, clip))(owner, label, label_bounds, color, control.text_style,
                                                          control.id == UiVideoControl::track ? ui_text_center : 0);
    }
    return text.ok();
}
} // namespace maicord
