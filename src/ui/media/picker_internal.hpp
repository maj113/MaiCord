#pragma once

#include "maicord/ui/media/picker.hpp"

namespace maicord {
struct Theme;
struct PaintStream;
struct UiTextOutput;
} // namespace maicord

namespace maicord::ui_media_picker_detail {

// Discord's sticker grid: at most 360 DIP wide it uses 80 DIP previews 4 DIP
// apart; every preview node adds 1 DIP padding.
constexpr float kStickerCompactWidth = 360, kStickerCompactScale = 80.f / 96, kStickerNodePadding = 1;
inline float clamped(float value, float low, float high) noexcept {
    return maximum(low, minimum(value, high));
}
// Range comparisons also reject NaN and infinities: every bound is finite.
inline bool bounded(float value, float low, float high) noexcept { return value >= low && value <= high; }
struct PickerLayout {
    UiRect panel, tabs, field, text, body, rail, footer;
    float cell_pitch, cell_width, cell_height, column_pitch, grid_left;
    u16 columns;
    bool masonry;
};
inline bool gallery(const UiMediaPickerScene& scene) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    return scene.variant == UiMediaPickerVariant::gallery;
#else
    (void)scene;
    return false;
#endif
}
// Leading list padding: none above sticky headers (Discord), the list inset
// above plain results and the gutter above GIFs (and the media sheet's tiles).
inline float content_top(const UiMediaPickerScene& scene) noexcept {
    const auto& m = scene.style.metrics;
    return scene.kind == UiMediaPickerKind::gif               ? m.gif_gutter
           : scene.source && scene.source->sections.count ? 0
                                                          : m.list_inset;
}
inline bool inline_results(const UiMediaPickerScene& scene) noexcept {
    return scene.variant == UiMediaPickerVariant::inline_results;
}
// The expression keyboard on a phone (and the reaction picker beside it), whose grid scrolls by a pose. The media sheet
// in the same place lays its grid out on each scroll (its own layout, picker_gallery.cpp).
inline bool keyboard(const UiMediaPickerScene& scene) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    return scene.sheet && !inline_results(scene) && scene.variant != UiMediaPickerVariant::gallery;
#else
    (void)scene;
    return false;
#endif
}
// The region whose rows the projection holds: the body, or the expression keyboard's band.
inline const UiRect& projected(const UiMediaPickerScene& scene) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    if (keyboard(scene)) return scene.band;
#endif
    return scene.body;
}
// The scroll axis: the inline GIF strip scrolls sideways, every other body down.
inline float body_extent(const UiMediaPickerScene& scene) noexcept {
    return inline_results(scene) && scene.kind == UiMediaPickerKind::gif ? ui_rect_width(scene.body)
                                                                        : ui_rect_height(scene.body);
}
// Where an item sits: its section, its row within the section and its column.
struct GridPosition {
    u32 section, row, column;
};
inline u32 section_first(const UiMediaPickerScene& scene, u32 section) noexcept {
    return scene.source->sections.count ? scene.source->sections[section].first : 0;
}
// Items shown in a section: collapsed sections show none.
inline u32 section_items(const UiMediaPickerScene& scene, u32 section) noexcept {
    if (!scene.source->sections.count) return scene.source->count;
    const auto& s = scene.source->sections[section];
    return s.expanded ? s.count : 0;
}

bool picker_layout(const UiMediaPickerStyle& style, const UiMediaPickerSource* source,
                   UiMediaPickerKind kind, UiMediaPickerVariant variant, bool back, UiRect viewport,
                   UiRect anchor, float preferred_width, PickerLayout* output) noexcept;
bool inline_layout(const UiMediaPickerStyle& style, const UiMediaPickerSource* source,
                   const UiMediaPickerContent& content, UiRect viewport, UiRect anchor,
                   PickerLayout* output) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// The expression keyboard's metrics (kUiPickerKeyboard*) and its layout filling `panel`.
UiMediaPickerStyle keyboard_style(const UiThemeMetrics& theme_metrics) noexcept;
bool keyboard_layout(const UiMediaPickerStyle& style, const UiMediaPickerSource* source, UiMediaPickerKind kind,
                     bool back, bool reaction, UiRect panel, float bar_inset, PickerLayout* output) noexcept;
// The backspace at the category bar's end (the bar's scrolling items are `rail`).
inline UiRect keyboard_backspace(const UiMediaPickerScene& scene) noexcept {
    return {scene.rail.right, scene.rail.top, scene.rail.right + kUiPickerKeyboardBar, scene.rail.bottom};
}
// Whether the grid at scroll_dips still shows from the projection laid out at projected_dips: the band covers the
// window and the same header pins at the top, unpushed.
bool keyboard_posed(const UiMediaPickerScene& scene) noexcept;
#endif
bool label_valid(const Utf8View& text) noexcept;
bool source_valid(const UiMediaPickerSource* source) noexcept;
float section_extent(const UiMediaPickerScene& scene, u32 index) noexcept;
u32 items_at(const UiMediaPickerScene& scene, float scroll, u32* items, u32 capacity) noexcept;
bool item_valid(const UiMediaPickerItem& item) noexcept;
UiMediaPickerTarget target(const UiMediaPickerScene& scene, UiWidgetHandle widget) noexcept;
void synchronize_focus(UiMediaPickerScene& scene) noexcept;
void refresh_footer(UiMediaPickerScene& scene) noexcept;
bool rebuild(UiMediaPickerScene& scene, bool reuse = false) noexcept;
bool grid_locate(const UiMediaPickerScene& scene, u32 index, GridPosition* position) noexcept;
u32 grid_step(const UiMediaPickerScene& scene, u32 index, i32 rows) noexcept;
// An item's offset and extent along the scroll axis; a zero extent when it is not shown.
struct ItemSpan {
    float top, height;
};
ItemSpan item_position(const UiMediaPickerScene& scene, u32 index) noexcept;
bool safe_rebuild(UiMediaPickerScene& scene) noexcept;
bool select_index(UiMediaPickerScene& scene, u32 index, ItemSpan span) noexcept;
bool select_available(UiMediaPickerScene& scene, u32 first, i32 direction) noexcept;
u32 masonry_step(const UiMediaPickerScene& scene, u32 index, i32 horizontal, i32 vertical) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// The media sheet (picker_gallery.cpp): its layout filling the viewport, the room under its last row (above the
// floating bar), its controls (the bar's buttons, Send and the notice, each with its target index), its paint under
// and over the thumbnails and its text.
bool gallery_layout(const UiMediaPickerContent& content, UiRect viewport, PickerLayout* output) noexcept;
float gallery_tail(const UiMediaPickerScene& scene) noexcept;
struct GalleryControl {
    UiRect rectangle;
    u32 index;
    Utf8View label;
};
u32 gallery_controls(const UiMediaPickerScene& scene, GalleryControl (&out)[kUiMediaPickerBarCapacity + 2]) noexcept;
bool gallery_paint(const UiMediaPickerScene& scene, const Theme& theme, PaintStream* paint) noexcept;
bool gallery_paint_foreground(const UiMediaPickerScene& scene, const Theme& theme, PaintStream* paint) noexcept;
bool gallery_text(const UiMediaPickerScene& scene, const Theme& theme, UiTextOutput* output) noexcept;
// The bar's buttons: at most kUiMediaPickerBarCapacity, valid labels and icons. A photo's corner radius.
bool gallery_content_valid(const UiMediaPickerContent& content) noexcept;
float gallery_radius() noexcept;
#else
constexpr bool gallery_content_valid(const UiMediaPickerContent&) noexcept { return true; }
#endif
} // namespace maicord::ui_media_picker_detail
