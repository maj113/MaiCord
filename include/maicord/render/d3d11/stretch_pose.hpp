#pragma once

#include "maicord/ui/layout/scrollbar.hpp"

namespace maicord {

// The touch shell's poses of a list's scrolling content (MAICORD_TOUCH_SHELL), applied to its quads and clips as they
// upload and draw, never to the layout: Android 12's stretch overscroll of a list pulled past an end, a message row
// swiped sideways and the expression keyboard's grid scrolled since it was laid out. Only the content scrolls: the rows
// and what they carry (avatars, text, media, reply spines, chips). What lies over the list draws where it is: the
// unread and jump bars, the scrollbar, the typing row, the composer, pinned headers, panels and popups.
enum class RendererPoseStream : u8 { paint, text, media };
struct RendererStretchPose {
    UiRect list;     // the stretched list's viewport, DIPs
    UiRect row;      // the swiped row's band
    UiRect messages; // the swiped row's timeline viewport
    float edge;      // the pulled edge: list.top or list.bottom
    // Android's normalized overscroll, ui_stretch_scale - 1 (EdgeEffect's dampStretchVector); 0 at rest.
    float overscroll;
    float shift;   // the row's x shift; 0 at rest
    bool timeline; // the stretched list is the message timeline, else one of the shell's lists
    // The stretched list is the server card's sheet (ui_guild_card_sheet_view): its stretch poses only while that card
    // shows, so a sheet that goes mid-stretch leaves the page under it where it is.
    bool sheet;
    // The timeline's glyphs [text_first, text_end), its messages' and its inline controls' (a video's labels), and
    // where its content ends: its paint at batch `paint_overlay` (then only its link chips' icons, before quad
    // `chips_end`) and its media at batch `media_end`. What follows lies over the timeline.
    u32 text_first, text_end, paint_overlay, chips_end, media_end;
    // The expression keyboard's grid (ui_media_picker_scene_scroll_pose), while `window` has an area: its glyph
    // batches clipped to `band`, its paint batches clipped to `paint_band` (the band as the paint stream holds it,
    // within its root clip) and the media of the gallery's batches [grid_media_first, grid_media_end) but its
    // category bar's (clipped to `bar`) move up by `scroll` DIPs (0 at rest) and show inside `window`.
    UiRect band, paint_band, window, bar;
    float scroll;
    u32 grid_media_first, grid_media_end;
    // A pressed element's press feedback (renderer_set_press_scale): whatever draws centred in `pressed` shrinks by
    // `press` of its size toward that rectangle's centre (0 at rest), on screen only: layout and hits stay.
    UiRect pressed;
    float press;
};
// kRendererPoseLoose: glyphs that share a clip wider than the stretched list (labels whose ink fits their own clip).
inline constexpr u32 kRendererPoseStretch = 1, kRendererPoseRow = 2, kRendererPoseLoose = 4, kRendererPoseScroll = 8,
                     kRendererPosePress = 16;

// The y on screen of the stretched list's content at `y`: AOSP's StretchEffect::computeStretchedPositionY
// (frameworks/base libs/hwui/effects/StretchEffect.cpp, reverseMapStart, the inverse of its stretch shader with
// interpolation strength .7), measured from the pulled edge. The edge stays; the content next to it stretches most
// and the far end least, moving away by the whole stretch.
inline float renderer_stretch_y(const RendererStretchPose& pose, float y) noexcept {
    const float height = pose.list.bottom - pose.list.top, o = pose.overscroll;
    const bool top = pose.edge == pose.list.top;
    const float n = (top ? y - pose.list.top : pose.list.bottom - y) / height;
    const float stretched = height * n * (1 + o) * (1 + o) / (1 + .3f * o + .7f * n * o * (1 + o));
    return top ? pose.list.top + stretched : pose.list.bottom - stretched;
}

// The poses (kRendererPoseStretch, kRendererPoseRow, kRendererPoseLoose, kRendererPoseScroll) of batch `batch` of
// `stream`, by its first quad and its clip. A list's content is what it clips, its paint, glyphs and media alike, so one
// row takes one transform; a list's labels that share a wider clip are loose. Over the timeline, what follows its
// content (the bars, the typing row, the composer, panels, popups) stays, as do the glyphs of its bars, clipped there
// too.
inline u32 renderer_pose_batch(const RendererStretchPose& pose, RendererPoseStream stream, u32 batch, u32 first_quad,
                               const UiRect& clip) noexcept {
    const auto inside = [&clip](const UiRect& area) noexcept {
        return ui_rect_equal(ui_rect_intersection(clip, area), clip);
    };
    const auto content = [&](const UiRect& list, bool timeline) noexcept {
        if (!timeline) return inside(list);
        if (stream == RendererPoseStream::text)
            return first_quad >= pose.text_first && first_quad < pose.text_end;
        if (stream == RendererPoseStream::paint)
            return batch < pose.paint_overlay ? inside(list) : first_quad < pose.chips_end;
        return inside(list) && batch < pose.media_end;
    };
    const bool loose = pose.overscroll != 0 && !pose.timeline && stream == RendererPoseStream::text &&
                       ui_rect_equal(ui_rect_intersection(clip, pose.list), pose.list);
    const bool grid =
        stream == RendererPoseStream::media
            ? batch >= pose.grid_media_first && batch < pose.grid_media_end && !ui_rect_equal(clip, pose.bar)
            : ui_rect_equal(clip, stream == RendererPoseStream::text ? pose.band : pose.paint_band);
    return (pose.overscroll != 0 && content(pose.list, pose.timeline) ? kRendererPoseStretch : 0) |
           (pose.shift != 0 && content(pose.messages, true) ? kRendererPoseRow : 0) | (loose ? kRendererPoseLoose : 0) |
           (ui_rect_has_area(pose.window) && grid ? kRendererPoseScroll : 0) |
           (pose.press != 0 && ui_rect_intersects(clip, pose.pressed) ? kRendererPosePress : 0);
}

// Poses a quad of a batch with the poses `posed` (renderer_pose_batch): the stretch maps its y edges through
// renderer_stretch_y (an `icon` keeps its raster size and moves with its centre; the batch's clip cuts what leaves the
// list), as it does a loose glyph centred in the list, cut to the list here; centred in the swiped row it moves along x
// by the shift. The swiped row's band is its part inside the timeline, so a quad belongs to it by the centre of its own
// part inside the timeline: an image or embed that runs past the timeline's edge moves with its row. A quad inside a
// painted scrollbar track (`tracks`) is that list's scrollbar and stays.
template <typename Quad>
void renderer_pose_quad(const RendererStretchPose& pose, u32 posed, Quad* quad,
                        const UiScrollbarTracks* tracks = nullptr, bool icon = false) noexcept {
    const float x = (quad->left + quad->right) * .5f, y = (quad->top + quad->bottom) * .5f;
    for (u32 i = 0; tracks && i < tracks->count && i < kUiScrollbarTrackCapacity; ++i) {
        const UiRect& track = tracks->tracks[i];
        if (quad->left >= track.left && quad->right <= track.right && quad->top >= track.top &&
            quad->bottom <= track.bottom)
            return;
    }
    const bool loose = (posed & kRendererPoseLoose) && ui_rect_contains(pose.list, x, y);
    if ((posed & kRendererPoseStretch) || loose) {
        const float moved = renderer_stretch_y(pose, icon ? y : quad->top) - (icon ? y : quad->top);
        quad->bottom = icon ? quad->bottom + moved : renderer_stretch_y(pose, quad->bottom);
        quad->top += moved;
        if constexpr (requires { quad->rounded_clip; })
            if (ui_rect_has_area(quad->rounded_clip)) {
                quad->rounded_clip.top = renderer_stretch_y(pose, quad->rounded_clip.top);
                quad->rounded_clip.bottom = renderer_stretch_y(pose, quad->rounded_clip.bottom);
            }
    }
    if constexpr (requires { quad->v0; })
        if (loose) {
            // The glyph's rows past the list's edges go, with its texture rows (an empty glyph draws nothing).
            const float top = maximum(quad->top, pose.list.top),
                        bottom = maximum(top, minimum(quad->bottom, pose.list.bottom));
            const float rows = (quad->v1 - quad->v0) / (quad->bottom - quad->top);
            quad->v0 += (top - quad->top) * rows;
            quad->v1 -= (quad->bottom - bottom) * rows;
            quad->top = top;
            quad->bottom = bottom;
        }
    const float shown_y = (maximum(quad->top, pose.messages.top) + minimum(quad->bottom, pose.messages.bottom)) * .5f;
    if ((posed & kRendererPoseRow) && ui_rect_contains(pose.row, x, shown_y)) {
        quad->left += pose.shift;
        quad->right += pose.shift;
        if constexpr (requires { quad->rounded_clip; }) {
            quad->rounded_clip.left += pose.shift;
            quad->rounded_clip.right += pose.shift;
        }
    }
    if (posed & kRendererPoseScroll) {
        quad->top -= pose.scroll;
        quad->bottom -= pose.scroll;
        if constexpr (requires { quad->rounded_clip; })
            if (ui_rect_has_area(quad->rounded_clip)) {
                quad->rounded_clip.top -= pose.scroll;
                quad->rounded_clip.bottom -= pose.scroll;
            }
    }
    if ((posed & kRendererPosePress) && ui_rect_contains(pose.pressed, x, y)) {
        // Toward the pressed rectangle's centre: each edge moves by `press` of its distance from it.
        const float cx = (pose.pressed.left + pose.pressed.right) * .5f,
                    cy = (pose.pressed.top + pose.pressed.bottom) * .5f;
        const auto pull = [&](float& value, float centre) noexcept { value -= (value - centre) * pose.press; };
        pull(quad->left, cx), pull(quad->right, cx), pull(quad->top, cy), pull(quad->bottom, cy);
        if constexpr (requires { quad->rounded_clip; })
            if (ui_rect_has_area(quad->rounded_clip)) {
                pull(quad->rounded_clip.left, cx), pull(quad->rounded_clip.right, cx);
                pull(quad->rounded_clip.top, cy), pull(quad->rounded_clip.bottom, cy);
            }
    }
}

// Whether the stretch, a swiped row or a press moves content on screen (not the keyboard grid's window): partial
// damage of the laid-out places of content that is not there (a GIF's next frame) leaves stale pixels beside it.
inline bool renderer_pose_moves(const RendererStretchPose& pose) noexcept {
    return pose.overscroll != 0 || pose.shift != 0 || pose.press != 0;
}

// The clip of a batch with the poses `posed`, posed with its content: a clip inside the stretched list stretches (a
// reply spine's corner stays on its spine; the list's own clip stays the list), one inside the swiped row moves with it
// and is cut to the timeline (the row leaves the pane's edge under it, never over what lies beside the pane), and the
// scrolled grid's is its window.
inline UiRect renderer_pose_clip(const RendererStretchPose& pose, u32 posed, UiRect clip) noexcept {
    const auto inside = [&clip](const UiRect& area) noexcept {
        return ui_rect_equal(ui_rect_intersection(clip, area), clip);
    };
    if ((posed & kRendererPoseStretch) && inside(pose.list)) {
        clip.top = maximum(pose.list.top, renderer_stretch_y(pose, clip.top));
        clip.bottom = minimum(pose.list.bottom, renderer_stretch_y(pose, clip.bottom));
    }
    if (posed & kRendererPoseRow) {
        if (inside(pose.row)) {
            clip.left += pose.shift;
            clip.right += pose.shift;
        }
        clip = ui_rect_intersection(clip, pose.messages);
    }
    if (posed & kRendererPoseScroll) clip = pose.window;
    return clip;
}

} // namespace maicord
