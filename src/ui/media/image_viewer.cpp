#include "maicord/ui/media/image_viewer.hpp"
#include "maicord/core/decimal.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/name_list.hpp"
#include "maicord/core/utf.hpp"
#include "maicord/platform/window/key.hpp"
#include "maicord/ui/widgets/button.hpp"
#include "maicord/ui/voice/video_scene.hpp"
#include "maicord/ui/voice/audio_controls.hpp"
#include "maicord/ui/theme/style_projection.hpp"
#include "maicord/ui/kit/scene_kit.hpp"
#include "maicord/ui/theme/background_surface.hpp"
#include "maicord/ui/text/style.hpp"
namespace maicord {
namespace {
constexpr float kToolbarTarget = 32, kToolbarGap = 8, kToolbarInset = 16, kToolbarTop = 12;
constexpr float kToolbarPitch = kToolbarTarget + kToolbarGap;
// Gap between the view group (fullscreen, fit, zoom) and the item actions.
constexpr float kToolbarGroupGap = 12;
// Media bands: the toolbar row above the body, the caption row below it.
constexpr float kBodyTop = kToolbarTop + kToolbarTarget + 20, kBodyBottom = 40, kBodySide = 24;
#if defined(MAICORD_TOUCH_SHELL)
// The touch top bar: 48-DIP targets (Android's minimum), 4 DIPs in from the screen's safe edges.
constexpr float kTouchTarget = 48, kTouchBarInset = 4;
// The message strip (Discord mobile's): the avatar at the start, then the header line (name, tag chip, time), the text
// lines and the React pill (a smiley and its label) under them.
constexpr float kStripPad = 12, kStripAvatar = 40, kStripGap = 10, kStripLine = 20, kStripTextGap = 2,
                kStripPillGap = 10, kStripPill = 28, kStripPillWidth = 80, kStripPillIcon = 16, kStripBottom = 8,
                kStripChipPad = 4;
// More's menu: a raised panel under More at the safe end edge, rows with a leading icon and full-width dividers. The
// label's trailing inset is the rows' vertical gap.
constexpr float kMenuWidth = 220, kMenuEdge = 8, kMenuGap = 4, kMenuRow = 44, kMenuIcon = 20, kMenuRadius = 16;
constexpr float kMenuInset = (kMenuRow - kMenuIcon) * .5f, kMenuText = kMenuInset * 2 + kMenuIcon;
constexpr float kMenuScrim = .5f;
inline u32 menu_rows_before(u8 rows, u32 row) noexcept {
    u32 count = 0;
    for (u32 i = 0; i < row; ++i) count += (rows >> i) & 1u;
    return count;
}
// The strip's height (with the system's bottom bar under it), zero without a message.
float strip_height(const UiImageViewer& v) noexcept {
    if (!v.touch || !v.strip) return 0;
    const u8 lines = v.message.text_lines;
    return kStripPad + kStripLine + (lines ? kStripTextGap + lines * kStripLine : 0) + kStripPillGap + kStripPill +
           kStripBottom + v.safe.bottom;
}
UiRect strip_rect(const UiImageViewer& v) noexcept {
    const float height = strip_height(v);
    return height > 0 ? UiRect{v.viewport.left, v.viewport.bottom - height, v.viewport.right, v.viewport.bottom}
                      : UiRect{};
}
inline float strip_text_left(const UiImageViewer& v) noexcept {
    return v.viewport.left + v.safe.left + kStripPad + kStripAvatar + kStripGap;
}
inline float strip_text_right(const UiImageViewer& v) noexcept {
    return v.viewport.right - v.safe.right - kStripPad;
}
UiRect strip_pill(const UiImageViewer& v) noexcept {
    const UiRect strip = strip_rect(v);
    const u8 lines = v.message.text_lines;
    const float top = strip.top + kStripPad + kStripLine + (lines ? kStripTextGap + lines * kStripLine : 0) +
                      kStripPillGap;
    const float left = strip_text_left(v);
    return ui_rect_has_area(strip) ? UiRect{left, top, left + kStripPillWidth, top + kStripPill} : UiRect{};
}
UiRect menu_panel(const UiImageViewer& v) noexcept {
    const u32 rows = menu_rows_before(v.menu_rows, ui_image_viewer_menu_count);
    if (!v.touch || !v.menu || !rows) return {};
    const float right = v.viewport.right - v.safe.right - kMenuEdge;
    const float top = v.viewport.top + v.safe.top + kTouchBarInset + kTouchTarget + kMenuGap;
    return {right - kMenuWidth, top, right, top + rows * kMenuRow};
}
#endif
constexpr float kChevronTarget = 44, kChevronInset = 16, kPanStep = 40, kSpinnerExtent = 32;
// Page mode: the header band (glyph, title over source, toolbar), the inset around the player, the queue column (its
// heading, then the scrolled list of rows: thumbnail, title over artist, duration) and the Retry button. The queue
// column takes a third of a wide page within its bounds.
constexpr float kPageHeader = 48, kPageToolbarTop = (kPageHeader - kToolbarTarget) * .5f, kPageInset = 16;
constexpr float kPageGlyph = 20, kPageTextLeft = kPageInset + kPageGlyph + 12, kPageStageGlyph = 48;
constexpr float kPageQueue = 320, kPageQueueWide = 420, kPageQueueMinimum = 720, kRetryWidth = 80;
constexpr float kQueueHeading = 40, kQueueRow = kUiImageViewerQueueRow, kQueueThumb = 40, kQueuePad = 8;
constexpr float kQueueDuration = 48;
inline bool view_group(u32 index) noexcept {
    return index == ui_image_viewer_fit || index == ui_image_viewer_zoom_in || index == ui_image_viewer_zoom_out ||
           index == ui_image_viewer_fullscreen;
}
UiImageViewerPageLayout page_layout(const UiImageViewer& v) noexcept {
    const auto r = v.viewport;
    UiImageViewerPageLayout out{};
    if (v.fullscreen) {
        out.player = r;
        return out;
    }
    out.header = {r.left, r.top, r.right, r.top + kPageHeader};
    const UiRect content{r.left + kPageInset, out.header.bottom + kPageInset * .5f, r.right - kPageInset,
                         r.bottom - kPageInset};
    if (v.page_info.kind == UiImageViewerPageKind::image) {
        // The caption band stays under the picture, as in the viewer.
        out.player = {content.left, content.top, content.right, r.bottom - kBodyBottom};
        return out;
    }
    out.player = content;
    if (!v.page_info.queue) return out;
    if (ui_rect_width(content) >= kPageQueueMinimum) {
        const float width = minimum(kPageQueueWide, maximum(kPageQueue, ui_rect_width(content) * .34f));
        out.queue = {content.right - width, content.top, content.right, content.bottom};
        out.player.right = out.queue.left - kPageInset;
        return out;
    }
    // A narrow page stacks the queue under a 16:9 player, leaving it at least three rows.
    const float split = minimum(content.top + ui_rect_width(content) * 9 / 16,
                                content.bottom - kQueueHeading - 3 * kQueueRow - kPageInset);
    if (split > content.top + kQueueRow) {
        out.player.bottom = split;
        out.queue = {content.left, split + kPageInset, content.right, content.bottom};
    }
    return out;
}
UiRect queue_body(const UiImageViewerPageLayout& layout) noexcept {
    return ui_rect_has_area(layout.queue)
               ? UiRect{layout.queue.left, layout.queue.top + kQueueHeading, layout.queue.right,
                        layout.queue.bottom - kQueuePad}
               : UiRect{};
}
// The queue's rows[n] (track first + n + 1), placed by the list's scroll; and its thumbnail square.
UiRect queue_row(const UiImageViewer& v, const UiImageViewerPageLayout& layout, u32 n) noexcept {
    const auto body = queue_body(layout);
    const float top = body.top + static_cast<float>(v.queue->first + n) * kQueueRow - v.queue->scroll;
    return {body.left + kQueuePad, top, body.right - kQueuePad, top + kQueueRow};
}
UiRect queue_thumb(const UiRect& row) noexcept {
    return {row.left + kQueuePad, row.top + kQueuePad, row.left + kQueuePad + kQueueThumb,
            row.top + kQueuePad + kQueueThumb};
}
// The audio page's artwork square (empty when the stage has no room for it); the page's picture draws into it.
UiRect page_art(const UiImageViewer& v) noexcept {
    return v.page_info.kind == UiImageViewerPageKind::audio && !v.fullscreen
               ? ui_audio_page_layout(page_layout(v).player, ui_theme_audio_style(v.theme_styles)).art
               : UiRect{};
}
// From fit, or actual size when that is smaller (fit upscales on high DPI),
// up to the maximum or actual size when that is larger.
inline float clamp_zoom(const UiImageViewer& v, float zoom) noexcept {
    const float actual = ui_image_viewer_actual_zoom(v);
    return maximum(minimum(1.0f, actual), minimum(maximum(kUiImageViewerMaximumZoom, actual), zoom));
}
void arrange(UiImageViewer* v) noexcept {
    // An audio page's artwork fills its square; images never upscale past one source pixel per DIP, video fills the
    // viewer.
    if (v->page && v->page_info.kind == UiImageViewerPageKind::audio) {
        v->image = v->display = v->body;
        return;
    }
    const float scale = minimum(ui_rect_width(v->body) / v->pixels.width, ui_rect_height(v->body) / v->pixels.height);
#if defined(MAICORD_TOUCH_SHELL)
    // Discord mobile's viewer fits every picture to the screen, a small one upscaled.
    const float fit = v->video || v->touch ? scale : minimum(1.0f, scale);
#else
    const float fit = v->video ? scale : minimum(1.0f, scale);
#endif
    // A zoomed image keeps its absolute scale across resizes; a fitted one refits.
    if (!ui_image_viewer_fitted(*v) && v->fit > 0 && fit != v->fit) {
        v->zoom *= v->fit / fit;
        v->fit = fit;
        v->zoom = clamp_zoom(*v, v->zoom);
    }
    v->fit = fit;
    const float width = v->pixels.width * fit * v->zoom, height = v->pixels.height * fit * v->zoom;
    const float dx = maximum(0.0f, (width - ui_rect_width(v->body)) * .5f);
    const float dy = maximum(0.0f, (height - ui_rect_height(v->body)) * .5f);
    v->pan.x = maximum(-dx, minimum(dx, v->pan.x));
    v->pan.y = maximum(-dy, minimum(dy, v->pan.y));
    float x = (v->body.left + v->body.right - width) * .5f + v->pan.x;
    float y = (v->body.top + v->body.bottom - height) * .5f + v->pan.y;
    const float actual = ui_image_viewer_actual_zoom(*v);
    if (!v->video && v->zoom - actual < actual * 1e-3f && actual - v->zoom < actual * 1e-3f) {
        x = ui_snap_to_pixel(x, v->dpi_scale);
        y = ui_snap_to_pixel(y, v->dpi_scale);
    }
    v->image = {x, y, x + width, y + height};
    v->display = v->image;
    if (v->reveal < 1 && ui_rect_has_area(v->origin)) {
        v->display = ui_rect_lerp(v->origin, v->image, v->reveal);
    } else if (v->reveal < 1) {
        // Without an inline preview to travel to, media grows in from 96%.
        const float inset = (1 - v->reveal) * .02f;
        v->display = {x + width * inset, y + height * inset, x + width * (1 - inset), y + height * (1 - inset)};
    }
#if defined(MAICORD_TOUCH_SHELL)
    // The touch presentation moves what it shows by `shift`; the open and close motion travels between the inline
    // preview and that place.
    if (v->touch) {
        const UiRect shown{x + v->shift.x, y + v->shift.y, x + width + v->shift.x, y + height + v->shift.y};
        v->display =
            v->reveal < 1 && ui_rect_has_area(v->origin) ? ui_rect_lerp(v->origin, shown, v->reveal) : shown;
    }
#endif
}
inline bool shown(const UiImageViewer& v, u32 index) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    // The touch top bar: Close, More while its menu has rows and the star for a GIF; the strip's React with a message.
    if (v.touch)
        return index == ui_image_viewer_close || (index == ui_image_viewer_more && v.menu_rows) ||
               (index == ui_image_viewer_star && v.star != UiImageViewerStar::none) ||
               (index == ui_image_viewer_react && v.strip);
    if (index == ui_image_viewer_more || index == ui_image_viewer_react || index == ui_image_viewer_star)
        return false;
#endif
    if (v.page && v.fullscreen) return false;
    // An unavailable page has nothing to zoom, copy or save.
    const bool inert = v.page && v.media == UiImageViewerMedia::failed;
    switch (index) {
    case ui_image_viewer_zoom_out:
    case ui_image_viewer_zoom_in:
    case ui_image_viewer_fit: return !v.video && !inert;
    case ui_image_viewer_save: return v.can_save && !inert;
    case ui_image_viewer_open_original: return (v.actions & ui_image_viewer_action_open) != 0;
    case ui_image_viewer_new_tab: return (v.actions & ui_image_viewer_action_tab) != 0 && !v.page;
    case ui_image_viewer_copy: return (v.actions & ui_image_viewer_action_copy) != 0 && !v.video && !inert;
    case ui_image_viewer_fullscreen: return !v.page;
    case ui_image_viewer_previous:
    case ui_image_viewer_next: return v.item_count > 1;
    case ui_image_viewer_jump: return v.page;
    case ui_image_viewer_retry: return inert;
    default: return true;
    }
}
// Right-to-left toolbar: Close, Save, Copy, Open, Open in new tab, Jump (pages) | Fit, Zoom in,
// Zoom out, Full screen. Narrow viewports drop the view group from its far end
// first; its keys keep working.
constexpr u32 kToolbarOrder[]{ui_image_viewer_close,  ui_image_viewer_save,    ui_image_viewer_copy,
                              ui_image_viewer_open_original, ui_image_viewer_new_tab, ui_image_viewer_jump,
                              ui_image_viewer_fit, ui_image_viewer_zoom_in, ui_image_viewer_zoom_out,
                              ui_image_viewer_fullscreen};
// The unavailable state's icon, under it its line of text, then Retry.
constexpr float kStateText = 20;
// Runs only on a viewer whose open added every button (its callers need an active viewer, or are that open).
bool place_controls(UiImageViewer* v) noexcept {
    // A page keeps room for its title beside the toolbar.
    const float width = ui_rect_width(v->viewport) - (v->page ? kPageTextLeft + 160 : 0);
    u32 wanted = 0;
    for (const u32 index : kToolbarOrder) wanted += shown(*v, index);
    const u32 fits = width > 2 * kToolbarInset + kToolbarGroupGap
                         ? static_cast<u32>((width - 2 * kToolbarInset - kToolbarGroupGap + kToolbarGap) /
                                            kToolbarPitch)
                         : 0;
    for (u32 index = 0; index < ui_image_viewer_button_count; ++index) {
        auto* widget = ui_widget_manager_resolve(&v->widgets, v->buttons[index]);
        auto* node = ui_widget_manager_layout_node(&v->widgets, v->buttons[index]);
        bool visible = shown(*v, index);
        auto& style = node->spec.style;
        reset_value(&style.margin);
#if defined(MAICORD_TOUCH_SHELL)
        if (v->touch) {
            // Close at the bar's start, More at its end; React on the strip, under the message's text.
            const bool react = index == ui_image_viewer_react;
            style.width = ui_layout_fixed(react ? kStripPillWidth : kTouchTarget);
            style.height = ui_layout_fixed(react ? kStripPill : kTouchTarget);
            style.horizontal_alignment = index == ui_image_viewer_more || index == ui_image_viewer_star
                                             ? UiLayoutAlignment::end
                                             : UiLayoutAlignment::start;
            style.vertical_alignment = UiLayoutAlignment::start;
            if (react) {
                const UiRect pill = strip_pill(*v);
                style.margin.left = pill.left - v->viewport.left;
                style.margin.top = pill.top - v->viewport.top;
            } else {
                style.margin.top = v->safe.top + kTouchBarInset;
                if (index == ui_image_viewer_close) style.margin.left = v->safe.left + kTouchBarInset;
                else
                    style.margin.right = v->safe.right + kTouchBarInset +
                                         (index == ui_image_viewer_star && v->menu_rows ? kTouchTarget : 0.f);
            }
        } else
#endif
        if (index == ui_image_viewer_previous || index == ui_image_viewer_next) {
            // Centred on the media body, not the whole viewport.
            style.margin = {kChevronInset, kBodyTop, kChevronInset, kBodyBottom};
        } else if (index == ui_image_viewer_retry) {
            const float x = (v->body.left + v->body.right - kRetryWidth) * .5f;
            const float y = (v->body.top + v->body.bottom + kSpinnerExtent) * .5f + kToolbarGap * 2 + kStateText;
            style.margin = {x - v->viewport.left, y - v->viewport.top, 0, 0};
        } else if (visible) {
            u32 position = 0;
            for (const u32 candidate : kToolbarOrder) {
                if (candidate == index) break;
                position += shown(*v, candidate);
            }
            visible = position < fits || wanted <= fits;
            style.margin.top = v->page ? kPageToolbarTop : kToolbarTop;
            style.margin.right = kToolbarInset + position * kToolbarPitch + (view_group(index) ? kToolbarGroupGap : 0);
        }
        // Jump to message without its message stays visible but inert ("Message unavailable" on hover).
        widget->flags = !visible ? ui_widget_none
                        : index == ui_image_viewer_jump && !v->page_info.can_jump
                            ? ui_widget_hit_test
                            : ui_widget_enabled | ui_widget_hit_test | ui_widget_focusable;
        if (visible) style.flags |= ui_layout_node_visible;
        else style.flags &= ~ui_layout_node_visible;
    }
    ui_widget_manager_reconcile_input(&v->widgets);
    return ui_widget_manager_layout_rectangle(&v->widgets, v->viewport).ok();
}
void body_for(UiImageViewer* v) noexcept {
    const auto r = v->viewport;
    if (v->page) {
        const UiRect art = page_art(*v);
        v->body = ui_rect_has_area(art) ? art : page_layout(*v).player;
        return;
    }
#if defined(MAICORD_TOUCH_SHELL)
    if (v->touch) {
        v->body = r;
        v->body.bottom -= strip_height(*v);
        return;
    }
#endif
    // Gallery chevrons own the side gutters, so media never sits beneath them.
    const float side = v->item_count > 1 && ui_rect_width(r) >= 480 ? kChevronInset * 2 + kChevronTarget : kBodySide;
    v->body = {r.left + side, r.top + kBodyTop, r.right - side, r.bottom - kBodyBottom};
}
void compose_counter(UiImageViewer* v) noexcept {
    v->counter_bytes = 0;
    if (v->item_count < 2) return;
    v->counter_bytes = decimal_write(v->counter, v->item + 1u);
    copy_bytes(v->counter + v->counter_bytes, " / ", 3);
    v->counter_bytes += 3;
    v->counter_bytes += decimal_write(v->counter + v->counter_bytes, v->item_count);
}
// The opacity of the toolbar and the labels: the reveal, an idle video's chrome and, on touch, the bar's fade and the
// backdrop of a drag to dismiss.
inline float chrome_alpha(const UiImageViewer& v) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    if (v.touch) return v.reveal * v.chrome * (v.bar * v.backdrop);
#endif
    return v.reveal * v.chrome;
}
// Applies an alpha to the quads painted since first; icon quads keep their
// encoded border.
void fade(PaintStream* paint, u32 first, float alpha) noexcept {
    if (alpha >= 1) return;
    for (u32 i = first; i < paint->count; ++i) {
        auto& quad = paint->quads[i];
        quad.fill.alpha *= alpha;
        if (!ui_icon_quad(quad)) quad.border.alpha *= alpha;
    }
}
// e^x near zero, for the fraction of a wheel notch.
inline float exp_small(float x) noexcept {
    return 1 + x * (1 + x * (.5f + x * (1.0f / 6 + x * (1.0f / 24))));
}
inline UiPoint center(const UiImageViewer& v) noexcept {
    return {(v.body.left + v.body.right) * .5f, (v.body.top + v.body.bottom) * .5f};
}
inline UiRect state_box(const UiImageViewer& v) noexcept {
    const auto c = center(v);
    return {c.x - kSpinnerExtent * .5f, c.y - kSpinnerExtent * .5f, c.x + kSpinnerExtent * .5f,
            c.y + kSpinnerExtent * .5f};
}
// Lays the body, the controls and the media out again, then counts a revision.
bool relayout(UiImageViewer* v) noexcept {
    body_for(v);
    if (!place_controls(v)) return false;
    arrange(v);
    ++v->revision;
    return true;
}
} // namespace
bool ui_image_viewer_layout(UiImageViewer* v, const UiRect& viewport) noexcept {
    if (!ui_rect_valid(viewport) || ui_rect_width(viewport) < 240 || ui_rect_height(viewport) < 160)
        return false;
    if (ui_rect_equal(v->viewport, viewport)) return true;
    v->viewport = viewport;
    return relayout(v);
}
bool ui_image_viewer_open(UiImageViewer* v, const UiRect& viewport, UiSize pixels) noexcept {
    if (!ui_size_valid(pixels)) return false;
    const u32 revision = v->revision + 1;
    const float dpi_scale = v->dpi_scale > 0 ? v->dpi_scale : 1;
    reset_value(v);
    v->revision = revision;
    v->dpi_scale = dpi_scale;
    constexpr u32 capacity = ui_image_viewer_button_count + 1;
    if (!ui_widget_manager_initialize(&v->widgets, {v->widget_storage, capacity}, {v->layout_storage, capacity}))
        return false;
    auto style = ui_layout_fill_style(ui_layout_node_visible | ui_layout_node_allow_overlap);
    const auto root = ui_widget_manager_add(
        &v->widgets, ui_widget_invalid_handle(),
        {1, UiWidgetKind::container, ui_widget_none, {utf8_literal("ImageViewer"), style}});
    if (!root.ok()) return false;
    constexpr char kLabels[] = "Zoom out\0Zoom in\0Fit image\0Close image\0Save image\0Open original\0Copy image\0"
                               "Full screen\0Previous\0Next\0Jump to message\0Retry\0Open in new tab\0"
#if defined(MAICORD_TOUCH_SHELL)
                               "More options\0React\0Favorite GIF\0"
#endif
        ;
    static_assert(name_list_count(kLabels) == ui_image_viewer_button_count);
    NameList label{kLabels};
    for (u32 i = 0; i < ui_image_viewer_button_count; ++i, label.next()) {
        const bool chevron = i == ui_image_viewer_previous || i == ui_image_viewer_next;
        const bool retry = i == ui_image_viewer_retry;
        auto button_style = ui_layout_style();
        button_style.width = ui_layout_fixed(chevron ? kChevronTarget : retry ? kRetryWidth : kToolbarTarget);
        button_style.height = ui_layout_fixed(chevron ? kChevronTarget : kToolbarTarget);
        button_style.horizontal_alignment =
            i == ui_image_viewer_previous || retry ? UiLayoutAlignment::start : UiLayoutAlignment::end;
        button_style.vertical_alignment = chevron ? UiLayoutAlignment::center : UiLayoutAlignment::start;
        const auto button = ui_widget_manager_add(
            &v->widgets, root.handle,
            {10 + i, UiWidgetKind::button, ui_widget_none, {label.name(), button_style}});
        if (!button.ok()) return false;
        v->buttons[i] = button.handle;
    }
    v->owner = {&v->widgets, root.handle};
    v->pixels = pixels;
    v->zoom = 1;
    v->reveal = 1;
    v->chrome = 1;
    v->item_count = 1;
    v->focus = ui_image_viewer_close;
    v->active = ui_image_viewer_layout(v, viewport);
    if (v->active) ui_widget_manager_focus(&v->widgets, v->buttons[ui_image_viewer_close]);
    return v->active;
}
bool ui_image_viewer_set_dpi(UiImageViewer* v, u32 dpi) noexcept {
    if (!dpi || dpi > 96 * 8) return false;
    const float scale = static_cast<float>(dpi) / 96.0f;
    if (scale == v->dpi_scale) return true;
    v->dpi_scale = scale;
    if (v->active) {
        arrange(v);
        ++v->revision;
    }
    return true;
}
void ui_image_viewer_set_save_available(UiImageViewer* v, bool available) noexcept {
    if (!v->active || v->can_save == available) return;
    v->can_save = available;
    if (place_controls(v)) ++v->revision;
}
void ui_image_viewer_set_actions(UiImageViewer* v, u8 actions) noexcept {
    if (!v->active || v->actions == actions) return;
    v->actions = actions;
    if (place_controls(v)) ++v->revision;
}
bool ui_image_viewer_set_item(UiImageViewer* v, UiSize pixels, u32 item, u32 count, bool video) noexcept {
    if (!v->active || !ui_size_valid(pixels) || !count || count > 255 || item >= count) return false;
    const bool chrome = v->item_count != count || v->video != video;
    v->pixels = pixels;
    v->item = static_cast<u8>(item);
    v->item_count = static_cast<u8>(count);
    v->video = video;
    v->zoom = 1;
    v->fit = 0;
    reset_value(&v->pan);
    v->dragging = false;
    v->caption_bytes = 0;
    v->media = UiImageViewerMedia::ready;
    compose_counter(v);
    if (chrome) {
        body_for(v);
        if (!place_controls(v)) return false;
    }
    arrange(v);
    ++v->revision;
    return true;
}
void ui_image_viewer_set_caption(UiImageViewer* v, Utf8View caption) noexcept {
    const u32 bytes = utf8_truncated_length(caption, sizeof(v->caption));
    if (!v->active || (bytes == v->caption_bytes && bytes_equal(v->caption, caption.data, bytes))) return;
    copy_bytes(v->caption, caption.data, bytes);
    v->caption_bytes = bytes;
    ++v->revision;
}
void ui_image_viewer_set_media(UiImageViewer* v, UiImageViewerMedia media) noexcept {
    if (!v->active || v->media == media) return;
    const bool retry = shown(*v, ui_image_viewer_retry);
    v->media = media;
    if (retry == shown(*v, ui_image_viewer_retry) || place_controls(v)) ++v->revision;
}
void ui_image_viewer_set_chrome(UiImageViewer* v, float opacity) noexcept {
    if (!v->active || !ui_coordinate_valid(opacity)) return;
    opacity = maximum(0.0f, minimum(1.0f, opacity));
    if (v->chrome != opacity) {
        v->chrome = opacity;
        ++v->revision;
    }
}
void ui_image_viewer_set_fullscreen(UiImageViewer* v, bool fullscreen) noexcept {
    if (!v->active || v->fullscreen == fullscreen) return;
    v->fullscreen = fullscreen;
    // A page's regions and toolbar follow it; its viewport usually changes with it too.
    if (v->page) relayout(v);
    else ++v->revision;
}
void ui_image_viewer_set_reveal(UiImageViewer* v, float reveal, const UiRect& origin) noexcept {
    if (!v->active || !ui_coordinate_valid(reveal)) return;
    reveal = maximum(0.0f, minimum(1.0f, reveal));
    if (reveal == v->reveal && ui_rect_equal(origin, v->origin)) return;
    v->reveal = reveal;
    v->origin = origin;
    arrange(v);
    ++v->revision;
}
#if defined(MAICORD_TOUCH_SHELL)
void ui_image_viewer_set_touch(UiImageViewer* v, const UiInsets& safe) noexcept {
    if (!v->active || v->page ||
        (v->touch && v->safe.left == safe.left && v->safe.top == safe.top && v->safe.right == safe.right &&
         v->safe.bottom == safe.bottom))
        return;
    if (!v->touch) {
        reset_value(&v->shift);
        v->backdrop = v->bar = 1;
    }
    v->touch = true;
    v->safe = safe;
    relayout(v);
}
void ui_image_viewer_set_touch_pose(UiImageViewer* v, UiPoint shift, float backdrop, float bar) noexcept {
    if (!v->active || !v->touch || !ui_coordinate_valid(shift.x) || !ui_coordinate_valid(shift.y) ||
        !ui_coordinate_valid(backdrop) || !ui_coordinate_valid(bar))
        return;
    backdrop = maximum(0.0f, minimum(1.0f, backdrop));
    bar = maximum(0.0f, minimum(1.0f, bar));
    if (shift.x == v->shift.x && shift.y == v->shift.y && backdrop == v->backdrop && bar == v->bar) return;
    v->shift = shift;
    v->backdrop = backdrop;
    v->bar = bar;
    arrange(v);
    ++v->revision;
}
void ui_image_viewer_set_touch_message(UiImageViewer* v, const UiImageViewerMessage* message) noexcept {
    if (!v->active || !v->touch) return;
    const auto same = [](Utf8View a, Utf8View b) noexcept { return a.data == b.data && a.bytes == b.bytes; };
    const auto& m = v->message;
    if (message ? v->strip && m.author_id == message->author_id && same(m.name, message->name) &&
                      same(m.tag, message->tag) && same(m.time, message->time) && same(m.text, message->text) &&
                      m.name_width == message->name_width && m.tag_width == message->tag_width &&
                      m.text_lines == message->text_lines
                : !v->strip)
        return;
    v->strip = message != nullptr;
    if (message) v->message = *message;
    else reset_value(&v->message);
    v->message.text_lines = minimum<u8>(v->message.text_lines, 2);
    relayout(v);
}
void ui_image_viewer_set_menu(UiImageViewer* v, u8 rows, bool open) noexcept {
    if (!v->active || !v->touch) return;
    rows &= static_cast<u8>((1u << ui_image_viewer_menu_count) - 1);
    open = open && rows;
    if (rows == v->menu_rows && open == v->menu) return;
    const bool more = (rows != 0) != (v->menu_rows != 0);
    v->menu_rows = rows;
    v->menu = open;
    if (more && !place_controls(v)) return;
    ++v->revision;
}
void ui_image_viewer_set_star(UiImageViewer* v, UiImageViewerStar star, bool pending) noexcept {
    if (!v->active || !v->touch || (star == v->star && pending == v->star_pending)) return;
    const bool shown = (star != UiImageViewerStar::none) != (v->star != UiImageViewerStar::none);
    v->star = star;
    v->star_pending = pending;
    if (shown && !place_controls(v)) return;
    ++v->revision;
}
float ui_image_viewer_strip_text_width(const UiImageViewer& v) noexcept {
    return maximum(0.0f, strip_text_right(v) - strip_text_left(v));
}
UiRect ui_image_viewer_strip(const UiImageViewer& v) noexcept {
    return v.active ? strip_rect(v) : UiRect{};
}
UiRect ui_image_viewer_strip_avatar(const UiImageViewer& v) noexcept {
    const UiRect strip = ui_image_viewer_strip(v);
    if (!ui_rect_has_area(strip)) return {};
    const float left = v.viewport.left + v.safe.left + kStripPad, top = strip.top + kStripPad;
    return {left, top, left + kStripAvatar, top + kStripAvatar};
}
UiRect ui_image_viewer_menu_row(const UiImageViewer& v, u32 row) noexcept {
    const UiRect panel = v.active ? menu_panel(v) : UiRect{};
    if (!ui_rect_has_area(panel) || row >= ui_image_viewer_menu_count || !((v.menu_rows >> row) & 1u))
        return {};
    const float top = panel.top + menu_rows_before(v.menu_rows, row) * kMenuRow;
    return {panel.left, top, panel.right, top + kMenuRow};
}
#endif
bool ui_image_viewer_set_page(UiImageViewer* v, const UiImageViewerPage& page) noexcept {
    if (!v->active) return false;
    auto& info = v->page_info;
    const bool same_text = info.title.data == page.title.data && info.title.bytes == page.title.bytes &&
                           info.source.data == page.source.data && info.source.bytes == page.source.bytes;
    const bool same_shape = v->page && info.kind == page.kind && info.queue == page.queue;
    if (same_shape && same_text && info.glyph == page.glyph && info.can_jump == page.can_jump) return true;
    info = page;
    if (!same_shape) {
        v->page = true;
        // The page's root owns its hosted player (the audio card needs an enabled owner); it takes no hits.
        if (auto* root = ui_widget_manager_resolve(&v->widgets, v->owner.handle))
            root->flags = ui_widget_enabled;
        v->video = page.kind != UiImageViewerPageKind::image;
        v->item = 0;
        v->item_count = 1;
        v->counter_bytes = 0;
        v->fullscreen = false;
        body_for(v);
    }
    if (!place_controls(v)) return false;
    arrange(v);
    ++v->revision;
    return true;
}
UiImageViewerPageLayout ui_image_viewer_page_layout(const UiImageViewer& v) noexcept {
    return v.active && v.page ? page_layout(v) : UiImageViewerPageLayout{};
}
void ui_image_viewer_bind_theme_styles(UiImageViewer* v, const UiResolvedThemeStyles* styles) noexcept {
    const u32 revision = styles ? styles->geometry_revision : 0;
    if (v->theme_styles == styles && v->theme_geometry_revision == revision) return;
    v->theme_styles = styles;
    v->theme_geometry_revision = revision;
    if (!v->active || !v->page) return;
    relayout(v);
}
UiRect ui_image_viewer_queue_body(const UiImageViewer& v) noexcept {
    return queue_body(ui_image_viewer_page_layout(v));
}
u32 ui_image_viewer_queue_rows(const UiImageViewer& v) noexcept {
    const float room = ui_rect_height(ui_image_viewer_queue_body(v));
    return room > 0 ? minimum(kUiImageViewerQueueRows, static_cast<u32>(room / kQueueRow) + 3) : 0;
}
u16 ui_image_viewer_queue_hit(const UiImageViewer& v, UiPoint point) noexcept {
    const auto body = ui_image_viewer_queue_body(v);
    if (!v.queue || !ui_rect_contains(body, point.x, point.y)) return 0;
    const u32 track = static_cast<u32>((point.y - body.top + v.queue->scroll) / kQueueRow) + 1;
    return track <= v.queue->count ? static_cast<u16>(track) : 0;
}
UiRect ui_image_viewer_queue_row(const UiImageViewer& v, u32 n) noexcept {
    return v.queue ? queue_row(v, ui_image_viewer_page_layout(v), n) : UiRect{};
}
UiRect ui_image_viewer_queue_thumb(const UiImageViewer& v, u32 n) noexcept {
    return v.queue ? queue_thumb(ui_image_viewer_queue_row(v, n)) : UiRect{};
}
void ui_image_viewer_set_view(UiImageViewer* v, float zoom, UiPoint pan) noexcept {
    if (!v->active || v->video || !ui_coordinate_valid(zoom) || zoom <= 0 || !ui_coordinate_valid(pan.x) ||
        !ui_coordinate_valid(pan.y))
        return;
    v->zoom = clamp_zoom(*v, zoom);
    v->pan = pan;
    arrange(v);
    ++v->revision;
}
float ui_image_viewer_actual_zoom(const UiImageViewer& v) noexcept {
    return v.fit > 0 && v.dpi_scale > 0 ? 1.0f / (v.dpi_scale * v.fit) : 1.0f;
}
void ui_image_viewer_zoom(UiImageViewer* v, float factor, UiPoint anchor) noexcept {
    if (!v->active || v->video || !ui_coordinate_valid(factor) || factor <= 0) return;
    const float previous = v->zoom;
    v->zoom = clamp_zoom(*v, previous * factor);
    const float ratio = v->zoom / previous;
    const auto c = center(*v);
    v->pan.x = (v->pan.x + c.x - anchor.x) * ratio + anchor.x - c.x;
    v->pan.y = (v->pan.y + c.y - anchor.y) * ratio + anchor.y - c.y;
    arrange(v);
    ++v->revision;
}
void ui_image_viewer_wheel(UiImageViewer* v, i32 delta, UiPoint anchor) noexcept {
    if (!delta) return;
    constexpr i32 notch = 120;
    constexpr float log_step = .22314355f; // ln(kUiImageViewerWheelStep)
    float factor = 1;
    const i32 notches = maximum(-64, minimum(64, delta / notch));
    for (i32 i = 0; i < (notches < 0 ? -notches : notches); ++i)
        factor *= notches < 0 ? 1.0f / kUiImageViewerWheelStep : kUiImageViewerWheelStep;
    factor *= exp_small(static_cast<float>(delta % notch) / notch * log_step);
    ui_image_viewer_zoom(v, factor, anchor);
}
void ui_image_viewer_toggle_zoom(UiImageViewer* v, UiPoint anchor) noexcept {
    if (!v->active || v->video) return;
    if (!ui_image_viewer_fitted(*v)) {
        ui_image_viewer_apply(v, UiImageViewerCommand::fit);
        return;
    }
    const float actual = ui_image_viewer_actual_zoom(*v);
    ui_image_viewer_zoom(v, (actual > 1.01f ? actual : 2.0f) / v->zoom, anchor);
}
void ui_image_viewer_pan(UiImageViewer* v, UiPoint delta) noexcept {
    if (!v->active || !ui_coordinate_valid(delta.x) || !ui_coordinate_valid(delta.y)) return;
    v->pan.x += delta.x;
    v->pan.y += delta.y;
    arrange(v);
    ++v->revision;
}
UiImageViewerPointerStep ui_image_viewer_pointer(UiImageViewer* v, UiImageViewerPointer step, UiPoint point,
                                                 bool over_image) noexcept {
    UiImageViewerPointerStep result{false, false, false, false, -1};
    const auto button_index = [&](UiWidgetHandle button) noexcept {
        return static_cast<i32>(v->widgets.storage[button.slot].id - 10);
    };
    if (step == UiImageViewerPointer::move) {
        if (ui_button_pointer(&v->widgets, UiButtonPointerEvent::move, point).changed) ++v->revision;
        if (v->dragging) {
            ui_image_viewer_pan(v, {point.x - v->pointer.x, point.y - v->pointer.y});
            v->pointer = point;
        }
    } else if (step == UiImageViewerPointer::release) {
        const auto button = ui_button_pointer(&v->widgets, UiButtonPointerEvent::release, point);
        v->dragging = false;
        result.button = button.handled;
        result.changed = button.changed;
        if (button.activate) result.activate = button_index(button.target);
    } else if (step == UiImageViewerPointer::double_press && over_image &&
               !ui_widget_manager_hit_test(v->widgets, point.x, point.y).generation) {
        ui_image_viewer_toggle_zoom(v, point);
        result.zoomed = v->dragging = true;
        v->pointer = point;
    } else {
        v->keyboard_focus = false;
        if (const auto button = ui_button_pointer(&v->widgets, UiButtonPointerEvent::press, point); button.handled) {
            v->focus = static_cast<u8>(button_index(button.target));
            ++v->revision;
            result.button = true;
        } else if (over_image) {
            result.pan = v->dragging = true;
            v->pointer = point;
        }
    }
    return result;
}
UiRect ui_image_viewer_button(const UiImageViewer& v, u32 index) noexcept {
    // A page's Jump to message keeps its place while its message is unavailable.
    if (index >= ui_image_viewer_button_count ||
        (!ui_widget_manager_input_enabled(v.widgets, v.buttons[index]) &&
         !(v.page && index == ui_image_viewer_jump)))
        return {};
    const auto* node = ui_widget_manager_layout_node(v.widgets, v.buttons[index]);
    return node && (node->spec.style.flags & ui_layout_node_visible) ? node->rectangle : UiRect{};
}
Utf8View ui_image_viewer_tooltip(const UiImageViewer& v, u32 index) noexcept {
    switch (index) {
    case ui_image_viewer_zoom_out: return utf8_literal("Zoom out (-)");
    case ui_image_viewer_zoom_in: return utf8_literal("Zoom in (+)");
    case ui_image_viewer_fit: return utf8_literal("Fit to window (0)");
    case ui_image_viewer_close: return v.page ? utf8_literal("Close tab (Ctrl+W)") : utf8_literal("Close (Esc)");
    case ui_image_viewer_save: return utf8_literal("Save (Ctrl+S)");
    case ui_image_viewer_open_original: return utf8_literal("Open original");
    case ui_image_viewer_copy: return v.copied ? utf8_literal("Copied") : utf8_literal("Copy image (Ctrl+C)");
    case ui_image_viewer_fullscreen:
        return v.fullscreen ? utf8_literal("Exit full screen (F)") : utf8_literal("Full screen (F)");
    case ui_image_viewer_previous: return utf8_literal("Previous (\xE2\x86\x90)");
    case ui_image_viewer_next: return utf8_literal("Next (\xE2\x86\x92)");
    case ui_image_viewer_jump:
        return v.page_info.can_jump ? utf8_literal("Jump to message") : utf8_literal("Message unavailable");
    case ui_image_viewer_new_tab: return utf8_literal("Open in new tab");
    case ui_image_viewer_retry: return utf8_literal("Retry");
    default: return {};
    }
}
u32 ui_image_viewer_quality_text(const MediaPlaybackQuality& q, char* out) noexcept {
    if (q.provider == MediaQualityProvider::none) return 0;
    u32 n = 0;
    const auto put = [&](Utf8View text) noexcept {
        copy_bytes(out + n, text.data, text.bytes);
        n += text.bytes;
    };
    const auto number = [&](u32 value) noexcept { n += decimal_write(out + n, value); };
    // " 4.2 Mbps" from one megabit, " 560 kbps" below it, nothing for an unknown rate.
    const auto rate = [&](u32 bits) noexcept {
        if (!bits) return;
        out[n++] = ' ';
        if (bits < 1'000'000) {
            number((bits + 500) / 1000);
            put(utf8_literal(" kbps"));
            return;
        }
        const u32 tenths = (bits + 50'000) / 100'000;
        number(tenths / 10);
        out[n++] = '.';
        number(tenths % 10);
        put(utf8_literal(" Mbps"));
    };
    put(q.provider == MediaQualityProvider::youtube_music ? utf8_literal("YouTube Music") : utf8_literal("YouTube"));
    // A track without a picture has no video part: "YouTube Music · AAC 129 kbps".
    if (!media_quality_sound_only(q)) {
        put(utf8_literal(" \xC2\xB7 H.264 "));
        // A 16:9 picture has its usual name. 854 x 480 is 16:9 too: YouTube rounds the width.
        const i32 skew = i32{q.width} * 9 - i32{q.height} * 16;
        if (skew >= -18 && skew <= 18) {
            number(q.height);
            out[n++] = 'p';
            if (q.fps) number(q.fps);
        } else {
            number(q.width);
            put(utf8_literal("\xC3\x97"));
            number(q.height);
            if (q.fps) {
                out[n++] = ' ';
                number(q.fps);
                put(utf8_literal(" fps"));
            }
        }
        rate(q.video_bitrate);
    }
    put(q.opus ? utf8_literal(" \xC2\xB7 Opus") : utf8_literal(" \xC2\xB7 AAC"));
    rate(q.audio_bitrate);
    if (q.channels && q.channels != 2) {
        out[n++] = ' ';
        number(q.channels);
        put(utf8_literal(" ch"));
    }
    return n;
}
float ui_image_viewer_media_opacity(const UiImageViewer& v) noexcept {
    return v.reveal < 1 && !ui_rect_has_area(v.origin) ? v.reveal : 1.0f;
}
bool ui_image_viewer_spinner_visible(const UiImageViewer& v) noexcept {
    return v.active && !v.video && v.media == UiImageViewerMedia::loading && v.reveal > 0;
}
UiImageViewerCommand ui_image_viewer_key_command(const UiImageViewer& v, u32 code,
                                                 UiImageViewerKeyModifiers modifiers) noexcept {
    using Command = UiImageViewerCommand;
    if (!v.active || modifiers.alt) return Command::none;
    // Arrows browse the gallery unless a zoomed image needs them to pan.
    const bool browse = v.item_count > 1 && (v.video || v.zoom <= 1.001f);
    // An unavailable page has nothing to zoom, copy or save.
    const bool inert = v.page && v.media == UiImageViewerMedia::failed;
    if (modifiers.control) {
        if (code == 'S') return inert ? Command::none : Command::save;
        if (code == 'C') return v.video || inert ? Command::none : Command::copy;
        return Command::none;
    }
    switch (code) {
    case key::escape:
        // A page is not dismissed: Esc only leaves full screen, else falls through.
        return v.fullscreen ? Command::exit_fullscreen : v.page ? Command::none : Command::dismiss;
    case 'F':
        // A page's player owns full screen (an image page has none).
        return !v.page ? Command::toggle_fullscreen : v.video ? Command::video : Command::none;
    case key::tab: return modifiers.shift ? Command::focus_previous : Command::focus_next;
    case key::enter: return Command::activate;
    case key::left:
    case key::right:
        if (browse) return code == key::left ? Command::previous : Command::next;
        if (v.video) return Command::video;
        return code == key::left ? Command::pan_left : Command::pan_right;
    case key::up:
    case key::down:
        if (v.video) return Command::video;
        return code == key::up ? Command::pan_up : Command::pan_down;
    case key::space: return v.video ? Command::video : Command::activate;
    case key::add:
    case key::equals: return v.video || inert ? Command::none : Command::zoom_in;
    case key::subtract:
    case key::minus: return v.video || inert ? Command::none : Command::zoom_out;
    case '0':
    case key::numpad0:
    case key::home: return v.video ? Command::video : inert ? Command::none : Command::fit;
    case '1':
    case key::numpad1: return v.video ? Command::video : inert ? Command::none : Command::actual_size;
    default: return v.video ? Command::video : Command::none;
    }
}
bool ui_image_viewer_apply(UiImageViewer* v, UiImageViewerCommand command) noexcept {
    if (!v->active) return false;
    // Tab and Shift+Tab move the keyboard focus over the buttons, a video's too.
    if (command == UiImageViewerCommand::focus_next || command == UiImageViewerCommand::focus_previous) {
        const auto target = ui_widget_manager_next_focus(v->widgets, v->widgets.focused,
                                                         command == UiImageViewerCommand::focus_previous, true);
        ui_widget_manager_focus(&v->widgets, target);
        v->focus = static_cast<u8>(v->widgets.storage[target.slot].id - 10);
        v->keyboard_focus = true;
        ++v->revision;
        return true;
    }
    if (v->video) return false;
    const auto c = center(*v);
    switch (command) {
    case UiImageViewerCommand::zoom_in:
        ui_image_viewer_zoom(v, kUiImageViewerWheelStep, c);
        return true;
    case UiImageViewerCommand::zoom_out:
        ui_image_viewer_zoom(v, 1.0f / kUiImageViewerWheelStep, c);
        return true;
    case UiImageViewerCommand::fit:
        v->zoom = 1;
        reset_value(&v->pan);
        arrange(v);
        ++v->revision;
        return true;
    case UiImageViewerCommand::actual_size:
        ui_image_viewer_zoom(v, ui_image_viewer_actual_zoom(*v) / v->zoom, c);
        return true;
    case UiImageViewerCommand::pan_left:
    case UiImageViewerCommand::pan_right:
        ui_image_viewer_pan(v, {command == UiImageViewerCommand::pan_left ? kPanStep : -kPanStep, 0});
        return true;
    case UiImageViewerCommand::pan_up:
    case UiImageViewerCommand::pan_down:
        ui_image_viewer_pan(v, {0, command == UiImageViewerCommand::pan_up ? kPanStep : -kPanStep});
        return true;
    default: return false;
    }
}
bool ui_image_viewer_paint(const UiImageViewer& v, const Theme& theme, PaintStream* paint) noexcept {
    if (!v.active) return true;
    UiPaint p{paint, theme};
    if (!p.clip(v.viewport)) return false;
    // A page sits in the content column in the application's colours: the message pane's own canvas (the gradient
    // at its tier on a background theme). The viewer's media scrim is always black, so its toolbar uses light
    // foregrounds independently of the application's selected appearance.
    const Theme& toolbar_theme = v.page ? theme : kDefaultTheme;
    if (v.page) {
        const auto layout = page_layout(v);
        const bool audio = v.page_info.kind == UiImageViewerPageKind::audio;
        if (v.fullscreen) {
            p.fill(v.viewport, theme.tokens.overlay.media);
        } else {
            p.use<ui_background_paint_canvas>(v.viewport, theme, theme.tokens.background.primary,
                                              UiBackgroundTier::chat);
            const float glyph_top = layout.header.top + (kPageHeader - kPageGlyph) * .5f;
            p.rule_below(layout.header)
                .icon(v.page_info.glyph,
                      {layout.header.left + kPageInset, glyph_top, layout.header.left + kPageInset + kPageGlyph,
                       glyph_top + kPageGlyph},
                      theme.text_secondary);
            // Pictures play on the dark stage the viewer and full screen show them on (the stage's spinner, notice
            // and player controls keep light ink); the audio card sits on the page itself.
            if (!audio) p.rounded(layout.player, theme.tokens.overlay.media, theme.scale.radius_md);
        }
        // Until the player draws over it, an audio stage shows its artwork tile (the picture draws over it when
        // the page has one) and another video stage the page's glyph.
        const auto c = center(v);
        const UiRect art = page_art(v);
        if (ui_rect_has_area(art))
            p.rounded(art, ui_theme_color_alpha(theme.tokens.accent.brand, .16f), theme.scale.radius_md)
                .icon(UiIcon::music, ui_rect_shrink(art, ui_rect_width(art) * .3f), theme.tokens.accent.brand);
        else if (v.video && !v.idle && v.media != UiImageViewerMedia::failed)
            p.icon(v.page_info.glyph,
                   {c.x - kPageStageGlyph * .5f, c.y - kPageStageGlyph * .5f, c.x + kPageStageGlyph * .5f,
                    c.y + kPageStageGlyph * .5f},
                   audio ? theme.text_secondary : kDefaultTheme.text_secondary);
        // The queue's list, clipped under its heading: a card on the page (the gradient at a lower tier on a
        // background theme), the current track on the selected fill, the row under the pointer on the hover fill (the
        // channel list's glass over a gradient), a thin rule between rows, and each row's thumbnail well (its picture
        // draws over it; the equaliser over the current one is overlay).
        if (v.queue && ui_rect_has_area(layout.queue)) {
            const auto& queue = *v.queue;
            const bool glass = ui_background_active(theme);
            p.use<ui_background_paint_card>(layout.queue, theme, theme.tokens.background.secondary,
                                            theme.scale.radius_md, UiBackgroundTier::lower)
                .clip(queue_body(layout));
            for (u32 n = 0, rows = ui_image_viewer_queue_rows(v); n < rows && queue.first + n < queue.count; ++n) {
                const u32 track = queue.first + n + 1;
                const auto row = queue_row(v, layout, n);
                const auto tile = queue_thumb(row);
                const bool current = track == queue.current;
                if (current || track == queue.hovered)
                    p.rounded(row,
                              glass     ? ui_background_hover_color(theme, current ? theme.interactive : theme.surface_high,
                                                                    current ? .28f : .20f)
                              : current ? theme.tokens.state.row_selected
                                        : theme.tokens.state.row_hover,
                              theme.scale.radius_sm);
                else if (track < queue.count)
                    p.separator({tile.left, row.bottom - 1, row.right - kQueuePad, row.bottom});
                p.rounded(tile, theme.tokens.fill.muted, theme.scale.radius_sm)
                    .icon(UiIcon::music, ui_rect_shrink(tile, 10), theme.text_secondary);
            }
            p.unclip();
        }
#if defined(MAICORD_TOUCH_SHELL)
    } else if (v.touch) {
        p.fill(v.viewport, Color{0, 0, 0, v.reveal * v.backdrop});
#endif
    } else {
        p.fill(v.viewport, ui_theme_color_alpha(theme.tokens.overlay.media, v.reveal));
    }
    // Each button's icon; count for the buttons drawn elsewhere (the chevrons, Retry, React and the star).
    static constexpr UiIcon icons[]{UiIcon::zoom_out, UiIcon::zoom_in,       UiIcon::fit,         UiIcon::close,
                                    UiIcon::download, UiIcon::external_link, UiIcon::copy,        UiIcon::maximize,
                                    UiIcon::count,    UiIcon::count,         UiIcon::arrow_right, UiIcon::count,
                                    UiIcon::plus,
#if defined(MAICORD_TOUCH_SHELL)
                                    UiIcon::ellipsis_vertical, UiIcon::count, UiIcon::count,
#endif
    };
    static_assert(sizeof(icons) == ui_image_viewer_button_count);
    const u32 first = paint->count;
    for (u32 i = 0; p && i < ui_image_viewer_button_count; ++i) {
        if (icons[i] == UiIcon::count || !ui_rect_has_area(ui_image_viewer_button(v, i))) continue;
        const u32 quads = paint->count;
        const UiIcon icon = i == ui_image_viewer_copy && v.copied              ? UiIcon::copy_check
                            : i == ui_image_viewer_fullscreen && v.fullscreen ? UiIcon::minimize
                                                                              : icons[i];
        if (!ui_button_icon_paint(paint, v.widgets, v.buttons[i], icon, toolbar_theme, false, v.keyboard_focus))
            p.fail();
        if (i == ui_image_viewer_jump && !v.page_info.can_jump) fade(paint, quads, .4f);
    }
#if defined(MAICORD_TOUCH_SHELL)
    if (const UiRect star = ui_image_viewer_button(v, ui_image_viewer_star); p && ui_rect_has_area(star)) {
        if (v.star == UiImageViewerStar::off && !v.star_pending) {
            if (!ui_button_icon_paint(paint, v.widgets, v.buttons[ui_image_viewer_star], UiIcon::favorite,
                                      toolbar_theme, false, v.keyboard_focus))
                p.fail();
        } else {
            // A saved GIF's star is filled in the accent; a change in flight dims it.
            const bool saved = v.star == UiImageViewerStar::on;
            Color ink = saved ? toolbar_theme.tokens.emphasis.outline
                              : ui_icon_role_color(toolbar_theme, UiIconRole::normal);
            if (v.star_pending) ink.alpha *= .5f;
            const float extent = ui_icon_button_extent(minimum(ui_rect_width(star), ui_rect_height(star)));
            const float x = (star.left + star.right - extent) * .5f, y = (star.top + star.bottom - extent) * .5f;
            if (!ui_icon_paint_styled(paint, UiIcon::favorite, {x, y, x + extent, y + extent},
                                      {ink, saved ? ink : Color{}, 0}))
                p.fail();
        }
    }
    if (p && v.touch && v.strip) {
        // The strip on near black: the avatar's placeholder (the renderer draws the avatar over it), the server tag's
        // chip after the name, and the React pill.
        const UiRect strip = strip_rect(v);
        p.fill(strip, kDefaultTheme.base_lowest)
            .rounded(ui_image_viewer_strip_avatar(v), kDefaultTheme.avatar_placeholder, kStripAvatar * .5f);
        if (v.message.tag.bytes) {
            const float left = strip_text_left(v) + v.message.name_width + kStripChipPad * 1.5f;
            const float top = strip.top + kStripPad + 1;
            p.rounded({left, top, minimum(strip_text_right(v), left + v.message.tag_width + kStripChipPad * 2),
                       top + kStripLine - 2},
                      kDefaultTheme.surface, theme.scale.radius_sm);
        }
        const UiRect pill = strip_pill(v);
        const float icon_top = pill.top + (kStripPill - kStripPillIcon) * .5f, icon_left = pill.left + 8;
        p.rounded(pill, kDefaultTheme.base_lower, kStripPill * .5f)
            .icon(UiIcon::emoji, {icon_left, icon_top, icon_left + kStripPillIcon, icon_top + kStripPillIcon},
                  kDefaultTheme.text_secondary);
    }
#endif
    u32 last_view = ui_image_viewer_button_count;
    for (const u32 index : kToolbarOrder)
        if (view_group(index) && ui_rect_has_area(ui_image_viewer_button(v, index))) {
            last_view = index;
            break;
        }
    if (p && last_view != ui_image_viewer_button_count) {
        const auto b = ui_image_viewer_button(v, last_view);
        const float x = b.right + (kToolbarGap + kToolbarGroupGap) * .5f - .5f, inset = kToolbarGap - 2;
        p.fill({x, b.top + inset, x + 1, b.bottom - inset}, toolbar_theme.tokens.border.strong);
    }
    fade(paint, first, chrome_alpha(v));
    return p.end();
}
bool ui_image_viewer_paint_overlay(const UiImageViewer& v, const Theme& theme, PaintStream* paint) noexcept {
    if (!v.active) return true;
    UiPaint p{paint, theme};
    if (!p.clip(v.viewport)) return false;
    // A video page's stage is dark like the viewer; an audio page shows its state on the page itself.
    const Theme& ink_theme = v.page && v.page_info.kind == UiImageViewerPageKind::audio ? theme : kDefaultTheme;
    if (!v.video && v.media == UiImageViewerMedia::loading)
        p.spinner(state_box(v), ui_theme_color_alpha(ink_theme.text_primary, v.reveal), v.spinner_phase);
    else if ((!v.video || v.page) && v.media == UiImageViewerMedia::failed)
        p.icon(UiIcon::image_off, state_box(v), ui_theme_color_alpha(ink_theme.text_secondary, v.reveal));
    if (const auto retry = ui_image_viewer_button(v, ui_image_viewer_retry); ui_rect_has_area(retry)) {
        const auto handle = v.buttons[ui_image_viewer_retry];
        const bool focus = v.keyboard_focus && ui_widget_handle_equal(v.widgets.focused, handle);
        p.rounded_border(retry,
                         ui_widget_handle_equal(v.widgets.hovered, handle) ? theme.tokens.overlay.scrim_strong
                                                                           : theme.tokens.overlay.scrim_light,
                         focus ? theme.tokens.border.focus : theme.tokens.border.subtle, theme.scale.radius_sm,
                         focus ? 2.0f : 1.0f);
    }
    if (v.page && v.video && v.idle) {
        const UiRect art = page_art(v), stage = ui_rect_has_area(art) ? art : page_layout(v).player;
        if (p && !ui_video_play_affordance_paint(stage, stage, {}, theme, paint)) p.fail();
    }
    // The queue's current track: the equaliser on a scrim over its thumbnail.
    if (const u32 n = v.page && v.queue ? v.queue->current - 1u - v.queue->first : kUiImageViewerQueueRows;
        n < ui_image_viewer_queue_rows(v) && v.queue->current) {
        const auto tile = ui_image_viewer_queue_thumb(v, n);
        p.clip(ui_image_viewer_queue_body(v))
            .rounded(tile, theme.tokens.overlay.scrim_strong, theme.scale.radius_sm)
            .icon(UiIcon::audio_lines, ui_rect_shrink(tile, 10), kDefaultTheme.text_primary)
            .unclip();
    }
    const u32 first = paint->count;
    for (u32 i = ui_image_viewer_previous; p && v.item_count > 1 && i <= ui_image_viewer_next; ++i) {
        const auto button = ui_image_viewer_button(v, i);
        if (!ui_rect_has_area(button)) continue;
        const auto handle = v.buttons[i];
        const bool hover = ui_widget_handle_equal(v.widgets.hovered, handle);
        const bool pressed = hover && ui_widget_handle_equal(v.widgets.captured, handle);
        const bool focus = v.keyboard_focus && ui_widget_handle_equal(v.widgets.focused, handle);
        const float extent = 24, x = (button.left + button.right - extent) * .5f,
                    y = (button.top + button.bottom - extent) * .5f + (pressed ? 1 : 0);
        Color ink = ink_theme.text_primary;
        ink.alpha *= hover ? 1.0f : .86f;
        p.rounded_border(button, hover ? theme.tokens.overlay.scrim_strong : theme.tokens.overlay.scrim_light,
                         focus ? theme.tokens.border.focus : theme.tokens.border.subtle, ui_rect_width(button) * .5f,
                         focus ? 2.0f : 1.0f)
            .icon(i == ui_image_viewer_previous ? UiIcon::chevron_left : UiIcon::chevron_right,
                  {x, y, x + extent, y + extent}, ink);
    }
    fade(paint, first, v.reveal * v.chrome);
#if defined(MAICORD_TOUCH_SHELL)
    if (const UiRect panel = menu_panel(v); p && ui_rect_has_area(panel)) {
        static constexpr UiIcon kMenuIcons[]{UiIcon::download, UiIcon::forwarded, UiIcon::upload,
                                             UiIcon::external_link, UiIcon::direct_message};
        static_assert(sizeof(kMenuIcons) / sizeof(kMenuIcons[0]) == ui_image_viewer_menu_count);
        p.fill(v.viewport, Color{0, 0, 0, kMenuScrim})
            .rounded_border(panel, kDefaultTheme.base_lower, kDefaultTheme.surface, kMenuRadius, 1);
        for (u32 row = 0; p && row < ui_image_viewer_menu_count; ++row) {
            const UiRect r = ui_image_viewer_menu_row(v, row);
            if (!ui_rect_has_area(r)) continue;
            if (r.top > panel.top) p.fill({r.left, r.top, r.right, r.top + 1}, kDefaultTheme.surface);
            const float top = r.top + kMenuInset, left = r.left + kMenuInset;
            p.icon(kMenuIcons[row], {left, top, left + kMenuIcon, top + kMenuIcon}, kDefaultTheme.text_primary);
        }
    }
#endif
    return p.end();
}
bool ui_image_viewer_text_output(const UiImageViewer& v, const Theme& theme, UiTextOutput* out) noexcept {
    if (!v.active) return true;
    const float alpha = chrome_alpha(v);
    UiTextPen<UiTextClip::label> text{out, v.widgets, v.viewport};
    auto label = text.in(v.viewport);
    // The counter (and a page's title) ends where the leftmost toolbar button begins.
    float right = v.viewport.right - kToolbarInset;
    for (u32 i = 0; i < ui_image_viewer_button_count; ++i)
        if (const auto b = ui_image_viewer_button(v, i);
            ui_rect_has_area(b) && i != ui_image_viewer_previous && i != ui_image_viewer_next &&
            i != ui_image_viewer_retry)
            right = minimum(right, b.left - kToolbarInset);
    if (v.page && !v.fullscreen) {
        const float left = v.viewport.left + kPageTextLeft, top = v.viewport.top + kPageToolbarTop - 2;
        label(v.owner.handle, v.page_info.title, {left, top, right, top + 20}, theme.text_primary,
              text_style_bold);
        label(v.owner.handle, v.page_info.source, {left, top + 20, right, top + 36}, theme.text_secondary,
              text_style_subtext);
        const auto layout = page_layout(v);
        const auto audio = v.page_info.kind == UiImageViewerPageKind::audio
                               ? ui_audio_page_layout(layout.player, ui_theme_audio_style(v.theme_styles))
                               : UiAudioPageLayout{};
        if (ui_rect_has_area(audio.art)) {
            label(v.owner.handle, v.page_info.title, audio.title, theme.text_primary, text_style_bold, ui_text_center);
            label(v.owner.handle, v.page_info.source, audio.source, theme.text_secondary, text_style_subtext,
                  ui_text_center);
        }
        // The queue's heading, then each row's title over its artist, and its duration at the end; every row alike,
        // so the current track changes no text.
        if (v.queue && ui_rect_has_area(layout.queue)) {
            const auto& queue = *v.queue;
            // The heading names the playlist (the page's title) and where the queue is in it ("6 of 24").
            const float inset = layout.queue.left + kQueuePad * 2, end = layout.queue.right - kQueuePad * 2;
            const float title_end = end - (queue.position.bytes ? 72 : 0);
            label(v.owner.handle, v.page_info.title, {inset, layout.queue.top, title_end, layout.queue.top + kQueueHeading},
                  theme.text_primary, text_style_bold, ui_text_middle);
            label(v.owner.handle, queue.position, {title_end, layout.queue.top, end, layout.queue.top + kQueueHeading},
                  theme.text_secondary, text_style_subtext, ui_text_middle | ui_text_end);
            auto list = text.in(queue_body(layout));
            for (u32 n = 0, rows = ui_image_viewer_queue_rows(v); n < rows && queue.first + n < queue.count; ++n) {
                const auto row = queue_row(v, layout, n);
                const auto& item = queue.rows[n];
                const float left = row.left + kQueuePad * 2 + kQueueThumb;
                const float right = row.right - kQueuePad - (item.duration.bytes ? kQueueDuration : 0);
                list(v.owner.handle, item.title,
                     {left, row.top + kQueuePad, right,
                      item.detail.bytes ? row.top + kQueueRow * .5f : row.bottom - kQueuePad},
                     theme.text_primary, text_style_bold, ui_text_middle);
                list(v.owner.handle, item.detail, {left, row.top + kQueueRow * .5f, right, row.bottom - kQueuePad},
                     theme.text_secondary, text_style_subtext, ui_text_middle);
                list(v.owner.handle, item.duration, {right, row.top, row.right - kQueuePad, row.bottom},
                     theme.text_secondary, text_style_subtext, ui_text_middle | ui_text_end);
            }
        }
#if defined(MAICORD_TOUCH_SHELL)
    } else if (v.counter_bytes && v.touch) {
        const float top = v.viewport.top + v.safe.top + kTouchBarInset;
        label(v.owner.handle, Utf8View{v.counter, v.counter_bytes},
              {v.viewport.left + kTouchTarget * 3, top, v.viewport.right - kTouchTarget * 3, top + kTouchTarget},
              ui_theme_color_alpha(kDefaultTheme.text_primary, alpha),
              text_style_bold, ui_text_center | ui_text_middle);
#endif
    } else if (v.counter_bytes) {
        const UiRect row{v.viewport.left + kToolbarInset, v.viewport.top + kToolbarTop, right,
                         v.viewport.top + kToolbarTop + kToolbarTarget};
        if (ui_rect_has_area(row))
            label(v.owner.handle, Utf8View{v.counter, v.counter_bytes}, row,
                  ui_theme_color_alpha(kDefaultTheme.text_secondary, alpha));
    }
    // The caption spans the media column, so its edges match the media's. The touch presentation has none.
#if defined(MAICORD_TOUCH_SHELL)
    if (v.caption_bytes && !v.touch)
#else
    if (v.caption_bytes)
#endif
        label(v.owner.handle, Utf8View{v.caption, v.caption_bytes},
              {v.body.left, v.body.bottom, v.body.right, v.viewport.bottom},
              ui_theme_color_alpha(v.page ? theme.text_primary : kDefaultTheme.text_primary, alpha),
              text_style_subtext, ui_text_center);
#if defined(MAICORD_TOUCH_SHELL)
    if (v.touch && v.strip) {
        // The strip's header line (name, the tag in its chip, the time), its text, and React's label. An open menu's
        // scrim (the overlay) dims them with the paint.
        const Color primary = ui_theme_color_alpha(kDefaultTheme.text_primary, alpha),
                    secondary = ui_theme_color_alpha(kDefaultTheme.text_secondary, alpha);
        const auto& m = v.message;
        const UiRect strip = strip_rect(v);
        const float left = strip_text_left(v), end = strip_text_right(v), top = strip.top + kStripPad;
        auto line = text.in(strip);
        const auto put = [&](Utf8View value, UiRect r, const Color& color, u32 style, u32 mode) noexcept {
            if (value.bytes && ui_rect_has_area(r)) line(v.owner.handle, value, r, color, style, mode);
        };
        put(m.name, {left, top, minimum(end, left + m.name_width + 1), top + kStripLine}, primary, text_style_bold,
            ui_text_middle);
        float after = left + m.name_width;
        if (m.tag.bytes) {
            const float chip = after + kStripChipPad * 1.5f;
            put(m.tag, {chip + kStripChipPad, top, minimum(end, chip + kStripChipPad + m.tag_width + 1), top + kStripLine},
                primary, text_style_bold | text_style_subtext, ui_text_middle);
            after = chip + m.tag_width + kStripChipPad * 2;
        }
        put(m.time, {after + kStripChipPad * 2, top, end, top + kStripLine}, secondary, text_style_subtext,
            ui_text_middle);
        const float body = top + kStripLine + kStripTextGap;
        if (m.text_lines)
            put(m.text, {left, body, end, body + m.text_lines * kStripLine}, primary, 0, ui_text_wrap);
        const UiRect pill = strip_pill(v);
        put(utf8_literal("React"), {pill.left + 8 + kStripPillIcon + 6, pill.top, pill.right - 12, pill.bottom},
            secondary, text_style_bold | text_style_subtext, ui_text_middle);
    }
#endif
    if ((!v.video || v.page) && v.media == UiImageViewerMedia::failed) {
        const Theme& ink = v.page && v.page_info.kind == UiImageViewerPageKind::audio ? theme : kDefaultTheme;
        const auto box = state_box(v);
        label(v.owner.handle,
              v.page ? utf8_literal("Media unavailable") : utf8_literal("This image couldn't be loaded."),
              {v.body.left, box.bottom + kToolbarGap, v.body.right, box.bottom + kToolbarGap + kStateText},
              ui_theme_color_alpha(ink.text_secondary, v.reveal), text_style_subtext, ui_text_center);
        if (const auto retry = ui_image_viewer_button(v, ui_image_viewer_retry); ui_rect_has_area(retry))
            label(v.owner.handle, utf8_literal("Retry"), retry, kDefaultTheme.text_primary, text_style_subtext,
                  ui_text_center | ui_text_middle);
    }
    return text.ok();
}
#if defined(MAICORD_TOUCH_SHELL)
bool ui_image_viewer_menu_text_output(const UiImageViewer& v, const Theme&, UiTextOutput* out) noexcept {
    const UiRect panel = v.active ? menu_panel(v) : UiRect{};
    if (!ui_rect_has_area(panel)) return true;
    // Each row's label after its icon, its trailing inset the row's vertical gap.
    UiTextPen<UiTextClip::label> text{out, v.widgets, panel};
    constexpr char kMenuLabels[] = "Save\0Forward\0Share\0Open in Browser\0Jump to Message\0";
    static_assert(name_list_count(kMenuLabels) == ui_image_viewer_menu_count);
    NameList name{kMenuLabels};
    for (u32 row = 0; row < ui_image_viewer_menu_count; ++row, name.next())
        if (const UiRect r = ui_image_viewer_menu_row(v, row); ui_rect_has_area(r))
            text(v.owner.handle, name.name(), {r.left + kMenuText, r.top, r.right - kMenuInset, r.bottom},
                 kDefaultTheme.text_primary, 0, ui_text_middle);
    return text.ok();
}
#endif
} // namespace maicord
