#pragma once
#include "maicord/ui/voice/video_controls.hpp"
#include "maicord/ui/core/paint.hpp"
#include "maicord/ui/widgets/spinner.hpp"
#include "maicord/ui/core/transition.hpp"
#include "maicord/ui/core/cursor.hpp"

namespace maicord {
inline constexpr u32 kUiVideoControlsFadeMs = 120;
// Pointer idleness after which a playing player's controls hide; expanded and
// fullscreen players use the shorter delay.
inline constexpr u32 kUiVideoControlsIdleMs = 3'000;
inline constexpr u32 kUiVideoControlsExpandedIdleMs = 1'000;
// Host metrics are independent of the control layout and theme colors. The radii are the default theme's
// control radius, which the host replaces with the active theme's.
struct UiVideoSceneStyle {
    float radius{kUiThemeMetricsDefault.control_radius}, track_height{6}, thumb_size{10}, focus_width{2};
    float inset{0}, icon_extent{kUiVideoControlIconExtent};
    // The bar sits on video, so it is a black scrim rather than a theme surface.
    float surface_opacity{.6f}, preview_radius{kUiThemeMetricsDefault.control_radius};
    float track_opacity{.3f};
    float spinner_extent{32}, scrim_lead{20};
    UiSpinnerStyle spinner{};
    u32 fade_ms{kUiVideoControlsFadeMs};
    u32 idle_ms{kUiVideoControlsIdleMs}; // Zero keeps hovered controls visible.
};
struct UiVideoPlayAffordanceStyle {
    float target{kUiMediaPlayTarget}, minimum_target{24}, inset{8}, radius{kUiMediaPlayTarget * .5f},
        stroke{2};
    float opacity{kUiMediaSurfaceOpacity};
};
struct UiVideoEmbedActions {
    UiRect pill{}, play{}, open{}; // empty when the preview is too small
};
struct UiVideoScene {
    UiVideoControlsProjection projection{};
    UiVideoSceneStyle style{};
    UiRect clip{};
    UiRect preview{}, center_play{}, buffering_indicator{};
    char labels[640]{};
    u16 label_offsets[kUiVideoControlCount]{};
    u32 label_bytes[kUiVideoControlCount]{};
    // Fingerprint of emitted text, geometry, text style and theme. Subsecond
    // playback ticks, hover, focus and range paint do not invalidate glyphs.
    u64 text_revision{};
    // Last requested range value in this gesture; observation ticks can lag it.
    // The host clears validity if its transport rejects the request.
    u64 capture_value{};
    UiVideoControl focus{}, hover{}, capture{};
    float play_opacity{1};
    UiMotionTransition controls_transition{};
    // Last host-reported pointer/key activity; zero arms on the next tick.
    u64 activity_ms{};
    float hover_x{};
    // Time under the pointer on the seek track ("m:ss"), shown above it while
    // hovered or dragged; text_advance sizes its bubble.
    char track_title[160]{};
    u16 track_title_bytes{}, hover_track{};
    // A stable ordinal arms one background metadata request after pointer dwell.
    u64 track_hover_since_ms{};
    bool track_hover_requested{};
    char hover_time[192]{};
    u32 hover_time_bytes{};
    float text_advance{6.25f};
    u8 spinner_phase{};
    bool active{}, keyboard_focus{}, play_only{};
    bool preview_hovered{}, idle{};
    bool capture_value_valid{};
};
enum class UiVideoPointerEvent : u8 { down, move, up, leave, cancel };
struct UiVideoSceneResult {
    UiVideoAction action{};
    bool handled{}, request_capture{}, release_capture{}, action_requested{};
};
// Lay out a bottom control bar inside the supplied preview. Widths below the descriptor
// minimum are refused; the host can provide a separate small play overlay.
// Invalid layout deactivates the scene and clears interaction. The host
// must release OS capture after a relayout that clears scene.capture.
// State or layout identity changes cancel capture; elapsed ticks alone do not.
bool ui_video_scene_project(UiVideoScene*, const UiVideoPlaybackState&, UiRect preview, UiRect clip,
                            const UiVideoControlsStyle&, const UiVideoSceneStyle&, const Theme&) noexcept;
// Small/short selected previews keep a play/pause button;
// seeking and audio controls remain available only in the full layout.
bool ui_video_scene_project_play_only(UiVideoScene*, const UiVideoPlaybackState&, UiRect preview,
                                      UiRect clip, const UiVideoControlsStyle&, const UiVideoSceneStyle&,
                                      const UiVideoPlayAffordanceStyle&, const Theme&) noexcept;
UiRect ui_video_play_affordance_rectangle(const UiRect& preview, const UiVideoPlayAffordanceStyle&) noexcept;
bool ui_video_play_affordance_paint(const UiRect& preview, const UiRect& clip, const UiVideoPlayAffordanceStyle&,
                                    const Theme&, PaintStream*) noexcept;
// The play and open-in-browser pill of a provider video embed with a page: a
// capsule over the poster holding a play control and a control that opens the
// page, with the client's sizes.
UiVideoEmbedActions ui_video_embed_actions(const UiRect& preview) noexcept;
bool ui_video_embed_actions_paint(UiRect preview, UiRect clip, const Theme&, PaintStream*) noexcept;
bool ui_video_scene_covers_preview(const UiVideoScene&, const UiRect& preview) noexcept;
// No internal pointers: labels and time remain valid on a copied scene.
Utf8View ui_video_scene_label(const UiVideoScene&, UiVideoControl) noexcept;
UiVideoControl ui_video_scene_hit(const UiVideoScene&, UiPoint) noexcept;
// Observation only: never dispatches an action or changes capture.
bool ui_video_scene_hover(UiVideoScene*, UiPoint) noexcept;
// Copies bounded UTF-8 titles; hover metadata is accepted only for its exact ordinal.
void ui_video_scene_titles(UiVideoScene*, Utf8View current, u16 hover_track, Utf8View hovered) noexcept;
bool ui_video_scene_focus(UiVideoScene*, UiVideoControl, bool keyboard) noexcept;
void ui_video_scene_blur(UiVideoScene*) noexcept;
UiVideoSceneResult ui_video_scene_pointer(UiVideoScene*, UiVideoPointerEvent, UiPoint) noexcept;
UiVideoSceneResult ui_video_scene_key(UiVideoScene*, UiVideoKey) noexcept;
// Player shortcuts reveal the controls like pointer activity does.
UiVideoSceneResult ui_video_scene_player_key(UiVideoScene*, UiVideoPlayerKey, u32 percent, u64 now_ms) noexcept;
// Actual pointer movement or key input restarts the idle countdown.
bool ui_video_scene_activity(UiVideoScene*, u64 now_ms) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// A finger's player, as Discord's mobile player: 48 DIP targets (the seek range's too, so a thumb drags it), a seek
// track with its thumb always shown, no volume slider, and a full screen button that stays. With controls shown, a
// playing player's centre button is Pause.
void ui_video_touch_styles(UiVideoControlsStyle* controls, UiVideoSceneStyle* scene) noexcept;
// A touch screen has no pointer to hover (the host calls this in place of ui_video_scene_hover): the player counts as
// under the finger, so its controls show until playback idles them, and no control shows a hover.
void ui_video_scene_touch_hover(UiVideoScene*) noexcept;
// A finger's tap at `point`, as Discord's mobile viewer takes it: on the picture while the controls are hidden (or on
// where they would show) it shows them, on the picture beside shown controls it hides them as idleness would (a
// paused player keeps them). False, with nothing changed, when the tap misses the picture or lands on the shown
// controls, which then take it as a pointer's press.
bool ui_video_scene_tap(UiVideoScene*, UiPoint point, u64 now_ms) noexcept;
#endif
// Paint-cache fingerprint; interaction updates are independent of
// text_revision and retained glyph text.
u64 ui_video_scene_paint_revision(const UiVideoScene&) noexcept;
// Emitted glyph alpha varies independently from semantic/layout identity.
u64 ui_video_scene_text_paint_revision(const UiVideoScene&) noexcept;
// Changes paint only; steady buffering never rebuilds glyph text.
bool ui_video_scene_tick(UiVideoScene*, u64 now_ms, bool reduced_motion) noexcept;
u64 ui_video_scene_next_wake(const UiVideoScene&, u64 now_ms, bool reduced_motion) noexcept;
bool ui_video_scene_paint(const UiVideoScene&, const Theme&, PaintStream*) noexcept;
// The seek bubble above the track; empty without a hover time.
UiRect ui_video_scene_hover_bubble(const UiVideoScene&) noexcept;
// Opacity for chrome around the player (the media viewer's toolbar): it fades
// with the controls while the pointer rests on the picture, else stays shown.
float ui_video_scene_chrome_opacity(const UiVideoScene&) noexcept;
// The host supplies a live, generation-checked handle. Keeping it outside the
// scene keeps the scene safe to copy and preserves the shared text ownership contract.
bool ui_video_scene_text_output(const UiVideoScene&, const Theme&, UiTextOutput*,
                                UiWidgetReference text_owner) noexcept;
inline UiCursor ui_video_scene_cursor(const UiVideoScene& scene, UiPoint point) noexcept {
    if (!scene.active) return UiCursor::arrow;
    if (scene.capture != UiVideoControl::none) return UiCursor::hand;
    const auto id = ui_video_scene_hit(scene, point);
    if (id == UiVideoControl::none) return UiCursor::arrow;
    for (const auto& descriptor : scene.projection.controls)
        if (descriptor.id == id) return ui_action_cursor(descriptor.kind != UiVideoControlKind::label);
    return UiCursor::hand;
}
} // namespace maicord
