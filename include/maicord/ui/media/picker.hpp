#pragma once
#include "maicord/ui/text/edit_field.hpp"
#include "maicord/ui/layout/surface_geometry.hpp"
#include "maicord/ui/core/widget_storage.hpp"
#include "maicord/ui/layout/scrollbar.hpp"
#include "maicord/ui/text/style.hpp"
#include "maicord/ui/core/cursor.hpp"

namespace maicord {
// Visible cells bound the widest pane: a wider request shrinks to the columns
// that fit (about 1600 DIP of Emoji).
inline constexpr u32 kUiMediaPickerVisibleCells = 256;
inline constexpr u32 kUiMediaPickerVisibleSections = 24;
inline constexpr u32 kUiMediaPickerWidgetCapacity = kUiMediaPickerVisibleCells + 64;
inline constexpr u32 kUiMediaPickerMaximumSections = 272;
// Holds every custom emoji the chat state can (131,072) plus Unicode and preferences.
inline constexpr u32 kUiMediaPickerMaximumItems = 262'144;
// Discord's expression picker is 498 DIP wide with a flat 48 DIP category rail
// and 486 high. The rail and the inspector bar are inset cards with an 8 DIP
// gap around them, so the panel is 16 DIP wider (the grid keeps its nine
// 48 DIP emoji columns at the minimum width).
inline constexpr float kUiMediaPickerWidth = 498 + kUiFloatingSurfaceInset * 2;
inline constexpr float kUiMediaPickerHeight = 486;
// The reaction emoji popout: the standalone emoji picker, 514 x 440, left of
// its control with the popout's 8 DIP spacing.
inline constexpr float kUiMediaPickerReactionWidth = 498 + kUiFloatingSurfaceInset * 2;
inline constexpr float kUiMediaPickerReactionHeight = 440;
// Value-owned DIP metrics: geometry and presentation consume the same snapshot.
// Grid cells are fixed: a wider pane fits more columns, never larger cells.
struct UiMediaPickerMetrics {
    float panel_width, panel_height, viewport_inset, anchor_gap;
    // header_gap separates the tabs, search field and body.
    float padding, gap, content_inset, tab_height, tab_max_width, header_gap;
    float search_height, footer_height, section_height, rail_width, rail_pitch;
    // A Unicode category's rail pitch (Discord's 34 DIP), the inset of an inline sticker row's art and text, and
    // the side of the inline results' paging arrows and spinner.
    float category_pitch, inline_inset, inline_arrow;
    // card_gap: the space around the rail and inspector cards inside the panel.
    float card_gap;
    // list_inset: the grid's leading padding; the scrollbar gutter trails it.
    float scrollbar_gutter, list_inset;
    // Emoji art (large once the drawer is emoji_extent wider than its
    // minimum) with emoji_padding on every side.
    float emoji_extent, emoji_large_extent, emoji_padding;
    // Sticker art and the least gap between stickers; rows spread the rest.
    float sticker_extent, sticker_gap;
    // GIF masonry: desired column width, gutter, landing category height.
    float gif_target_width, gif_gutter, gif_category_height;
    // footer_art: the hover footer's preview.
    float icon_extent, text_inset, rail_inset, footer_art;
};
struct UiMediaPickerStyle {
    UiMediaPickerMetrics metrics;
    float panel_radius, control_radius, edit_radius, selection_width, category_opacity;
};
// The theme's paddings and radii shape the picker; the rest are the picker's own sizes.
constexpr UiMediaPickerStyle ui_media_picker_style(const UiThemeMetrics& theme_metrics) noexcept {
    UiMediaPickerStyle style{};
    auto& m = style.metrics;
    m.panel_width = kUiMediaPickerWidth;
    m.panel_height = kUiMediaPickerHeight;
    m.viewport_inset = kUiFloatingSurfaceInset;
    m.anchor_gap = kUiAutocompleteGap;
    // Discord: 16 DIP header padding, 30 DIP tabs, 12 DIP header gaps.
    m.padding = kUiFloatingSurfaceInset * 2;
    m.gap = theme_metrics.menu_gap;
    m.content_inset = kUiFloatingSurfaceInset * 2;
    m.tab_height = theme_metrics.menu_compact_height - 2;
    m.tab_max_width = kUiMediaControlHeight * 2;
    m.header_gap = theme_metrics.menu_padding * 2;
    m.search_height = kUiMediaControlHeight;
    // Inspector bar 48, section heading 32, category list 48 with 40 DIP items.
    m.footer_height = kUiMediaControlHeight + kUiFloatingSurfaceInset;
    m.section_height = theme_metrics.menu_compact_height;
    m.rail_width = kUiMediaControlHeight + kUiFloatingSurfaceInset;
    m.rail_pitch = kUiMediaControlHeight;
    m.category_pitch = m.rail_pitch - theme_metrics.menu_padding;
    m.inline_inset = theme_metrics.composer_padding;
    m.inline_arrow = theme_metrics.menu_compact_height;
    m.card_gap = kUiFloatingSurfaceInset;
    m.scrollbar_gutter = kUiFloatingSurfaceInset;
    m.list_inset = kUiFloatingSurfaceInset;
    // Medium (40) and large (48) emoji with 4 DIP padding.
    m.emoji_extent = kUiMediaControlHeight;
    m.emoji_large_extent = kUiMediaControlHeight + kUiFloatingSurfaceInset;
    m.emoji_padding = theme_metrics.composer_padding;
    // 96 DIP sticker previews at least 12 DIP apart.
    m.sticker_extent = kUiMediaControlHeight * 2 + kUiFloatingSurfaceInset * 2;
    m.sticker_gap = theme_metrics.menu_padding * 2;
    // 200 DIP desired GIF columns, 12 DIP gutters, 110 DIP category tiles.
    m.gif_target_width = kUiMediaControlHeight * 5;
    m.gif_gutter = theme_metrics.menu_padding * 2;
    m.gif_category_height = kUiMediaControlHeight * 2 + theme_metrics.menu_compact_height - 2;
    m.icon_extent = theme_metrics.menu_icon;
    m.text_inset = theme_metrics.composer_padding;
    m.rail_inset = theme_metrics.composer_padding;
    m.footer_art = kUiMediaControlTarget;
    // The corner of a search menu: the edit radius plus the menu padding.
    style.panel_radius = theme_metrics.edit_radius + theme_metrics.menu_padding;
    style.control_radius = theme_metrics.control_radius;
    style.edit_radius = theme_metrics.edit_radius;
    style.selection_width = 1.5f;
    style.category_opacity = kUiMediaHoverOpacity;
    return style;
}
// The reaction popout is the emoji picker without the tab selector, at the
// popout size and spacing; every other metric is shared.
constexpr UiMediaPickerStyle ui_media_picker_reaction_style(const UiThemeMetrics& theme_metrics) noexcept {
    auto style = ui_media_picker_style(theme_metrics);
    style.metrics.panel_width = kUiMediaPickerReactionWidth;
    style.metrics.panel_height = kUiMediaPickerReactionHeight;
    style.metrics.anchor_gap = 8;
    return style;
}
// Inline results float like the composer's other autocomplete popups: the
// menu corner radius, 8 DIP above their anchor.
constexpr UiMediaPickerStyle ui_media_picker_inline_style(const UiThemeMetrics& theme_metrics) noexcept {
    auto style = ui_media_picker_style(theme_metrics);
    style.panel_radius = theme_metrics.menu_radius;
    style.metrics.anchor_gap = kUiFloatingSurfaceInset;
    return style;
}
// The composer's inline /gif and /sticker results, drawn above the composer: a
// heading, then one row of GIF tiles 150 DIP high (scrolled sideways, with
// paging arrows) or a list of at most eight 40 DIP stickers with their names
// and packs.
inline constexpr float kUiInlineResultsGifExtent = 150;
inline constexpr float kUiInlineResultsStickerExtent = kUiMediaControlHeight;
inline constexpr u32 kUiInlineResultsStickerLimit = 8;
// Rows and tiles pad their art by 8 DIP (stickers 4 DIP vertically); the
// heading adds 4 DIP above and below its 18 DIP line; the paging arrows are
// 32 DIP squares 8 DIP inside the strip's ends.
inline constexpr float kUiInlineResultsPadding = kUiFloatingSurfaceInset;
inline constexpr float kUiInlineResultsHeadingHeight = kUiFloatingSurfaceInset * 3 + 18;
#if defined(MAICORD_TOUCH_SHELL)
// The expression keyboard on a phone, in the soft keyboard's place (Discord Android's, DiscordMobileRef.md §2.4,
// measured on the owner's capture at 411 DIP; the grid from Discord's emoji picker list, PhoenixRE.md §2.3): under the
// sheet's handle (touch_table.hpp) a segmented control 42 high 16 below the panel's top, its selected segment 4 inside
// it, and a search field 40 high 8 below it, both 8 from the sides; the grid's 40-DIP section headings over 33-DIP
// emoji, rows 41 apart, as many columns as 41-DIP steps fit in the width less 8 at each side and an 8-DIP margin,
// spread across the width less 12 at each side; along the bottom, over the navigation bar, a category bar 40 high
// whose items are 40 apart, a backspace at its end. A locked emoji keeps its place under a 20 % shade and a 16-DIP lock
// at its centre.
inline constexpr float kUiPickerKeyboardSide = 8, kUiPickerKeyboardTop = 16, kUiPickerKeyboardSegment = 42;
inline constexpr float kUiPickerKeyboardSegmentInset = 4, kUiPickerKeyboardSearch = 40, kUiPickerKeyboardHeading = 40;
inline constexpr float kUiPickerKeyboardEmoji = 33, kUiPickerKeyboardEmojiMargin = 8, kUiPickerKeyboardList = 12;
inline constexpr float kUiPickerKeyboardEmojiPitch = kUiPickerKeyboardEmoji + kUiPickerKeyboardEmojiMargin;
inline constexpr float kUiPickerKeyboardBar = 40, kUiPickerKeyboardLockShade = .2f, kUiPickerKeyboardLock = 16;
// The rows of Unicode emoji the band holds at most at a phone's 3.5x (kUiPickerKeyboardGlyphDpi): their colour glyphs
// (162 at 26 SP: 5.6 MB of the 16 MB colour atlas) all fit beside the page's other text, so a text build never evicts
// its own glyphs. A glyph's tile shrinks with the square of the density, so a lower density holds more rows (the host
// gives the scene its glyph_rows).
inline constexpr u32 kUiPickerKeyboardGlyphRows = 18, kUiPickerKeyboardGlyphDpi = 336;
#endif
enum class UiMediaPickerKind : u8 { gif, sticker, emoji };
enum class UiMediaPickerItemKind : u8 {
    category,
    gif,
    sticker,
    emoji,
    // The media sheet's photos and videos (gallery variant): local thumbnails, cover-fitted.
    photo
};
enum class UiMediaPickerPhase : u8 { loading, ready, empty, failed };
enum class UiMediaPickerAction : u8 {
    none,
    tab,
    edit,
    back,
    item,
    category,
    section,
    section_jump,
    favorite,
    // The inline GIF strip's paging arrows (toward its start or its end).
    page_back,
    page_forward,
#if defined(MAICORD_TOUCH_SHELL)
    // The expression keyboard's backspace: deletes before the composer's caret.
    backspace,
    // The media sheet's controls by the target's source_index: a floating bar button (from 0), its Send button (the
    // bar's count) or the notice (kUiMediaPickerGalleryNotice).
    bar
#endif
};
#if defined(MAICORD_TOUCH_SHELL)
inline constexpr u32 kUiMediaPickerGalleryNotice = 0xffff;
// A floating bar button of the media sheet: its label under its icon (a UiIcon).
struct UiMediaPickerBarButton {
    Utf8View label;
    u8 icon;
};
inline constexpr u32 kUiMediaPickerBarCapacity = 4;
#endif
constexpr u8 ui_media_picker_tab_bit(UiMediaPickerKind kind) noexcept {
    return static_cast<u8>(1u << static_cast<u8>(kind));
}
// The catalog owns all strings and asset URLs. These bounded projections borrow
// its bank only while the source revision is current. IDs are owner-generated
// monotonic tokens; provider IDs and URL hashes are not identities.
struct UiMediaPickerItem {
    u64 id, asset_id;
    Utf8View label, detail;
    u32 variant, width, height;
    u32 regional_flag;
    UiMediaPickerItemKind kind;
    bool enabled;
    u16 asset_flags;
    // Favorite is the last confirmed owner state; pending/failed never predict
    // a successful mutation. Only enabled, favoritable GIF records expose it.
    bool favoritable, favorite, favorite_pending, favorite_failed;
    Utf8View glyph;
    // Inline sticker rows: the client's "Similar to: <match>" line under the
    // name when a tag, pack or server name matched instead of the name.
    Utf8View note;
#if defined(MAICORD_TOUCH_SHELL)
    // The media sheet (gallery variant): a photo's badge, its place among the attachments (0: not attached; the sheet
    // checks an attached photo), and the camera tile's icon (a UiIcon).
    u8 badge, icon;
#endif
};
// A custom emoji or a sticker this account cannot use here (it needs Nitro, or
// a sticker's server lost it) keeps its art under a lock. Its footer explains
// why on hover; it never activates (the expression keyboard's tap asks its
// host, which says why).
inline bool ui_media_picker_item_locked(const UiMediaPickerItem& item) noexcept {
    return !item.enabled && item.asset_id &&
           (item.kind == UiMediaPickerItemKind::sticker || item.kind == UiMediaPickerItemKind::emoji);
}
enum class UiMediaPickerSectionVisual : u8 {
    generic,
    recent,
    favorite,
    people,
    nature,
    food,
    activity,
    travel,
    objects,
    symbols,
    flags,
    guild,
    // A sticker pack: its cover sticker's catalog preview (asset_id,
    // icon_variant as its generation, asset_flags).
    media
};
// Category rail and section artwork are emoji glyphs, never icons. Guild
// sections show their server icon and sticker packs their cover sticker;
// either falls back to the name's initials.
Utf8View ui_media_picker_section_glyph(UiMediaPickerSectionVisual) noexcept;
// expression: the GIF/Sticker/Emoji picker above the composer.
// reaction: the same emoji picker without the tab selector, beside the anchor
// (a message's Add Reaction control).
// inline_results: the composer's /gif or /sticker results row (no tabs,
// search field, rail or footer), the anchor's width directly above it.
// gallery (touch shell): the composer's media sheet: a GIF-kind source of action tiles (categories) and photos,
// a notice (the content's status) over a dense square grid, no tabs, search field, rail or footer.
enum class UiMediaPickerVariant : u8 { expression, reaction, inline_results, gallery };
// Owners set the first five fields positionally; the others follow largest last so that nothing pads the record.
struct UiMediaPickerSection {
    u64 id;
    u32 first, count;
    Utf8View label;
    bool expanded;
    UiMediaPickerSectionVisual visual;
    bool icon_animated;
    u16 asset_flags;
    u32 icon_variant;
    u64 guild_id;
    u64 asset_id;
};
struct UiMediaPickerSource {
    void* context;
    u64 account_scope, query_generation;
    u32 count, revision;
    ConstSlice<UiMediaPickerSection> sections;
    bool (*resolve)(void*, u32, UiMediaPickerItem*) noexcept;
};
struct UiMediaPickerContent {
    UiEditView edit;
    Utf8View placeholder, status;
    u64 account_scope, query_generation;
    u32 revision;
    UiMediaPickerKind kind;
    UiMediaPickerPhase phase;
    u8 available_tabs;
    bool back;
    UiMediaPickerVariant variant;
    // Inline results: "<kind> matching <query>", the bytes from heading_plain
    // on drawn bold.
    Utf8View heading;
    u32 heading_plain;
#if defined(MAICORD_TOUCH_SHELL)
    // The media sheet: its floating bar's buttons, and how many attachments its Send button sends (0: no Send).
    ConstSlice<UiMediaPickerBarButton> bar;
    u32 send;
#endif
};
struct UiMediaPickerTarget {
    u64 account_scope, query_generation, item_id;
    u32 source_revision, source_index, scene_generation;
    UiMediaPickerAction action;
    UiMediaPickerKind tab;
};
bool ui_media_picker_target_equal(UiMediaPickerTarget, UiMediaPickerTarget) noexcept;
struct UiMediaPickerCell {
    UiMediaPickerItem item;
    UiRect rectangle, clip;
    UiWidgetHandle widget;
    u32 source_index;
};
struct UiMediaPickerSectionSlot {
    UiRect rectangle;
    UiWidgetHandle widget;
    u16 section_index;
};
enum class UiMediaPickerFit : u8 { cover, contain };
struct UiMediaPickerMediaSlot {
    UiMediaPickerTarget target;
    UiWidgetReference owner;
    u64 asset_id;
    UiRect rectangle, clip;
    float radius;
    float opacity;
    u32 variant, width, height;
    UiMediaPickerFit fit;
    u16 asset_flags;
    UiMediaPickerItemKind kind;
    u32 regional_flag;
};
// A server icon (guild_id) or a catalog preview (asset_id, variant, asset_flags).
struct UiMediaPickerRailMediaSlot {
    UiMediaPickerTarget target;
    UiWidgetReference owner;
    u64 guild_id;
    u32 variant;
    bool animated;
    UiRect rectangle, clip;
    float radius;
    u64 asset_id;
    u16 asset_flags;
};
struct UiMediaPickerProjection {
    UiMediaPickerCell cells[kUiMediaPickerVisibleCells];
    UiMediaPickerSectionSlot headers[kUiMediaPickerVisibleSections], rail[kUiMediaPickerVisibleSections];
    struct WidgetTarget {
        u32 source_index;
        u16 section_index;
        UiMediaPickerAction action;
        UiMediaPickerKind tab;
    } targets[kUiMediaPickerWidgetCapacity];
};
struct UiMediaPickerTile {
    float top, height;
    u16 column;
    // Category tiles keep a fixed height; media scale with the column width.
    bool fixed;
    float aspect;
    // Inline strips place tiles left to right at a fixed height instead.
    float left, width;
};
struct UiMediaPickerScene {
    UiFixedWidgetStorageOwner storage;
    UiWidgetManager widgets;
    UiMediaPickerProjection* projection;
    const UiMediaPickerSource* source;
    const UiMediaPickerContent* content;
    UiRect viewport, panel, tabs, field, text, body, rail, footer;
    UiMediaPickerStyle style;
    // Borrowed apply-time bank (null: the default metrics); the host sets it before each update.
    const UiResolvedThemeStyles* theme_styles;
    UiWidgetHandle root, edit, back, tab_widgets[3];
    UiMediaPickerTarget pressed;
    u64 account_scope, query_generation;
    u32 source_revision, content_revision, generation, revision, selected_index;
    u32 cell_count, header_count, rail_count;
    // Grid: fixed cell_width, column_pitch apart from grid_left; rows are
    // cell_pitch apart. Masonry GIF views place tiles instead.
    float scroll_dips, rail_scroll_dips, content_height, cell_pitch;
    float cell_width, cell_height, column_pitch, grid_left;
    // The pinned section header's bottom; cells clip below it.
    float pinned_bottom, rail_extent;
    u16 columns;
    // GIF masonry: one tile per item, laid out when the source revision or
    // column geometry changes. Owned; grows only past its committed count.
    UiMediaPickerTile* tiles;
    u32 tile_capacity, tile_count, tile_source_revision;
    float tile_width, tile_tallest, tile_extent;
    // The previous visible cells, kept across a rebuild so cells that stay in
    // view keep their resolved items. Owned; grows only past its capacity.
    UiMediaPickerCell* prior;
    u32 prior_capacity;
    u16 tile_columns;
    bool masonry;
    // Footer text, formatted when the inspected item changes.
    u32 footer_index;
    u8 footer_title_bytes, footer_detail_bytes;
    char footer_title[96], footer_detail[96];
    UiMediaPickerKind kind;
    UiMediaPickerVariant variant;
    u16 layout_flags;
    bool active, favorite_hovered;
    // Inline results: the GIF strip's paging arrows (shown only while the
    // strip can scroll that way), the heading's bold query span, and the
    // shared loading spinner's phase while the first results load.
    UiWidgetHandle page_widgets[2];
    TextStyleSpan heading_span;
    u8 spinner_phase;
    // An arrow's page animation (page_duration_ms nonzero while it runs) for
    // the result set it started on.
    float page_from, page_to;
    u64 page_started_ms;
    u32 page_duration_ms, page_source_revision;
#if defined(MAICORD_TOUCH_SHELL)
    // The expression keyboard (the touch shell on a phone; the host sets it, bar_inset, glyph_rows and the viewport,
    // which the panel fills): the layout of kUiPickerKeyboard*, no rail or inspector card, the categories in a bar
    // along the bottom (`rail`, laid out sideways, then the backspace) over bar_inset DIPs of navigation bar. Its band
    // holds glyph_rows rows of Unicode emoji at most (kUiPickerKeyboardGlyphRows at the window's density).
    bool sheet;
    float bar_inset, glyph_rows;
    UiWidgetHandle backspace;
    // A scroll of the grid poses it instead of laying it out again: the projection holds every row of `band` (the
    // grid grown above and below by what the visible cells leave of the bounded projection) as laid out at
    // projected_dips, and draws them scroll_dips - projected_dips higher, clipped to `window` (the grid below its
    // pinned header). A scroll lays the grid out again only when the band no longer covers the window or another
    // header pins (ui_media_picker_scene_scroll); so does a press (the widgets are where the layout put them).
    UiRect band, window;
    float projected_dips;
    u32 pinned_section; // ~0: none
#endif
};
// Placement shrinks into the available viewport. Fixed storage commits only on
// first use and remains bounded independently of the source item count.
// Zero preferred width uses the theme default; expression drawers may grow to
// the available width. Reaction popouts retain their own themed width.
bool ui_media_picker_scene_update(UiMediaPickerScene*, const UiMediaPickerSource*,
                                  const UiMediaPickerContent*, UiRect viewport, UiRect anchor,
                                  float preferred_width = 0) noexcept;
bool ui_media_picker_scene_current(const UiMediaPickerScene&) noexcept;
// The section at the top of the body (its rail entry is the current category).
u32 ui_media_picker_scene_current_section(const UiMediaPickerScene&) noexcept;
bool ui_media_picker_scene_rail_media(const UiMediaPickerScene&, u32, UiMediaPickerRailMediaSlot*) noexcept;
void ui_media_picker_scene_close(UiMediaPickerScene*) noexcept;
void ui_media_picker_scene_release(UiMediaPickerScene*) noexcept;
UiMediaPickerTarget ui_media_picker_scene_hit_test(const UiMediaPickerScene&, float x, float y) noexcept;
bool ui_media_picker_scene_hover(UiMediaPickerScene*, float x, float y, u64 now_ms) noexcept;
bool ui_media_picker_scene_pointer_down(UiMediaPickerScene*, float x, float y) noexcept;
UiMediaPickerTarget ui_media_picker_scene_pointer_up(UiMediaPickerScene*, float x, float y) noexcept;
void ui_media_picker_scene_cancel_capture(UiMediaPickerScene*) noexcept;
bool ui_media_picker_scene_scroll(UiMediaPickerScene*, float delta, bool rail = false) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// How far the expression keyboard's grid has scrolled since it was laid out: the renderer draws what `band` clips
// that much higher, inside `window`. Zero for every other picker (the media sheet included).
inline float ui_media_picker_scene_scroll_pose(const UiMediaPickerScene& scene) noexcept {
    const bool posed = scene.sheet && scene.variant != UiMediaPickerVariant::inline_results &&
                       scene.variant != UiMediaPickerVariant::gallery;
    return posed ? scene.scroll_dips - scene.projected_dips : 0.f;
}
// Whether the expression keyboard's grid shows `rectangle` (a cell as laid out in its band) in its window at the scroll
// pose, or within a row of it: only those load and animate their art, not the whole band. Every other picker shows
// each projected cell.
inline bool ui_media_picker_scene_grid_shows(const UiMediaPickerScene& scene, const UiRect& rectangle) noexcept {
    if (!scene.sheet || scene.variant == UiMediaPickerVariant::inline_results ||
        scene.variant == UiMediaPickerVariant::gallery)
        return true;
    const float pose = ui_media_picker_scene_scroll_pose(scene), margin = scene.cell_pitch;
    return rectangle.bottom - pose > scene.window.top - margin && rectangle.top - pose < scene.window.bottom + margin;
}
// The text style the grid draws its Unicode emoji in: a fling decodes the glyphs it lands on at that size.
u32 ui_media_picker_scene_grid_emoji_style(const UiMediaPickerScene& scene) noexcept;
#endif
// The source indices of the grid items in the rows that show when the grid is scrolled `scroll` DIPs (clamped to the
// content), and in the row past each edge of the window, in grid order; at most `capacity`. A fling knows where it
// lands when it starts: these are the rows to load first (the touch shell's).
u32 ui_media_picker_scene_items_at(const UiMediaPickerScene& scene, float scroll, u32* items, u32 capacity) noexcept;
UiScrollbarGeometry ui_media_picker_scene_scrollbar(const UiMediaPickerScene&, bool rail = false) noexcept;
bool ui_media_picker_scene_scroll_section(UiMediaPickerScene*, u64 section_id) noexcept;
bool ui_media_picker_scene_select(UiMediaPickerScene*, u32 source_index) noexcept;
bool ui_media_picker_scene_move_selection(UiMediaPickerScene*, i32 horizontal, i32 vertical) noexcept;
bool ui_media_picker_scene_page_selection(UiMediaPickerScene*, bool reverse) noexcept;
// Keyboard navigation follows the visible rows as one grid, ignoring section
// breaks: Left/Right wrap between rows, Up/Down keep the column clamped to the
// target row. Masonry moves within a column and to the nearest tile beside it.
// Home/End reach the row's ends, edge selection the grid's.
bool ui_media_picker_scene_edge_selection(UiMediaPickerScene*, bool last) noexcept;
bool ui_media_picker_scene_row_edge_selection(UiMediaPickerScene*, bool last) noexcept;
// Inline results navigation: Up/Down step through
// the results and wrap at either end, the selected tile scrolled into view;
// the host clears it when the pointer moves onto a result. An arrow pages the
// strip by 80% of its width with a smooth scroll, Chromium's
// programmatic scroll curve: cubic-bezier(.4, 0, 0, 1) over
// min(sqrt(|delta px|), 90) / 60 s, instant under reduced motion. Any other
// scroll, a step or a new result set ends it. The selected target is the
// visible selected result, if any.
bool ui_media_picker_scene_step_selection(UiMediaPickerScene*, i32 direction) noexcept;
bool ui_media_picker_scene_clear_selection(UiMediaPickerScene*) noexcept;
bool ui_media_picker_scene_page(UiMediaPickerScene*, bool forward, u64 now_ms, float pixels_per_dip,
                                bool reduced_motion) noexcept;
// Moves a running page animation to now_ms; true when the strip moved.
bool ui_media_picker_scene_page_tick(UiMediaPickerScene*, u64 now_ms) noexcept;
bool ui_media_picker_scene_paging(const UiMediaPickerScene&) noexcept;
UiMediaPickerTarget ui_media_picker_scene_selected_target(const UiMediaPickerScene&) noexcept;
// True while inline results paint their loading spinner.
bool ui_media_picker_scene_spinner_visible(const UiMediaPickerScene&) noexcept;
// Reuses a cell's widget and returns only the visible inset button hit region.
// Pending remains visible but cannot activate or fall through to item Send.
bool ui_media_picker_scene_favorite(const UiMediaPickerScene&, u32 visible_cell, UiRect* rectangle,
                                    UiRect* full_rectangle = nullptr) noexcept;
// Caller chooses the shortcut; edit ownership or stale/unfocused selection
// never produces a favorite action. The result carries the usual source fence.
UiMediaPickerTarget ui_media_picker_scene_selected_favorite_target(const UiMediaPickerScene&) noexcept;
ConstSlice<UiMediaPickerCell> ui_media_picker_scene_cells(const UiMediaPickerScene&) noexcept;
// Root resolves each opaque asset ID in the exact owning bank, validates its
// origin, and requests only these visible slots. The same clip/radius applies
// to native media drawing and any missing-image surface.
bool ui_media_picker_scene_media(const UiMediaPickerScene&, u32 visible_cell,
                                 UiMediaPickerMediaSlot* output) noexcept;
// The footer inspects the hovered item, else the selection, else the first
// visible item; GIF views have no footer. Its preview is footer_art square:
// custom emoji and stickers as media (this slot), Unicode emoji as text.
const UiMediaPickerCell* ui_media_picker_scene_inspected(const UiMediaPickerScene&) noexcept;
bool ui_media_picker_scene_footer_media(const UiMediaPickerScene&, UiMediaPickerMediaSlot* output) noexcept;
// ":name:" and "from <detail>" for emoji; the name and its source otherwise.
Utf8View ui_media_picker_scene_footer_title(const UiMediaPickerScene&) noexcept;
Utf8View ui_media_picker_scene_footer_detail(const UiMediaPickerScene&) noexcept;
inline UiCursor ui_media_picker_scene_cursor(const UiMediaPickerScene& scene, float x, float y) noexcept {
    const auto action = ui_media_picker_scene_hit_test(scene, x, y).action;
    return ui_action_cursor(action != UiMediaPickerAction::none, action == UiMediaPickerAction::edit);
}
} // namespace maicord
