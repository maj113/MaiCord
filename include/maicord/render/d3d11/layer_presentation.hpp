#pragma once

#include "maicord/core/base.hpp"

namespace maicord {

struct D3D11Renderer;
struct UiRect;
struct PaintQuad;

enum class RendererLayerSurface : u8 {
    gallery,
    popup,
    settings_choice,
    theme_editor,
    profile,
    forum_form,
    count
};

// A draw-time parameter: changes damage the surface without changing its
// borrowed scene, retained geometry, shaped text or uploaded instances.
// Invalid normalized values fall back to identity. Returns whether it changed.
bool renderer_set_layer_opacity(D3D11Renderer*, RendererLayerSurface, float) noexcept;
// A surface's entrance/exit pose: uniform scale in (0, 1] about a DIP origin, then a shift of at most
// kRendererMaximumLayerShift DIPs on each axis. Invalid values fall back to identity. Returns whether it changed.
inline constexpr float kRendererMaximumLayerShift = 64;
bool renderer_set_layer_transform(D3D11Renderer*, RendererLayerSurface, float scale, float origin_x, float origin_y,
                                  float shift_x, float shift_y) noexcept;
// The touch shell's stack groups (ui/shell/touch_stack.hpp; MAICORD_TOUCH_SHELL): the shell's own batches (every
// surface below the media picker; the popup layer's inbox with the upper page) draw twice, as the lower page shifted
// by under_shift DIPs left of `split` and as the upper page shifted by over_shift right of it, with a black scrim at
// opacity `scrim` over the lower page between them. Over the settings scene the same holds for its pages; with
// `backdrop` the lower page is instead the frozen shell (the settings backdrop) shifted by under_shift. Shifts are
// unbounded; all zero is the single draw of rest. Left of `fixed` (Home beside the pages; at most `split`) the batches
// draw once more, unshifted, and neither page draws there. Invalid values fall back to zeros. Damages the whole
// viewport when it changes; returns whether it changed.
bool renderer_set_stack_pose(D3D11Renderer*, float under_shift, float over_shift, float split, float scrim,
                             bool backdrop = false, float fixed = 0) noexcept;
// Discord's modal and slide on top of the stack pose (touch_stack.hpp UiTouchStackPose; MAICORD_TOUCH_SHELL): with
// `overlap` the lower page spans the whole screen under the upper one, which stands `rise` (of the screen's height)
// below its place, the lower page at `under_alpha` and the upper one at `over_alpha` over the sheet colour. `ghost`
// (1 the lower page, 2 the upper) draws as a copy of the screen at rest, taken in the first frame of `serial` before
// the transition draws: one textured quad a frame instead of the page's batches. All zero (with alphas 1) is the plain
// pose. Damages the whole viewport when it changes; returns whether it did.
bool renderer_set_stack_layers(D3D11Renderer*, bool overlap, float rise, float under_alpha, float over_alpha, u8 ghost,
                               u32 serial) noexcept;
// The touch shell's stretch overscroll (touch_scroll_stretch; MAICORD_TOUCH_SHELL): the scrolling content of the list
// at `viewport` (stretch_pose.hpp) stretches along y from its pulled `edge` (DIPs) as Android 12's does, at overscroll
// `scale` - 1, uploaded again while it changes; 1 is rest, invalid values too. Damages the whole viewport when it
// changes; returns whether it did.
bool renderer_set_stretch(D3D11Renderer*, const UiRect& viewport, float edge, float scale) noexcept;
// A message row swiped to reply (touch.hpp's UiSwipeReply; MAICORD_TOUCH_SHELL): the timeline's content centred inside
// `band` (DIPs) moves along x by `shift`, uploaded again while it changes; 0 is rest. A leftward shift shows the reply
// icon in the gap at the band's right end, fading in over the reply's threshold. Damages the whole viewport when it
// changes; returns whether it did.
bool renderer_set_row_shift(D3D11Renderer*, const UiRect& band, float shift) noexcept;
// A pressed element's feedback (MAICORD_TOUCH_SHELL): what draws centred in `pressed` (DIPs) shrinks to `scale` of its
// size toward that rectangle's centre, on screen only (layout and hits stay), uploaded again while it changes; 1 is
// rest, invalid values too. Any pressable element may use it, one at a time. Damages the whole viewport when it
// changes; returns whether it did.
bool renderer_set_press_scale(D3D11Renderer*, const UiRect& pressed, float scale) noexcept;
// The expression keyboard's grid scrolled since it was laid out (ui_media_picker_scene_scroll_pose;
// MAICORD_TOUCH_SHELL): its glyphs and paint clipped to `band` and its cells' media move up by `scroll` DIPs and show
// inside `window`, uploaded again while it changes (no layout, no text); 0 is rest. Damages the window alone; returns
// whether it changed.
bool renderer_set_grid_scroll(D3D11Renderer*, const UiRect& band, const UiRect& window, float scroll) noexcept;
// A bottom sheet's pose (touch.hpp's UiTouchSheet; MAICORD_TOUCH_SHELL): `surface` (the popup scene's menu, the gallery
// layer of the expression picker, or a popout's layer: see renderer_set_sheet_card) draws `shift` DIPs lower,
// unbounded, over a black scrim at opacity `scrim` that covers everything under it; 0 and 0 are rest, invalid values
// too. Damages the whole viewport when it changes, or only the picker's panel where it was and is when the gallery's
// pose moves under no scrim; returns whether it did.
bool renderer_set_sheet_pose(D3D11Renderer*, RendererLayerSurface surface, float shift, float scrim) noexcept;
// The chat page riding on the expression keyboard as it moves (MAICORD_TOUCH_SHELL), instead of a layout each frame:
// in `column` (the page under its header, DIPs) what lies from `rider_top` down (the composer) draws `lift` DIPs
// higher than laid out, and the message list above it too when `list` (a list that keeps its bottom); the rest of
// the screen draws as laid out. 0 is rest, invalid values too. Damages the column alone, at each call while it is
// posed.
void renderer_set_lift_pose(D3D11Renderer*, const UiRect& column, float rider_top, float lift, bool list) noexcept;
// A popout shown as a bottom sheet (touch.hpp's touch_popout_sheet; MAICORD_TOUCH_SHELL): the sheet's surface (the
// profile layer, or the popup layer's cards, not its menu) draws (dx, dy) DIPs from its laid-out place, plus the
// sheet's shift, over `container` (the sheet's panel and drag handle, shifted too); an empty container is none.
// Damages the whole viewport when it changes; returns whether it did.
bool renderer_set_sheet_card(D3D11Renderer*, const UiRect& container, float dx, float dy) noexcept;
// Predictive back (touch.hpp's touch_sheet_scale): the sheet draws at `scale` about the bottom edge's middle of the
// viewport (1 is none). Damages the whole viewport when it changes; returns whether it did.
bool renderer_set_sheet_scale(D3D11Renderer*, float scale) noexcept;
// A sheet that closes at a tap on its row keeps its picture for its slide out (touch.hpp's touch_sheet_ghost): the
// next frame copies `rect` (DIPs, the sheet as it shows) at its end. Damages the whole viewport; false when the copy
// cannot be made (the sheet then closes as it is).
bool renderer_capture_sheet_ghost(D3D11Renderer*, const UiRect& rect) noexcept;
// Whether the requested copy was taken.
bool renderer_sheet_ghost_ready(const D3D11Renderer&) noexcept;
// The copy's pose: `shift` DIPs below where it was taken, over a black scrim at `scrim` (touch_table.hpp's sheet
// scrim, 0 to 1). Damages the whole viewport when it changes; returns whether it did.
bool renderer_set_sheet_ghost(D3D11Renderer*, float shift, float scrim) noexcept;
// Drops the copy (out of sight) and its texture.
void renderer_release_sheet_ghost(D3D11Renderer*) noexcept;
// The popout a touch screen shows as a bottom sheet (MAICORD_TOUCH_SHELL), front-most first: a server tag, emoji,
// names or stream card (the popup layer), else the profile popout (the profile layer). Its layer and its card's
// laid-out rectangle; false without one.
bool renderer_sheet_popout(const D3D11Renderer&, RendererLayerSurface* surface, UiRect* card) noexcept;
// A text field's selection handles and edit toolbar (ui/text/touch_selection.hpp; MAICORD_TOUCH_SHELL): `count` paint
// quads in DIPs (at most kUiTouchSelectionQuads; icons resolve through the icon atlas) drawn over the pages, under the
// sheets and the popups; 0 draws none. Damages the whole viewport when they change; returns whether they did.
bool renderer_set_touch_selection(D3D11Renderer*, const PaintQuad* quads, u32 count) noexcept;
// The screen reader's accessibility focus ring (src/app/android/accessibility.cpp; MAICORD_TOUCH_SHELL): one paint
// quad in DIPs, drawn over everything (the system cannot draw it on a window whose surface the app takes), or none for
// null. Damages the whole viewport when it changes; returns whether it did.
bool renderer_set_access_focus(D3D11Renderer*, const PaintQuad* ring) noexcept;
// Settings dialog entrance in [0, 1]: scrim opacity, dialog opacity and scale.
bool renderer_set_settings_modal_progress(D3D11Renderer*, float) noexcept;
// Toast layer opacity in [0, 1] (invalid values: 1); damages the toast's
// current rectangle and shadow. Returns whether it changed.
bool renderer_set_toast_opacity(D3D11Renderer*, float) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// The in-app notification moved, faded or changed over `card` (its posed rectangle in DIPs, the old or the new).
void renderer_damage_in_app_notice(D3D11Renderer*, const UiRect& card) noexcept;
// The countdown bar ends at bar.right now: its clip in the built stream follows, without a layout.
void renderer_set_in_app_notice_bar(D3D11Renderer*, const UiRect& bar) noexcept;
#endif
// What remains of the tooltip's entrance in [0, 1] (0: settled, invalid values: 0): the tooltip draws at opacity
// 1 - remaining, scaled from kUiMotionTooltipScale about its centre. Damages the tooltip; returns whether it changed.
bool renderer_set_tooltip_entrance(D3D11Renderer*, float remaining) noexcept;

} // namespace maicord
