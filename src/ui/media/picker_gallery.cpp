// The media sheet (UiMediaPickerVariant::gallery): the composer's add button on a phone, in the keyboard's place, as
// Discord Android has it. Under the drag handle a notice when the photo access is not full, then a four-column grid of
// rounded square tiles (the camera tile first, then the recent photos and videos, cover-fitted, an attached one with
// a check) running under a floating rounded bar of icon-over-label buttons, centred; Send with the attachments' count
// right of the bar while the sheet covers the composer's Send. Touch shell only; the sizes are the touch table's
// (touch_table.hpp).
#if defined(MAICORD_TOUCH_SHELL)
#include "picker_internal.hpp"
#include "maicord/ui/kit/scene_kit.hpp"
#include "maicord/ui/theme/touch_table.hpp"
#include "maicord/ui/widgets/icon.hpp"

namespace maicord::ui_media_picker_detail {
namespace {

// The grid: 4 DIP between tiles, 12 at the sides, four columns (more where 120 DIP tiles fit). The notice: 44 high
// under the handle. The bar: 64 high over the navigation bar (bar_inset) by a card's margin, 68 for each button and 6
// at its ends (Discord's: five buttons 353 wide), centred whatever else shows, at most the sheet's width less a card's
// margin at each side; Send a 56 circle a card's margin in from the sheet's right, level with the bar, its count on a
// 20 circle. An attached photo's check: a 24 circle 6 inside its top right corner; a video's duration on a pill.
constexpr float kGap = 4, kNotice = 44, kBar = 64, kBarButton = 68, kBarEnd = 6, kSend = 56, kCount = 20, kBadge = 24,
                kInset = 6;
constexpr float kDuration = 20;

struct BarGeometry {
    UiRect bar, send;
};
BarGeometry bar_geometry(const UiMediaPickerScene& scene) noexcept {
    const float bottom = scene.panel.bottom - scene.bar_inset - kUiTouchCardMargin, top = bottom - kBar;
    const float room = ui_rect_width(scene.panel) - 2 * kUiTouchCardMargin;
    const float width = minimum(room, kBarButton * static_cast<float>(scene.content->bar.count) + 2 * kBarEnd);
    const float left = (scene.panel.left + scene.panel.right - width) * .5f;
    const float right = scene.panel.right - kUiTouchCardMargin;
    const float middle = (top + bottom) * .5f;
    const UiRect send = scene.content->send ? UiRect{right - kSend, middle - kSend * .5f, right, middle + kSend * .5f}
                                            : UiRect{};
    return {{left, top, left + width, bottom}, send};
}
UiRect bar_button(const UiRect& bar, u32 index, u32 count) noexcept {
    const float width = (ui_rect_width(bar) - 2 * kBarEnd) / static_cast<float>(count), left = bar.left + kBarEnd;
    return {left + width * static_cast<float>(index), bar.top, left + width * static_cast<float>(index + 1),
            bar.bottom};
}
UiRect badge_of(const UiRect& r) noexcept {
    return {r.right - kInset - kBadge, r.top + kInset, r.right - kInset, r.top + kInset + kBadge};
}
UiRect duration_of(const UiRect& r) noexcept {
    return {r.right - kInset - kDuration * 2.5f, r.bottom - kInset - kDuration, r.right - kInset, r.bottom - kInset};
}
UiRect count_of(const UiRect& send) noexcept {
    return {send.right - kCount + 4, send.top - 4, send.right + 4, send.top - 4 + kCount};
}
// Where a tile's text shows: the grid, less the floating bar's row where the text would fall on the bar's plate or on
// Send (the text draws over every plate); the bar's plate and Send cover the tiles' other marks themselves.
UiRect marked(const UiMediaPickerScene& scene, const BarGeometry& geometry, const UiRect& mark) noexcept {
    const auto under = [&](const UiRect& plate) noexcept {
        return ui_rect_has_area(plate) && mark.right > plate.left && mark.left < plate.right &&
               mark.bottom > plate.top;
    };
    const bool covered = under(geometry.bar) || under(geometry.send);
    return {scene.body.left, scene.body.top, scene.body.right,
            covered ? minimum(scene.body.bottom, geometry.bar.top) : scene.body.bottom};
}
// "1" to "10" (the attachments' most), from one string.
Utf8View number(u32 value) noexcept {
    static constexpr char kNumbers[] = "12345678910";
    value = minimum<u32>(maximum<u32>(value, 1), 10);
    return {kNumbers + value - 1, value == 10 ? 2u : 1u};
}

} // namespace

bool gallery_layout(const UiMediaPickerContent& content, UiRect viewport, PickerLayout* output) noexcept {
    const float width = ui_rect_width(viewport);
    if (width < 240 || ui_rect_height(viewport) < 160) return false;
    PickerLayout layout{};
    layout.panel = viewport;
    const float top = viewport.top + kUiTouchSheetContentTop;
    const float notice = content.status.bytes ? kNotice : 0;
    layout.tabs = layout.field = layout.text = layout.rail = {viewport.left, top, viewport.left, top};
    layout.footer = {viewport.left + kUiTouchSheetPadding, top, viewport.right - kUiTouchSheetPadding, top + notice};
    layout.body = {viewport.left, top + notice, viewport.right, viewport.bottom};
    const float grid = width - kUiTouchRowPadding * 2;
    const u32 columns = maximum(4u, static_cast<u32>((grid + kGap) / (120 + kGap)));
    layout.columns = static_cast<u16>(columns);
    layout.cell_width = layout.cell_height = (grid - kGap * static_cast<float>(columns - 1)) / static_cast<float>(columns);
    layout.cell_pitch = layout.column_pitch = layout.cell_width + kGap;
    layout.grid_left = layout.body.left + kUiTouchRowPadding;
    *output = layout;
    return true;
}

float gallery_tail(const UiMediaPickerScene& scene) noexcept {
    return kBar + kUiTouchCardMargin * 2 + scene.bar_inset;
}

float gallery_radius() noexcept { return kUiTouchTileRadius; }

bool gallery_content_valid(const UiMediaPickerContent& content) noexcept {
    if (content.bar.count > kUiMediaPickerBarCapacity || (content.bar.count && !content.bar.data))
        return false;
    for (u32 i = 0; i < content.bar.count; ++i)
        if (!label_valid(content.bar[i].label) || content.bar[i].icon >= static_cast<u8>(UiIcon::count))
            return false;
    return true;
}

u32 gallery_controls(const UiMediaPickerScene& scene, GalleryControl (&out)[kUiMediaPickerBarCapacity + 2]) noexcept {
    const auto geometry = bar_geometry(scene);
    const auto bar = scene.content->bar;
    u32 count = 0;
    for (u32 i = 0; i < bar.count; ++i)
        out[count++] = {bar_button(geometry.bar, i, static_cast<u32>(bar.count)), i, bar[i].label};
    if (scene.content->send)
        out[count++] = {geometry.send, static_cast<u32>(bar.count), utf8_literal("Send")};
    if (ui_rect_has_area(scene.footer))
        out[count++] = {scene.footer, kUiMediaPickerGalleryNotice, scene.content->status};
    return count;
}

// The plate and its handle, then under each tile its fill: the camera tile's raised surface and a photo camera (drawn
// here, on Lucide's 24-unit grid: the icon pack has none, and the desktop's stays as it is), a photo's placeholder (the
// renderer draws the thumbnail over it).
bool gallery_paint(const UiMediaPickerScene& scene, const Theme& theme, PaintStream* paint) noexcept {
    const auto colors = ui_touch_table_colors(theme);
    const auto& panel = scene.panel;
    UiPaint p{paint, theme};
    // The bottom corners fall below the window: only the top ones round.
    p.use<ui_touch_ground_paint>(UiRect{panel.left, panel.top, panel.right, panel.bottom + kUiTouchSheetRadius}, theme,
                                 kUiTouchSheetRadius);
    const float middle = (panel.left + panel.right) * .5f;
    p.rounded({middle - kUiTouchHandleWidth * .5f, panel.top + kUiTouchHandleTop, middle + kUiTouchHandleWidth * .5f,
               panel.top + kUiTouchHandleTop + kUiTouchHandleHeight},
              colors.handle, kUiTouchHandleHeight * .5f)
        .clip(scene.body);
    const float unit = kUiTouchTileGlyph * 1.5f / 24;
    for (u32 i = 0; p && i < scene.cell_count; ++i) {
        const auto& cell = scene.projection->cells[i];
        const auto r = cell.rectangle;
        const bool camera = cell.item.kind == UiMediaPickerItemKind::category;
        p.rounded(r, camera ? colors.tile : colors.card, kUiTouchTileRadius);
        if (camera) {
            const float x = (r.left + r.right) * .5f - 12 * unit, y = (r.top + r.bottom) * .5f - 12 * unit;
            const auto at = [&](float l, float t, float rr, float b) noexcept {
                return UiRect{x + l * unit, y + t * unit, x + rr * unit, y + b * unit};
            };
            p.rounded_border(at(8, 3, 16, 8), colors.tile, colors.muted, unit, 2 * unit)
                .rounded_border(at(2, 6, 22, 20), colors.tile, colors.muted, 3 * unit, 2 * unit)
                .rounded_border(at(8, 9, 16, 17), colors.tile, colors.muted, 4 * unit, 2 * unit);
        }
    }
    return p.unclip().end();
}

// Over the thumbnails: an attached photo's check, the accent's on a white circle (an unselected photo shows no mark, as
// Discord's), and a video's duration pill; then the floating bar's plate and icons, and Send.
bool gallery_paint_foreground(const UiMediaPickerScene& scene, const Theme& theme, PaintStream* paint) noexcept {
    const auto colors = ui_touch_table_colors(theme);
    const Color white = kDefaultTheme.text_primary;
    UiPaint p{paint, theme};
    const auto geometry = bar_geometry(scene);
    p.clip(scene.body);
    for (u32 i = 0; p && i < scene.cell_count; ++i) {
        const auto& cell = scene.projection->cells[i];
        if (cell.item.kind != UiMediaPickerItemKind::photo) continue;
        if (cell.item.badge) {
            const UiRect badge = badge_of(cell.rectangle);
            p.rounded(badge, white, kBadge * .5f)
                .icon(UiIcon::check, ui_rect_shrink(badge, 4), theme.tokens.emphasis.fill);
        }
        if (cell.item.detail.bytes)
            p.rounded(duration_of(cell.rectangle), theme.tokens.overlay.scrim_strong, kDuration * .5f);
    }
    p.unclip();
    const auto bar = scene.content->bar;
    // The plate stands on the sheet's ground: on a gradient theme the card fill alone lets the photos show through.
    p.use<ui_touch_ground_paint>(geometry.bar, theme, kUiTouchSheetRadius);
    p.rounded_border(geometry.bar, colors.card, colors.divider, kUiTouchSheetRadius, 1);
    for (u32 i = 0; p && i < bar.count; ++i) {
        const auto r = bar_button(geometry.bar, i, static_cast<u32>(bar.count));
        const float x = (r.left + r.right - kUiTouchTileGlyph) * .5f, y = r.top + 10;
        p.icon(static_cast<UiIcon>(bar[i].icon), {x, y, x + kUiTouchTileGlyph, y + kUiTouchTileGlyph}, colors.label);
    }
    if (scene.content->send) {
        const auto& send = geometry.send;
        const float x = (send.left + send.right - kUiTouchTileGlyph) * .5f;
        const float y = (send.top + send.bottom - kUiTouchTileGlyph) * .5f;
        p.rounded(send, theme.tokens.emphasis.fill, kSend * .5f)
            .icon(UiIcon::send, {x, y, x + kUiTouchTileGlyph, y + kUiTouchTileGlyph}, white)
            .rounded(count_of(send), white, kCount * .5f);
    }
    return p.end();
}

bool gallery_text(const UiMediaPickerScene& scene, const Theme& theme, UiTextOutput* output) noexcept {
    const auto colors = ui_touch_table_colors(theme);
    const Color white = kDefaultTheme.text_primary;
    // The tiles' text stops at the floating bar's top where the bar or Send would show it over their plates.
    const auto geometry = bar_geometry(scene);
    UiTextPen text{output, scene.widgets, scene.panel, scene.body};
    text(scene.root, scene.content->status, scene.footer, colors.muted, text_style_subtext,
         ui_text_wrap | ui_text_middle);
    for (u32 i = 0; i < scene.cell_count; ++i) {
        const auto& cell = scene.projection->cells[i];
        const auto r = cell.rectangle;
        if (cell.item.kind != UiMediaPickerItemKind::photo) continue;
        const UiRect duration = duration_of(r), region = marked(scene, geometry, duration); // the pen keeps a reference
        UiTextPen tile_text{output, scene.widgets, scene.panel, region};
        tile_text(cell.widget, cell.item.detail, duration, white, text_style_subtext,
                  ui_text_center | ui_text_middle | ui_text_in_body);
        if (!tile_text.ok()) return false;
    }
    const auto bar = scene.content->bar;
    for (u32 i = 0; i < bar.count; ++i) {
        const auto r = bar_button(geometry.bar, i, static_cast<u32>(bar.count));
        text(scene.root, bar[i].label, {r.left, r.top + 36, r.right, r.bottom - 6}, colors.label, text_style_subtext,
             ui_text_center | ui_text_middle);
    }
    if (scene.content->send)
        text(scene.root, number(scene.content->send), count_of(geometry.send), theme.tokens.emphasis.fill,
             text_style_bold | text_style_subtext, ui_text_center | ui_text_middle);
    return text.ok();
}

} // namespace maicord::ui_media_picker_detail
#endif
