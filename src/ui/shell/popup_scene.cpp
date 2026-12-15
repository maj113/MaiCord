#include "maicord/ui/shell/popup_scene.hpp"
#include "maicord/ui/theme/styles.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/ui/text/regional_flag.hpp"
#include "maicord/ui/text/measure_cache.hpp"
#include "maicord/core/hash.hpp"
#include "maicord/model/chat/sorted_search.hpp"

#include "maicord/ui/text/style.hpp"
#include "maicord/core/utf.hpp"
#include "maicord/ui/layout/widget_scroll.hpp"
#include "maicord/ui/layout/list_navigation.hpp"
#include "maicord/ui/layout/virtual_list.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/ui/theme/touch_table.hpp"
#endif

namespace maicord {
namespace {

inline constexpr u32 kPopupRootId = 1;
inline constexpr u32 kPopupPanelId = 2;
const UiThemeMetrics& menu_metrics(const UiResolvedThemeStyles* styles) noexcept {
    return styles && styles->ready ? styles->metrics : kUiThemeMetricsDefault;
}
#if defined(MAICORD_TOUCH_SHELL)
// A touch sheet's rows (touch_table.hpp): 56 high (64 with a second line), the 24 glyph 16 into the card (centred in
// the 32 box 12 in) and the label 56 into it; the theme's other styles stay. One copy serves every sheet.
UiResolvedThemeStyles g_sheet_styles;
const UiResolvedThemeStyles* sheet_styles(const UiResolvedThemeStyles* styles) noexcept {
    UiThemeMetrics metrics = menu_metrics(styles);
    g_sheet_styles = styles && styles->ready ? *styles : UiResolvedThemeStyles{};
    metrics.menu_row_height = metrics.menu_compact_height = kUiTouchRowHeight;
    metrics.menu_detail_height = kUiTouchRowTallHeight;
    metrics.menu_icon = kUiTouchRowIconGlyph;
    metrics.menu_padding = kUiTouchRowPadding;
    // The glyphs (leading icon, trailing icon, radio, check) sit ui_touch_row_inset from the card's edges.
    metrics.menu_gap = ui_touch_row_inset(kUiTouchRowHeight, kUiTouchRowIconGlyph);
    g_sheet_styles.metrics = metrics;
    g_sheet_styles.ready = true;
    return &g_sheet_styles;
}
inline bool sheet_rows(const UiResolvedThemeStyles* styles) noexcept { return styles == &g_sheet_styles; }
// An anchored card's rows (kUiTouchPopout*): 44 high, the 20 glyph 10 in and the label 10 after it, its line centred.
UiResolvedThemeStyles g_card_styles;
const UiResolvedThemeStyles* card_styles(const UiResolvedThemeStyles* styles) noexcept {
    UiThemeMetrics metrics = menu_metrics(styles);
    g_card_styles = styles && styles->ready ? *styles : UiResolvedThemeStyles{};
    metrics.menu_row_height = metrics.menu_compact_height = kUiTouchPopoutRow;
    metrics.menu_icon = kUiTouchPopoutGlyph;
    metrics.menu_padding = ui_touch_row_inset(kUiTouchPopoutRow, kUiTouchLabelLine);
    metrics.menu_gap = kUiTouchPopoutGlyphInset;
    g_card_styles.metrics = metrics;
    g_card_styles.ready = true;
    return &g_card_styles;
}
// The suggestion card's rows (kUiTouchSuggestion*): kUiTouchSuggestionRow high, with or without a second line; the
// label kUiTouchSuggestionInset from the row's ends and from a glyph before it.
UiResolvedThemeStyles g_suggestion_styles;
const UiResolvedThemeStyles* suggestion_styles(const UiResolvedThemeStyles* styles) noexcept {
    UiThemeMetrics metrics = menu_metrics(styles);
    g_suggestion_styles = styles && styles->ready ? *styles : UiResolvedThemeStyles{};
    metrics.menu_row_height = metrics.menu_compact_height = metrics.menu_detail_height = kUiTouchSuggestionRow;
    metrics.menu_gap = kUiTouchSuggestionInset;
    g_suggestion_styles.metrics = metrics;
    g_suggestion_styles.ready = true;
    return &g_suggestion_styles;
}
// The suggestion card's rows lie between its title (or kUiTouchSuggestionGap) and kUiTouchSuggestionGap.
inline UiInsets suggestion_padding(const PopupScene& scene) noexcept {
    return {0, scene.suggestion_title.bytes ? kUiTouchSuggestionTitle : kUiTouchSuggestionGap, 0,
            kUiTouchSuggestionGap};
}
// The suggestion card: the anchor's width, kUiTouchSuggestionGap above it, as tall as its padding and `count` rows up to
// kUiTouchSuggestionRows of them, and no taller than the viewport above it; false without room for one row.
bool suggestion_rectangle(const PopupScene& scene, u32 count, const UiRect& anchor, const UiRect& viewport,
                          UiRect* rectangle) noexcept {
    const UiInsets padding = suggestion_padding(scene);
    const float bottom = minimum(anchor.top - kUiTouchSuggestionGap, viewport.bottom),
                left = maximum(anchor.left, viewport.left), right = minimum(anchor.right, viewport.right);
    const float rows = static_cast<float>(minimum(count, kUiTouchSuggestionRows)) * kUiTouchSuggestionRow;
    const float height = minimum(padding.top + rows + padding.bottom, bottom - viewport.top);
    if (height < padding.top + padding.bottom + kUiTouchSuggestionRow * .5f || right <= left) return false;
    *rectangle = {left, bottom - height, right, bottom};
    return true;
}
// On a sheet a separator or a group's title starts a card, kUiTouchCardGap below the last.
inline bool starts_card(const PopupItem& item, u32 index) noexcept {
    return index && (item.flags & (popup_item_separator_before | popup_item_group_title));
}
// The touch sheets' own row kinds (popup_item_group_title, popup_item_radio) and reaction tiles; none in the desktop
// clients.
inline constexpr u16 kSheetTitleFlag = popup_item_group_title, kSheetRadioFlag = popup_item_radio,
                     kSheetItemFlags = kSheetTitleFlag | kSheetRadioFlag;
inline constexpr u32 kSheetTiles = kUiTouchReactionTiles;
// The styles a scene lays its rows out in: a sheet's (sheet_styles) or a card's, the theme's for a themed menu, else
// none.
inline const UiResolvedThemeStyles* scene_styles(const PopupScene& scene) noexcept {
    if (popup_scene_card(scene)) return card_styles(scene.theme_styles);
    if (popup_scene_suggestions(scene)) return suggestion_styles(scene.theme_styles);
    if (popup_scene_sheet(scene, scene.kind)) return sheet_styles(scene.theme_styles);
    return scene.themed_menu ? scene.theme_styles : nullptr;
}
#else
inline constexpr u16 kSheetTitleFlag = 0, kSheetRadioFlag = 0, kSheetItemFlags = 0;
inline constexpr u32 kSheetTiles = kPopupQuickReactionCount;
inline const UiResolvedThemeStyles* scene_styles(const PopupScene& scene) noexcept {
    return scene.themed_menu ? scene.theme_styles : nullptr;
}
#endif
// Mention lists mix member avatars with @everyone, @here and role rows: those
// leading-glyph rows then take the avatar row's height and label column.
inline bool leading_icon_row(const PopupItem& item) noexcept {
    const auto presentation = popup_item_menu_presentation(item);
    return popup_item_menu_row(item) && presentation.icon_plus_one && !presentation.trailing_icon;
}
// Any ordinary row with a leading icon gives icon-less rows the same label
// column and full row height, so mixed menus keep one rhythm.
inline bool menu_icon_column(const ConstSlice<PopupItem>& items) noexcept {
    for (u32 index = 0; index < items.count; ++index)
        if (leading_icon_row(items[index])) return true;
    return false;
}
inline bool menu_avatar_column(const ConstSlice<PopupItem>& items) noexcept {
    for (u32 index = 0; index < items.count; ++index)
#if defined(MAICORD_TOUCH_SHELL)
        // A sheet's header (a group title) is not a row of the list.
        if (popup_item_menu_row(items[index]) && (items[index].flags & popup_item_avatar) &&
            !(items[index].flags & popup_item_group_title))
#else
        if (popup_item_menu_row(items[index]) && (items[index].flags & popup_item_avatar))
#endif
            return true;
    return false;
}

// Items, then rows at their alignment; a u32 count of either fits a 64-bit size.
usize storage_bytes(u32 capacity) noexcept {
    constexpr usize mask = alignof(PopupRowWidget) - 1;
    return ((capacity * sizeof(PopupItem) + mask) & ~mask) + capacity * sizeof(PopupRowWidget);
}

bool materialize_owned_storage(PopupScene* scene) noexcept {
    if (!scene->owned_storage.base || scene->owned_capacity == 0 || scene->items.data ||
        scene->rows.data)
        return false;
    const ArenaMark mark = arena_mark(&scene->owned_storage);
    PopupItem* items = arena_allocate<PopupItem>(&scene->owned_storage, scene->owned_capacity);
    PopupRowWidget* rows = arena_allocate<PopupRowWidget>(&scene->owned_storage, scene->owned_capacity);
    if (!items || !rows) {
        arena_rewind(&scene->owned_storage, mark);
        return false;
    }
    scene->items = Slice<PopupItem>{items, scene->owned_capacity};
    scene->rows = Slice<PopupRowWidget>{rows, scene->owned_capacity};
    return true;
}

bool contains_rectangle(UiRect outer, UiRect inner) noexcept {
    return ui_rect_valid_or_empty(outer) && ui_rect_valid_or_empty(inner) && ui_rect_covers(outer, inner);
}

UiLayoutStyle root_style() noexcept {
    return ui_layout_fill_style(ui_layout_node_visible | ui_layout_node_allow_overlap);
}

inline UiLayoutStyle panel_style(float left, float top, float width, float height, bool overlay, bool scrollable,
                                 float feedback_height, const UiResolvedThemeStyles* styles = nullptr) noexcept {
    const float padding = menu_metrics(styles).menu_padding;
    UiLayoutStyle style = ui_layout_style();
    style.flow = overlay ? UiLayoutFlow::overlay : UiLayoutFlow::vertical;
    style.width = ui_layout_fixed(width);
    style.height = ui_layout_fixed(height);
    style.margin = UiInsets{left, top, 0.0f, 0.0f};
    style.padding = UiInsets{padding, padding, padding, padding + feedback_height};
    // A popup is an independently sized overlay; stretching a fixed-width
    // child would make the menu inherit the full root width.
    style.horizontal_alignment = UiLayoutAlignment::start;
    style.flags =
        static_cast<u16>(ui_layout_node_visible | ui_layout_node_clip_children |
                         ui_layout_node_allow_overlap | (scrollable ? ui_layout_node_scroll_vertical : 0));
    return style;
}

// The quick reactions leading a context menu, the rest after them: kPopupQuickReactionCount of them, or a touch
// sheet's kSheetTiles (message_context_sheet_order).
inline bool quick_reaction_strip(const ConstSlice<PopupItem>& items) noexcept {
    u32 lead = 0;
    while (lead < items.count && (items[lead].flags & popup_item_quick_reaction)) ++lead;
    if (items.count <= lead || (lead != kPopupQuickReactionCount && lead != kSheetTiles)) return false;
    for (u32 index = lead; index < items.count; ++index)
        if (items[index].flags & popup_item_quick_reaction) return false;
    return true;
}

// The rows under the quick reaction strip take `styles`' height (on a touch sheet its rows'); the menus that lay a
// strip out have none on the desktop.
float context_item_top(ConstSlice<PopupItem> items, u32 target, const UiResolvedThemeStyles* styles) noexcept {
    float top = kPopupQuickReactionTop + kPopupQuickReactionExtent + kPopupQuickReactionBottomGap;
    for (u32 index = kPopupQuickReactionCount; index < target; ++index) {
        top += popup_item_menu_row_height(items[index], false, styles);
        if (index + 1 < items.count && (items[index + 1].flags & popup_item_separator_before) != 0)
            top += kPopupContextSeparatorGap;
    }
    if (target == kPopupQuickReactionCount && (items[target].flags & popup_item_separator_before) != 0)
        top += kPopupContextSeparatorGap;
    return top;
}

#if defined(MAICORD_TOUCH_SHELL)
// A sheet's reaction tiles (its quick reaction strip's), or none.
inline u32 sheet_tiles(const ConstSlice<PopupItem>& items) noexcept {
    if (!quick_reaction_strip(items)) return 0;
    return (items[kPopupQuickReactionCount].flags & popup_item_quick_reaction) ? kUiTouchReactionTiles
                                                                               : kPopupQuickReactionCount;
}
// A sheet row's height: the nudge's, else its menu row's (at least an avatar row's beside avatars).
inline float sheet_row_height(const ConstSlice<PopupItem>& items, u32 index,
                              const UiResolvedThemeStyles* styles) noexcept {
    const PopupItem& item = items[index];
    if (popup_item_sheet_nudge(item)) return kUiTouchNudgeHeight;
    const float height = popup_item_menu_row_height(item, true, styles);
    return (item.flags & popup_item_avatar) || (menu_avatar_column(items) && leading_icon_row(item))
               ? maximum(kPopupAvatarRowHeight, height)
               : height;
}
// The top of row `end` of a sheet with reaction tiles under its content top (with end == items.count, its content's
// height): the tiles side by side, then each row, kUiTouchCardGap under the last when it starts a card (not under the
// nudge, which holds its own gap).
float sheet_row_top(const ConstSlice<PopupItem>& items, u32 end, const UiResolvedThemeStyles* styles) noexcept {
    const u32 tiles = sheet_tiles(items);
    float top = kUiTouchTile;
    for (u32 index = tiles; index < items.count; ++index) {
        if (starts_card(items[index], index) && !popup_item_sheet_nudge(items[index]) &&
            !popup_item_sheet_nudge(items[index - 1]))
            top += kUiTouchCardGap;
        if (index == end) return top;
        top += sheet_row_height(items, index, styles);
    }
    return top;
}
#endif

// Command picker geometry (see kCommandPicker*). Discovery leads with its
// rail; query results lead with their title and have no rail.
inline bool picker_discovery(ConstSlice<PopupItem> items) noexcept {
    return (items[0].flags & popup_item_command_category) != 0;
}
inline bool picker_flow_item(const PopupItem& item) noexcept {
    return !(item.flags & (popup_item_command_category | popup_item_command_pinned));
}
// Section headers are 32 DIPs (the query title 40); command rows 56. Other
// rows are the Generic autocomplete row (the selected command's
// option and choice lists: base padding 8 around a text-md line, 36 DIPs) or
// its Loading row (a 16-DIP bar 8 DIPs down that line, 40 DIPs).
inline float picker_item_height(const PopupItem& item, bool discovery) noexcept {
    if (item.flags & popup_item_command_section)
        return discovery ? kCommandSectionHeight : kCommandTitleHeight;
    if (item.flags & popup_item_command_row) return kCommandRowHeight;
    return popup_item_placeholder(item) ? kCommandGenericLoadingHeight : kCommandGenericRowHeight;
}
// Content top of a body item in the scrolled flow: the list's top inset,
// then each item, with the section gap before every header but the first.
float picker_flow_top(const ConstSlice<PopupItem>& items, u32 target, bool discovery) noexcept {
    float y = discovery ? kCommandListInset : 0.f;
    bool any = false;
    for (u32 n = 0; n < items.count; ++n) {
        if (!picker_flow_item(items[n])) continue;
        if (any && (items[n].flags & popup_item_command_section)) y += kCommandSectionGap;
        if (n == target) return y;
        y += picker_item_height(items[n], discovery);
        any = true;
    }
    return y;
}
// A pinned header stays at the body top until the end of its section (where
// the next header's gap begins) pushes it up, as a CSS sticky header does.
// The first scrolled item is its own section (its header or a row of it).
float picker_pinned_top(ConstSlice<PopupItem> items, float fraction) noexcept {
    bool first = true;
    for (u32 n = 0; n < items.count; ++n) {
        if (!picker_flow_item(items[n])) continue;
        if (!first && (items[n].flags & popup_item_command_section)) {
            const float section_end = picker_flow_top(items, n, true) - kCommandSectionGap;
            return fraction + minimum(0.f, section_end - fraction - kCommandSectionHeight);
        }
        first = false;
    }
    return fraction;
}
float picker_rail_top(ConstSlice<PopupItem> items, u32 target) noexcept {
    float y = kCommandRailLead;
    for (u32 n = 0; n < items.count; ++n) {
        if (!(items[n].flags & popup_item_command_category)) continue;
        if (items[n].flags & popup_item_separator_before) y += kCommandRailDivider;
        if (n == target) return y;
        y += kCommandRailStride;
    }
    return y;
}
// Content height of query results and option lists: the flow (titles, rows
// and the gap before every later title) and the list's bottom padding;
// discovery is a fixed panel.
inline float picker_height(ConstSlice<PopupItem> items) noexcept {
    if (picker_discovery(items)) return kCommandPickerHeight;
    return picker_flow_top(items, items.count, false) + kCommandListInset;
}
UiLayoutStyle picker_row_style(ConstSlice<PopupItem> items, u32 index, float body_width,
                               float fraction) noexcept {
    UiLayoutStyle style = ui_layout_style();
    style.horizontal_alignment = UiLayoutAlignment::start;
    const PopupItem& item = items[index];
    const bool discovery = picker_discovery(items);
    if (item.flags & popup_item_command_category) {
        style.width = ui_layout_fixed(kCommandRailIcon);
        style.height = ui_layout_fixed(kCommandRailIcon);
        style.margin.left = (kCommandRailWidth - kCommandRailIcon) * .5f;
        style.margin.top = picker_rail_top(items, index);
        return style;
    }
    // The query title spans the body; rows and discovery headers sit in the
    // list's horizontal inset.
    const bool title = !discovery && (item.flags & popup_item_command_section);
    const float inset = title ? 0.f : kCommandListInset;
    style.width = ui_layout_fixed(maximum(1.f, body_width - 2.f * inset));
    style.height = ui_layout_fixed(picker_item_height(item, discovery));
    style.margin.left = inset;
    style.margin.top = (item.flags & popup_item_command_pinned) ? picker_pinned_top(items, fraction)
                                                               : picker_flow_top(items, index, discovery);
    return style;
}

// `scene` gives the menu's icon and avatar columns (PopupScene::icon_column, avatar_column).
UiLayoutStyle row_style(const PopupScene& scene, const PopupItem& item, u32 index, bool quick_strip,
                        const ConstSlice<PopupItem>& items, float content_width,
                        const UiResolvedThemeStyles* styles = nullptr) noexcept {
    UiLayoutStyle style = ui_layout_style();
#if defined(MAICORD_TOUCH_SHELL)
    // A sheet's strip lays every row at its own place: the tiles spread across the width, the rest under them.
    if (quick_strip && sheet_rows(styles)) {
        const u32 tiles = sheet_tiles(items);
        style.horizontal_alignment = UiLayoutAlignment::start;
        if (index < tiles) {
            style.width = style.height = ui_layout_fixed(kUiTouchTile);
            style.margin.left =
                static_cast<float>(index) * (content_width - kUiTouchTile) / static_cast<float>(tiles - 1);
            return style;
        }
        style.width = ui_layout_fixed(content_width);
        style.height = ui_layout_fixed(sheet_row_height(items, index, styles));
        style.margin.top = sheet_row_top(items, index, styles);
        return style;
    }
#endif
    if (quick_strip) {
        style.horizontal_alignment = UiLayoutAlignment::start;
        if (index < kPopupQuickReactionCount) {
            constexpr float strip_width =
                static_cast<float>(kPopupQuickReactionCount) * kPopupQuickReactionExtent +
                static_cast<float>(kPopupQuickReactionCount - 1) * kPopupQuickReactionGap;
            style.width = ui_layout_fixed(kPopupQuickReactionExtent);
            style.height = ui_layout_fixed(kPopupQuickReactionExtent);
            style.margin.left =
                maximum(0.0f, (content_width - strip_width) * 0.5f) +
                static_cast<float>(index) * (kPopupQuickReactionExtent + kPopupQuickReactionGap);
            style.margin.top = kPopupQuickReactionTop;
        } else {
            style.width = ui_layout_fixed(content_width);
            style.height = ui_layout_fixed(popup_item_menu_row_height(item, false, styles));
            style.margin.top = context_item_top(items, index, styles);
        }
        return style;
    }
    style.width = ui_layout_fill();
    const bool compact = !scene.icon_column;
    const bool avatar_height = (item.flags & popup_item_avatar) || (leading_icon_row(item) && scene.avatar_column);
    style.height =
        ui_layout_fixed(avatar_height
                            ? maximum(kPopupAvatarRowHeight, popup_item_menu_row_height(item, compact, styles))
                            : popup_item_menu_row_height(item, compact, styles));
#if defined(MAICORD_TOUCH_SHELL)
    if (sheet_rows(styles)) {
        style.margin.top = starts_card(item, index) ? kUiTouchCardGap : 0.0f;
        style.horizontal_alignment = UiLayoutAlignment::stretch;
        return style;
    }
#endif
    style.margin.top =
        (item.flags & popup_item_separator_before) != 0 ? menu_metrics(styles).menu_gap : 0.0f;
    style.horizontal_alignment = UiLayoutAlignment::stretch;
    return style;
}

UiLayoutStyle label_style(const PopupItem& item, const UiResolvedThemeStyles* styles = nullptr) noexcept {
    UiLayoutStyle style = ui_layout_style();
    style.width = ui_layout_fill();
    style.height = ui_layout_fill();
    const bool emoji = (item.flags & popup_item_emoji) != 0;
    style.padding = emoji ? UiInsets{}
                        : UiInsets{menu_metrics(styles).menu_gap, menu_metrics(styles).menu_padding - 1.f,
                                   menu_metrics(styles).menu_gap, menu_metrics(styles).menu_padding - 1.f};
#if defined(MAICORD_TOUCH_SHELL)
    // A group's title sits at its card's edge, its line at the top, the group gap under it.
    if (item.flags & popup_item_group_title) style.padding = UiInsets{0, 0, 0, kUiTouchGroupGap};
#endif
    if ((item.flags & popup_item_custom_emoji) != 0) {
        // Custom emoji are media rather than text. Give the media a real
        // centered layout node so the renderer never computes glyph position.
        style.width = ui_layout_fixed(kPickerEmojiEmSize);
        style.height = ui_layout_fixed(kPickerEmojiEmSize);
        style.horizontal_alignment = UiLayoutAlignment::center;
        style.vertical_alignment = UiLayoutAlignment::center;
    }
    style.flags = static_cast<u16>(ui_layout_node_visible | ui_layout_node_text_content);
    return style;
}

inline bool item_enabled(const PopupItem& item) noexcept { return (item.flags & popup_item_enabled) != 0; }

inline bool scrollable_menu(PopupKind kind) noexcept {
    return kind == PopupKind::autocomplete || kind == PopupKind::context_menu ||
           kind == PopupKind::popover || kind == PopupKind::settings_choice;
}

u32 first_enabled(const PopupScene& scene) noexcept {
    for (u32 index = 0; index < scene.item_count; ++index) {
        if (item_enabled(scene.items[index])) return index;
    }
    return ~0u;
}

inline PopupSceneResult failure(PopupSceneError error) noexcept { return PopupSceneResult{error, false}; }

float popup_height(const ConstSlice<PopupItem>& items, const UiResolvedThemeStyles* styles = nullptr) noexcept {
    if (popup_items_command_picker(items)) return picker_height(items);
#if defined(MAICORD_TOUCH_SHELL)
    if (sheet_rows(styles) && quick_reaction_strip(items))
        return 2.0f * menu_metrics(styles).menu_padding + sheet_row_top(items, items.count, styles);
#endif
    if (quick_reaction_strip(items)) {
        float height = 2.0f * menu_metrics(styles).menu_padding + kPopupQuickReactionTop +
                       kPopupQuickReactionExtent + kPopupQuickReactionBottomGap;
        for (u32 index = kPopupQuickReactionCount; index < items.count; ++index) {
            if ((items[index].flags & popup_item_separator_before) != 0)
                height += kPopupContextSeparatorGap;
            height += popup_item_menu_row_height(items[index], false, styles);
        }
        return height;
    }
    float height = 2.0f * menu_metrics(styles).menu_padding;
    const bool compact = !menu_icon_column(items);
    const bool avatars = menu_avatar_column(items);
    for (u32 index = 0; index < items.count; ++index) {
#if defined(MAICORD_TOUCH_SHELL)
        if (sheet_rows(styles)) height += starts_card(items[index], index) ? kUiTouchCardGap : 0.0f;
        else
#endif
            height += (items[index].flags & popup_item_separator_before) != 0 ? menu_metrics(styles).menu_gap
                                                                                : 0.0f;
        height +=
            ((items[index].flags & popup_item_avatar) || (avatars && leading_icon_row(items[index]))
                 ? maximum(kPopupAvatarRowHeight, popup_item_menu_row_height(items[index], compact, styles))
                 : popup_item_menu_row_height(items[index], compact, styles));
    }
    return height;
}

UiRect place_popup(UiRect anchor, UiRect viewport, float width, float height, bool prefer_above,
                   bool below_only = false) noexcept {
    const float minimum_x = viewport.left + kPopupOuterMargin;
    const float maximum_x = maximum(minimum_x, viewport.right - kPopupOuterMargin - width);
    const float minimum_y = viewport.top + kPopupOuterMargin;
    const float maximum_y = maximum(minimum_y, viewport.bottom - kPopupOuterMargin - height);
    float left = minimum(maximum(anchor.left, minimum_x), maximum_x);
    float top = anchor.bottom;
    if (below_only) return UiRect{left, top, left + width, top + height};
    // A pointer context menu (a cursor-sized anchor) opens right of the cursor
    // and flips left of it when it would overflow; it shifts up rather than
    // flipping above the cursor.
    if (ui_rect_width(anchor) <= 1.f && ui_rect_height(anchor) <= 1.f && !prefer_above) {
        if (anchor.left + width > viewport.right - kPopupOuterMargin && anchor.left - width >= minimum_x)
            left = anchor.left - width;
        top = minimum(maximum(anchor.bottom, minimum_y), maximum_y);
        return UiRect{left, top, left + width, top + height};
    }
    const bool fits_below = top + height <= viewport.bottom - kPopupOuterMargin;
    const bool fits_above = anchor.top - height >= minimum_y;
    if ((prefer_above && fits_above) || (!fits_below && fits_above)) top = anchor.top - height;
    top = minimum(maximum(top, minimum_y), maximum_y);
    return UiRect{left, top, left + width, top + height};
}

// Height of an ordinary menu: its content, capped to the viewport, or for a
// header popout to the space below its anchor. *below reports whether the
// below-only placement applies (it falls back when not even a compact row fits).
float menu_height(float content, UiRect anchor, UiRect viewport, float minimum_height, bool* below) noexcept {
    if (*below) {
        const float available = viewport.bottom - kPopupOuterMargin - anchor.bottom;
        if (available >= minimum_height) return minimum(content, available);
        *below = false;
    }
    return minimum(content, maximum(minimum_height, ui_rect_height(viewport) - 2.f * kPopupOuterMargin));
}

// Panel rectangle of a menu; false when an autocomplete has no room above its anchor.
// *below is read and updated for non-autocomplete menus only.
bool popup_rectangle(PopupKind kind, const ConstSlice<PopupItem>& items, const UiResolvedThemeStyles* styles, const UiRect& anchor,
                     const UiRect& viewport, float preferred_width, bool prefer_above, float feedback_height, bool* below,
                     UiRect* rectangle) noexcept {
    const float padding = menu_metrics(styles).menu_padding;
    if (kind == PopupKind::autocomplete) {
        // Every composer suggestion uses the same surface bounds and gap.
        // Constrain height to the space above it; generic menu placement can
        // otherwise move a tall list down across the editor.
        const float bottom = minimum(anchor.top - kUiAutocompleteGap, viewport.bottom);
        const float available = maximum(0.f, bottom - viewport.top - kPopupOuterMargin);
        const float left = maximum(anchor.left, viewport.left);
        const float right = minimum(anchor.right, viewport.right);
        if (available <= 2.f * padding || right - left <= 2.f * padding) return false;
        *rectangle = {left, bottom - minimum(popup_height(items, styles), available), right, bottom};
        return true;
    }
    const float width = minimum(preferred_width, maximum(96.f, ui_rect_width(viewport) - 2.f * kPopupOuterMargin));
    const float height = menu_height(popup_height(items, styles) + feedback_height, anchor, viewport,
                                     menu_metrics(styles).menu_compact_height + 2.f * padding, below);
    *rectangle = place_popup(anchor, viewport, width, height, prefer_above, *below);
    return true;
}

#if defined(MAICORD_TOUCH_SHELL)
// A bottom sheet (PopupScene::sheets; touch_table.hpp): the viewport's width up to kUiTouchSheetMaximumWidth, centred
// along its bottom edge; its content kUiTouchSheetContentTop below its top (the drag handle's band) and a title's line
// lower still, kUiTouchSheetPadding above its bottom; at most ui_touch_sheet_cap high (the rows scroll inside).
UiRect sheet_rectangle(const ConstSlice<PopupItem>& items, const UiResolvedThemeStyles* styles, const UiRect& viewport,
                       float feedback_height, float title) noexcept {
    const float height = minimum(popup_height(items, styles) - 2.f * menu_metrics(styles).menu_padding +
                                     kUiTouchSheetContentTop + title + kUiTouchSheetPadding + feedback_height,
                                 ui_touch_sheet_cap(viewport));
    const float width = minimum(ui_rect_width(viewport), kUiTouchSheetMaximumWidth),
                middle = (viewport.left + viewport.right) * .5f;
    return {middle - width * .5f, viewport.bottom - height, middle + width * .5f, viewport.bottom};
}
// The lines a sheet's title (PopupScene::sheet_title) takes over its rows: heading-md (22), its subtitle (body-md, 20)
// 4 under it, and 16 under them.
inline float sheet_title_lines(const PopupScene& scene) noexcept {
    return scene.sheet_title.bytes ? 22.0f + (scene.sheet_subtitle.bytes ? 4.0f + kUiTouchLabelLine : 0.0f) +
                                         2.0f * kUiTouchGroupGap
                                   : 0.0f;
}
// A sheet's picture's size: aspect-fit in the sheet's width less its card margins and kUiTouchSheetPictureShare of the
// viewport's height.
inline UiRect sheet_picture_size(const PopupScene& scene, const UiRect& viewport) noexcept {
    if (!scene.sheet_picture_width || !scene.sheet_picture_height) return {};
    const float width = static_cast<float>(scene.sheet_picture_width),
                height = static_cast<float>(scene.sheet_picture_height);
    const float room = minimum(ui_rect_width(viewport), kUiTouchSheetMaximumWidth) - 2.f * kUiTouchCardMargin;
    const float scale = minimum(room / width, kUiTouchSheetPictureShare * ui_rect_height(viewport) / height);
    return {0, 0, width * scale, height * scale};
}
// What a sheet's title and picture take over its rows: the title's lines, the picture and a card's gap under it.
inline float sheet_title_height(const PopupScene& scene, const UiRect& viewport) noexcept {
    const float picture = ui_rect_height(sheet_picture_size(scene, viewport));
    return sheet_title_lines(scene) + (picture > 0 ? picture + kUiTouchCardGap : 0.0f);
}
// A sheet's panel insets: the cards' side margins, the handle band (and title) above, the bottom padding below.
inline UiInsets sheet_padding(const PopupScene& scene, const UiRect& viewport, float feedback_height) noexcept {
    return {kUiTouchCardMargin, kUiTouchSheetContentTop + sheet_title_height(scene, viewport), kUiTouchCardMargin,
            kUiTouchSheetPadding + feedback_height};
}
// An anchored card (PopupScene::card) as tall as its rows at its corner, lifted to end above the viewport's bottom.
UiRect card_rectangle(const UiRect& card, const ConstSlice<PopupItem>& items, const UiResolvedThemeStyles* styles,
                      const UiRect& viewport) noexcept {
    const float height = popup_height(items, styles) - 2.f * menu_metrics(styles).menu_padding;
    const float top = maximum(viewport.top, minimum(card.top, viewport.bottom - kPopupOuterMargin - height));
    return {card.left, top, card.right, top + height};
}
#endif

bool reveal_selection(PopupScene* scene, bool* changed) noexcept {
    if (!scrollable_menu(scene->kind) || scene->selected_index >= scene->item_count) return true;
    const auto revealed = ui_widget_reveal(&scene->widgets, scene->rows[scene->selected_index].widget);
    const auto* panel = popup_scene_layout_node(*scene, scene->panel);
    if (!revealed.ok() || !panel) return false;
    scene->scroll_offset = panel->scroll_offset.y;
    *changed = *changed || revealed.scrolled != 0;
    if (revealed.scrolled) saturating_increment(scene->revision);
    return true;
}

struct PopupPageSource {
    const PopupScene* scene;
    const UiLayoutNode* panel;
    u32 quick_index;
    bool quick_strip;
};

inline u32 page_source_index(const PopupPageSource& source, u32 index) noexcept {
    return !source.quick_strip         ? index
           : index                     ? index + kPopupQuickReactionCount - 1
           : source.quick_index != ~0u ? source.quick_index
                                       : 0;
}

bool page_eligible(void* context, u32 index) noexcept {
    const auto& source = *static_cast<const PopupPageSource*>(context);
    if (source.quick_strip && index == 0 && source.quick_index == ~0u) return false;
    return item_enabled(source.scene->items[page_source_index(source, index)]);
}

UiListRowBounds page_bounds(void* context, u32 index) noexcept {
    const auto& source = *static_cast<const PopupPageSource*>(context);
    const auto* row =
        popup_scene_layout_node(*source.scene, source.scene->rows[page_source_index(source, index)].widget);
    if (!row) return {};
    // Recover retained logical bounds independently of the current clip. The
    // range can exceed one coordinate extent, so convert directly into u64.
    const double first =
        maximum(0.0, static_cast<double>(row->rectangle.top) + source.panel->scroll_offset.y -
                         source.panel->content_rectangle.top);
    const double last = first + ui_rect_height(row->rectangle);
    return {static_cast<u64>(first * kUiExtentUnitsPerDip + .5),
            static_cast<u64>(last * kUiExtentUnitsPerDip + .5)};
}

// Lays the retained rows of an active ordinary menu out again at its preferred width, keeping input authority,
// selection, edit state and a descriptor slice which may alias scene.items (reopening would reset them).
bool reflow(PopupScene* scene, const UiResolvedThemeStyles* styles, u32 revision) noexcept {
    const ConstSlice<PopupItem> items{scene->items.data, scene->item_count};
    const auto layout = [&](UiWidgetHandle handle) noexcept {
        return ui_widget_manager_layout_node(&scene->widgets, handle);
    };
    auto* panel = layout(scene->panel);
    if (!panel) return false;
    for (u32 i = 0; i < items.count; ++i)
        if (!layout(scene->rows[i].widget) || !layout(scene->rows[i].label)) return false;
    const UiResolvedThemeStyles* bound = styles;
#if defined(MAICORD_TOUCH_SHELL)
    const bool sheet = popup_scene_sheet(*scene, scene->kind), card = popup_scene_card(*scene),
               suggestions = popup_scene_suggestions(*scene);
    if (sheet || card) styles = sheet ? sheet_styles(styles) : card_styles(styles);
    if (suggestions) styles = suggestion_styles(styles);
    const float padding = sheet ? kUiTouchCardMargin : card || suggestions ? 0.f : menu_metrics(styles).menu_padding;
#else
    constexpr bool sheet = false; // the desktop never opens a sheet (popup_scene_sheet)
    const float padding = menu_metrics(styles).menu_padding;
#endif
    const float feedback_height = scene->feedback_reserved ? scene->feedback.style.height : 0.f;
    UiRect rectangle{};
    bool below = scene->anchored_below;
    if (!popup_rectangle(scene->kind, items, styles, scene->anchor, scene->viewport, scene->preferred_width,
                         scene->prefer_above, feedback_height, &below, &rectangle))
        return false;
#if defined(MAICORD_TOUCH_SHELL)
    if (sheet)
        rectangle = sheet_rectangle(items, styles, scene->viewport, feedback_height,
                                    sheet_title_height(*scene, scene->viewport));
    if (card) rectangle = card_rectangle(scene->card, items, styles, scene->viewport);
    if (suggestions && !suggestion_rectangle(*scene, items.count, scene->anchor, scene->viewport, &rectangle))
        return false;
#endif
    panel->spec.style =
        panel_style(rectangle.left - scene->viewport.left, rectangle.top - scene->viewport.top,
                    ui_rect_width(rectangle), ui_rect_height(rectangle),
                    sheet && quick_reaction_strip(items),
                    scrollable_menu(scene->kind),
                    feedback_height, styles);
#if defined(MAICORD_TOUCH_SHELL)
    if (sheet) panel->spec.style.padding = sheet_padding(*scene, scene->viewport, feedback_height);
    if (card) panel->spec.style.padding = UiInsets{};
    if (suggestions) panel->spec.style.padding = suggestion_padding(*scene);
#endif
    for (u32 i = 0; i < items.count; ++i) {
        layout(scene->rows[i].widget)->spec.style =
            row_style(*scene, items[i], i, false, items, ui_rect_width(rectangle) - 2.f * padding, styles);
        layout(scene->rows[i].label)->spec.style = label_style(items[i], styles);
    }
    if (!ui_widget_manager_layout_rectangle(&scene->widgets, scene->viewport).ok()) return false;
    UiWidgetScrollGeometry scroll{};
    if (scrollable_menu(scene->kind) &&
        !ui_widget_scroll_geometry(scene->widgets, scene->panel, &scroll))
        return false;
    scene->scroll_max = scroll.maximum.y;
    scene->scroll_offset = panel->scroll_offset.y;
    scene->rectangle = rectangle;
    scene->theme_styles = bound;
    scene->theme_geometry_revision = revision;
    saturating_increment(scene->revision);
    return true;
}

// Content fitting measures each row's label and second line on one line (in a box wider than any menu), then the
// second lines wrapped to their slot; the tags keep the three measurements apart in the cache.
inline constexpr float kPopupFitMeasureWidth = 4096.f, kPopupFitMeasureHeight = 1024.f;
inline constexpr u16 kPopupFitLabelTag = 0x4d4c, kPopupFitDetailTag = 0x4d44, kPopupFitWrapTag = 0x4d57;
// A menu row text's width on one line, or its line count wrapped to width; false without a measurement.
bool measure_row_text(UiTextMeasureCache* measure, const PopupScene& scene, Utf8View text, u16 tag, float width,
                      bool wrap, UiTextMeasureValue* value) noexcept {
    return text.bytes &&
           ui_text_measure_cache_measure(
               measure,
               {{scene.owner_id, hash64_words(kHash64Seed, text.data, text.bytes), 0, tag, 0}, text, {},
                {maximum(1.f, width),
                 wrap ? kPopupFitMeasureHeight
                      : menu_metrics(scene.themed_menu ? scene.theme_styles : nullptr).menu_detail_height},
                !wrap},
               value)
               .ok();
}

} // namespace

bool popup_scene_initialize_owned(PopupScene* scene, u32 item_capacity, Slice<UiWidget> widgets,
                                  Slice<UiLayoutNode> layout_nodes) noexcept {
    if (item_capacity == 0 || scene->owned_storage.base || !widgets.data || widgets.count < 2 || !layout_nodes.data ||
        layout_nodes.count < widgets.count)
        return false;
    reset_value<PopupScene>(scene);
    scene->selected_index = ~0u;
    if (!ui_widget_manager_initialize(&scene->widgets, widgets, layout_nodes) ||
        !arena_initialize(&scene->owned_storage, storage_bytes(item_capacity), 0, 4 * 1024, ArenaTag::ui)) {
        reset_value<PopupScene>(scene);
        return false;
    }
    scene->owned_capacity = item_capacity;
    return true;
}

void popup_scene_release(PopupScene* scene) noexcept {
    arena_release(&scene->owned_storage);
    reset_value<PopupScene>(scene);
}

bool popup_scene_bind_theme_styles(PopupScene* scene, const UiResolvedThemeStyles* styles) noexcept {
    if (styles && !styles->ready) return false;
    const u32 revision = styles ? styles->geometry_revision : 0;
    if (scene->theme_styles == styles && scene->theme_geometry_revision == revision) return false;
    if (!scene->active || !scene->themed_menu) {
        scene->theme_styles = styles;
        scene->theme_geometry_revision = revision;
        return true;
    }
    return reflow(scene, styles, revision);
}

bool popup_scene_fit_content(PopupScene* scene, UiTextMeasureCache* measure, float maximum_width) noexcept {
    if (!scene->active || !ui_coordinate_valid(maximum_width)) return false;
    const ConstSlice<PopupItem> items{scene->items.data, scene->item_count};
    if (!measure || scene->kind == PopupKind::autocomplete || popup_items_command_picker(items) ||
        quick_reaction_strip(items))
        return true;
    // How much wider the widest row's label or second line wants the menu, measured in the slots it has now.
    float grow = 0;
    for (u32 i = 0; i < items.count; ++i) {
        const PopupItem& item = items[i];
        UiMenuRowGeometry geometry{};
        UiTextMeasureValue label{}, detail{};
        if (!popup_item_menu_row(item) || popup_item_placeholder(item) ||
            !popup_scene_menu_row_geometry(*scene, i, &geometry))
            continue;
        if (measure_row_text(measure, *scene, item.label, kPopupFitLabelTag, kPopupFitMeasureWidth, false, &label))
            grow = maximum(grow, label.size.width - ui_rect_width(geometry.primary));
        if (item.presentation.secondary_line &&
            measure_row_text(measure, *scene, item.detail, kPopupFitDetailTag, kPopupFitMeasureWidth, false, &detail))
            grow = maximum(grow, detail.size.width - ui_rect_width(geometry.detail));
    }
    // One DIP over the measured width absorbs the shaper's sub-pixel rounding.
    const float width = minimum(maximum_width, ui_rect_width(scene->rectangle) + grow + 1.f);
    if (grow > 0 && width > scene->preferred_width) {
        scene->preferred_width = width;
        if (!reflow(scene, scene->theme_styles, scene->theme_geometry_revision)) return false;
    }
    // A second line still wider than its slot wraps onto the lines below it, as the official client's menus do.
    bool wrapped = false;
    for (u32 i = 0; i < items.count; ++i) {
        PopupItem& item = scene->items[i];
        UiMenuRowGeometry geometry{};
        UiTextMeasureValue detail{};
        if (!popup_item_menu_row(item) || !item.presentation.secondary_line || popup_item_placeholder(item) ||
            !popup_scene_menu_row_geometry(*scene, i, &geometry) ||
            !measure_row_text(measure, *scene, item.detail, kPopupFitWrapTag, ui_rect_width(geometry.detail), true,
                              &detail))
            continue;
        const u8 extra = static_cast<u8>(minimum<u32>(kUiMenuDetailLinesMaximum, maximum(1u, detail.line_count)) - 1);
        wrapped = wrapped || extra != item.presentation.extra_detail_lines;
        item.presentation.extra_detail_lines = extra;
    }
    return !wrapped || reflow(scene, scene->theme_styles, scene->theme_geometry_revision);
}

namespace {
PopupSceneResult open_popup(PopupScene* scene, PopupKind kind, u64 owner_id, const ConstSlice<PopupItem>& items,
                            const UiRect& anchor, const UiRect& viewport, float preferred_width, bool prefer_above,
                            float grid_scroll_fraction, float category_scroll_fraction, u32 source_revision,
                            const UiPopupFeedback* feedback, bool below_request) noexcept {
    const u32 available_items = scene->items.data ? scene->items.count : scene->owned_capacity;
    const bool picker = items.data && items.count && popup_items_command_picker(items);
    const bool discovery = picker && picker_discovery(items);
    if (owner_id == 0 ||
        !items.data || items.count == 0 || items.count > available_items ||
        !ui_rect_valid_or_empty(anchor) || !ui_rect_valid_or_empty(viewport) ||
        !ui_rect_has_area(viewport) || !ui_coordinate_valid(preferred_width) ||
        (kind != PopupKind::autocomplete && preferred_width < 96.0f) ||
        // Fractions of the first scrolled item: a picker body item with the
        // gap after it plus the list inset, a rail slot plus its lead; query
        // results and option lists scroll as a whole.
        !ui_coordinate_valid(grid_scroll_fraction) || grid_scroll_fraction < 0.0f ||
        (discovery && grid_scroll_fraction >= kCommandRowHeight + kCommandSectionGap + kCommandListInset) ||
        (!picker && grid_scroll_fraction >= 56.0f) ||
        !ui_coordinate_valid(category_scroll_fraction) || category_scroll_fraction < 0 ||
        category_scroll_fraction >= (discovery ? kCommandRailStride + kCommandRailDivider + kCommandRailLead : 40.0f) ||
        (picker && !discovery && category_scroll_fraction != 0)) {
        return failure(PopupSceneError::invalid_input);
    }
    // Hosts always pass a feedback style (ui_popup_feedback_style() or the volume footer's constants).
    if (feedback && (picker || kind == PopupKind::autocomplete || (!feedback->text.data && feedback->text.bytes) ||
                     feedback->text.bytes > 256 || !utf8_validate(feedback->text).valid))
        return failure(PopupSceneError::invalid_input);
    const UiPopupFeedback admitted_feedback = feedback ? *feedback : UiPopupFeedback{};
    const float feedback_height = feedback ? admitted_feedback.style.height : 0;
    // Command autocomplete adds independent rail/body viewports. Preflight the
    // whole tree before resetting a retained popup or materializing its arrays.
    const u32 fixed_widgets = discovery ? 4u : picker ? 3u : 2u;
    if (items.count > (kInvalidUiWidgetSlot - fixed_widgets) / kPopupWidgetsPerItem)
        return failure(PopupSceneError::capacity);
    bool has_quick_reaction = false;
    for (u32 index = 0; index < items.count; ++index) {
        const PopupItem& item = items[index];
        // A picker rail category or section header may carry a leading icon
        // instead of an avatar; a pinned header is a discovery section header.
        const bool picker_icon = (item.flags & (popup_item_command_category | popup_item_command_section)) &&
                                 item.presentation.icon_plus_one && !item.presentation.secondary_line &&
                                 !item.presentation.trailing_icon;
#if defined(MAICORD_TOUCH_SHELL)
        // A sheet's Add reaction tile shows a glyph (popup_item_sheet_nudge).
        const bool tile_icon = (item.flags & popup_item_quick_reaction) && item.presentation.icon_plus_one &&
                               !item.presentation.secondary_line && !item.presentation.trailing_icon;
#else
        constexpr bool tile_icon = false;
#endif
        if (!ui_menu_row_presentation_valid(item.presentation) ||
            (!popup_item_menu_row(item) && !picker_icon && !tile_icon &&
             (item.presentation.icon_plus_one || item.presentation.secondary_line ||
              item.presentation.trailing_icon)) ||
            (item.presentation.icon_plus_one &&
             (item.flags & (popup_item_avatar | popup_item_emoji_preview | popup_item_guild_icon))) ||
            ((item.flags & popup_item_command_category) && !picker) ||
            ((item.flags & popup_item_command_section) && !picker) ||
            ((item.flags & popup_item_command_pinned) &&
             (!discovery || !(item.flags & popup_item_command_section)))) {
            return failure(PopupSceneError::invalid_input);
        }
        if (item.regional_flag) {
            char target[kRegionalFlagSvgTargetBytes];
            if (!(item.flags & popup_item_emoji_preview) || item.media_id ||
                (item.flags & (popup_item_custom_emoji | popup_item_avatar | popup_item_guild_icon)) ||
                !regional_flag_svg_target(item.regional_flag, {target, sizeof(target)}))
                return failure(PopupSceneError::invalid_input);
        }
        has_quick_reaction = has_quick_reaction || (item.flags & popup_item_quick_reaction) != 0;
#if defined(MAICORD_TOUCH_SHELL)
        // A group title without a link has no action (0 is no action).
        const bool actionless = (item.flags & popup_item_group_title) && !(item.flags & popup_item_enabled);
#else
        constexpr bool actionless = false;
#endif
        if ((item.action == 0 && !actionless) || !item.label.data || item.label.bytes == 0 ||
            (item.flags &
             static_cast<u16>(~(popup_item_enabled | popup_item_danger | popup_item_separator_before |
                                popup_item_checked | popup_item_emoji | popup_item_custom_emoji |
                                popup_item_quick_reaction | popup_item_avatar | popup_item_emoji_preview |
                                popup_item_guild_icon | popup_item_command_row |
                                popup_item_command_category | popup_item_command_section |
                                popup_item_command_pinned | kSheetItemFlags))) != 0 ||
            ((!item.detail.data && item.detail.bytes) || !utf8_validate(item.detail).valid) ||
            item.status > 4 ||
            (item.status && !(item.flags & popup_item_avatar) &&
             (!popup_item_menu_row(item) || !item.presentation.icon_plus_one)) ||
            ((item.flags & popup_item_avatar) &&
             (!item.media_id ||
              (item.flags & (popup_item_emoji | popup_item_custom_emoji | popup_item_quick_reaction)))) ||
            ((item.flags & popup_item_custom_emoji) != 0 &&
             ((item.flags & popup_item_emoji) == 0 || item.media_id == 0))) {
            return failure(PopupSceneError::invalid_input);
        }
        for (u32 previous = 0; previous < index && !actionless; ++previous) {
            if (items[previous].action == item.action) return failure(PopupSceneError::invalid_input);
        }
    }
    const bool quick_strip = quick_reaction_strip(items);
#if defined(MAICORD_TOUCH_SHELL)
    // A sheet lays its rows out as a touch sheet's (sheet_styles), its reaction strip's too.
    const bool sheet = popup_scene_sheet(*scene, kind), card = popup_scene_card(*scene),
               suggestions = popup_scene_suggestions(*scene, kind, items);
    const auto* styles = picker        ? nullptr
                         : sheet       ? sheet_styles(scene->theme_styles)
                         : card        ? card_styles(scene->theme_styles)
                         : suggestions ? suggestion_styles(scene->theme_styles)
                                       : (!quick_strip ? scene->theme_styles : nullptr);
    const float padding = picker || card || suggestions ? 0.f
                          : sheet                       ? kUiTouchCardMargin
                                                        : menu_metrics(styles).menu_padding;
#else
    const auto* styles = !picker && !quick_strip ? scene->theme_styles : nullptr;
    const float padding = picker ? 0.f : menu_metrics(styles).menu_padding;
#endif
    const bool scrollable = !picker && scrollable_menu(kind);
    if (has_quick_reaction && (kind != PopupKind::context_menu || !quick_strip))
        return failure(PopupSceneError::invalid_input);
    const u32 required_widgets = fixed_widgets + items.count * kPopupWidgetsPerItem;
    if (!ui_widget_manager_reserve(&scene->widgets, required_widgets))
        return failure(PopupSceneError::capacity);
    if ((!scene->items.data || !scene->rows.data) && !materialize_owned_storage(scene))
        return failure(PopupSceneError::capacity);
    UiRect rectangle{};
    // A follow-up menu replacing a header popout keeps its placement.
    bool below = kind != PopupKind::autocomplete && !picker && !quick_strip &&
                 (below_request || (scene->anchored_below && ui_rect_equal(anchor, scene->anchor)));
    if (!popup_rectangle(kind, items, styles, anchor, viewport, preferred_width, prefer_above, feedback_height, &below,
                         &rectangle))
        return {PopupSceneError::none, popup_scene_close(scene)};
#if defined(MAICORD_TOUCH_SHELL)
    if (sheet)
        rectangle = sheet_rectangle(items, styles, viewport, feedback_height, sheet_title_height(*scene, viewport));
    if (card) rectangle = card_rectangle(scene->card, items, styles, viewport);
    if (suggestions && !suggestion_rectangle(*scene, items.count, anchor, viewport, &rectangle))
        return {PopupSceneError::none, popup_scene_close(scene)};
#endif
    const bool anchored_below = below;
    // Reflowing live composer suggestions, or an owner's rebuild of its open popup (content_update), is a content
    // update, not a new popup lifetime. Keep the entrance clock stable while rows/size change.
    const bool continuing = scene->active && scene->kind == kind && scene->owner_id == owner_id &&
                            (kind == PopupKind::autocomplete || scene->content_update);
    const float width = ui_rect_width(rectangle);
    const float height = ui_rect_height(rectangle);
    ui_widget_manager_reset(&scene->widgets);
    // The picker's rail and body run to the panel edges; their rows own the insets.
    UiLayoutStyle panel_layout =
        panel_style(rectangle.left - viewport.left, rectangle.top - viewport.top, width, height,
                    quick_strip || picker, scrollable, feedback_height, styles);
    if (picker) panel_layout.padding = UiInsets{};
#if defined(MAICORD_TOUCH_SHELL)
    if (sheet) panel_layout.padding = sheet_padding(*scene, viewport, feedback_height);
    if (card) panel_layout.padding = UiInsets{};
    if (suggestions) panel_layout.padding = suggestion_padding(*scene);
#endif
    const UiWidgetResult root = ui_widget_manager_add_keyed(
        &scene->widgets, ui_widget_invalid_handle(), kPopupRootId, UiWidgetKind::container, ui_widget_none,
        "PopupRoot", root_style());
    const UiWidgetResult panel =
        root.ok() ? ui_widget_manager_add_keyed(&scene->widgets, root.handle, kPopupPanelId,
                                                scrollable ? UiWidgetKind::scroll_view : UiWidgetKind::container,
                                                ui_widget_none, "PopupPanel", panel_layout)
                  : UiWidgetResult{};
    if (!root.ok() || !panel.ok()) return failure(PopupSceneError::widget);
    UiWidgetHandle command_rail{}, command_body{};
    const float rail_width = discovery ? kCommandRailColumn : 0.f;
    if (picker) {
        for (u32 column = discovery ? 0u : 1u; column != 2; ++column) {
            // The rail is an inset card; the body takes the rest of the panel.
            const float inset = column ? 0.f : kCommandRailInset;
            auto style = ui_layout_style();
            style.width = ui_layout_fixed(column ? maximum(1.f, width - rail_width) : kCommandRailWidth);
            style.height = ui_layout_fixed(maximum(0.f, height - 2.f * inset));
            style.margin.left = column ? rail_width : inset;
            style.margin.top = inset;
            style.horizontal_alignment = UiLayoutAlignment::start;
            style.flags = ui_layout_node_visible | ui_layout_node_clip_children |
                          ui_layout_node_scroll_vertical | ui_layout_node_allow_overlap |
                          ui_layout_node_allow_zero_size;
            const auto child = ui_widget_manager_add_keyed(&scene->widgets, panel.handle, 0x10000u + column,
                                                           UiWidgetKind::scroll_view, ui_widget_none,
                                                           "CommandViewport", style);
            if (!child.ok()) return failure(PopupSceneError::widget);
            (column ? command_body : command_rail) = child.handle;
        }
    }
    scene->icon_column = menu_icon_column(items);
    scene->avatar_column = menu_avatar_column(items);
    for (u32 index = 0; index < items.count; ++index) {
        scene->items[index] = items[index];
        const u32 id = 3u + index * kPopupWidgetsPerItem;
        const bool enabled = item_enabled(items[index]);
        const bool quick = quick_strip && (items[index].flags & popup_item_quick_reaction);
        const Utf8View row_name = quick ? utf8_literal("QuickReaction") : utf8_literal("PopupItem");
        const UiWidgetResult row = ui_widget_manager_add_keyed(
            &scene->widgets,
            picker ? ((items[index].flags & popup_item_command_category) ? command_rail : command_body)
                   : panel.handle,
            id, UiWidgetKind::button,
            static_cast<u16>(ui_widget_hit_test | ui_widget_focusable | (enabled ? ui_widget_enabled : 0)),
            row_name.data, row_name.bytes,
            picker ? picker_row_style(items, index, width - rail_width, grid_scroll_fraction)
                   : row_style(*scene, items[index], index, quick_strip, items, width - 2.0f * padding, styles));
        const Utf8View label_name = quick ? utf8_literal("QuickReactionLabel") : utf8_literal("PopupItemLabel");
        const UiWidgetResult label =
            row.ok() ? ui_widget_manager_add_keyed(&scene->widgets, row.handle, id + 1u, UiWidgetKind::text,
                                                   ui_widget_enabled, label_name.data, label_name.bytes,
                                                   label_style(items[index], styles))
                     : UiWidgetResult{};
        if (!row.ok() || !label.ok()) return failure(PopupSceneError::widget);
        scene->rows[index] = PopupRowWidget{row.handle, label.handle, index};
    }
    if (!ui_widget_manager_layout_rectangle(&scene->widgets, viewport).ok())
        return failure(PopupSceneError::layout);
    if (picker) {
        const auto* rail = ui_widget_manager_resolve(&scene->widgets, command_rail);
        const auto* body = ui_widget_manager_resolve(&scene->widgets, command_body);
        if ((discovery && (!rail ||
            !ui_widget_manager_set_scroll(&scene->widgets, command_rail, {0, category_scroll_fraction}))) || !body ||
            !ui_widget_manager_set_scroll(&scene->widgets, command_body, {0, grid_scroll_fraction}) ||
            !ui_widget_manager_layout_rectangle(&scene->widgets, viewport).ok())
            return failure(PopupSceneError::layout);
    }
    UiWidgetScrollGeometry scroll_geometry{};
    if (scrollable && !ui_widget_scroll_geometry(scene->widgets, panel.handle, &scroll_geometry))
        return failure(PopupSceneError::layout);
    scene->root = root.handle;
    scene->panel = panel.handle;
    scene->viewport = viewport;
    scene->anchor = anchor;
    scene->rectangle = rectangle;
    scene->owner_id = owner_id;
    scene->source_revision = source_revision;
    scene->feedback = admitted_feedback;
    scene->feedback_reserved = feedback != nullptr;
    scene->item_count = items.count;
#if defined(MAICORD_TOUCH_SHELL)
    scene->switch_flip.key = 0; // a new popup's switches rest
#endif
    // The picker's owner places its own keyboard selection (none on open).
    scene->selected_index = picker ? ~0u : first_enabled(*scene);
    scene->pointer_selection = false;
    scene->preferred_width = preferred_width;
    scene->scroll_offset = 0.0f;
    scene->picker_scroll_offset = scene->picker_scroll_extent = 0.0f;
    scene->scroll_max = scroll_geometry.maximum.y;
    scene->kind = kind;
    scene->themed_menu = styles != nullptr || (!picker && !quick_strip);
    scene->theme_geometry_revision = scene->theme_styles ? scene->theme_styles->geometry_revision : 0;
    scene->panel_material = PopupPanelMaterial::tinted;
    scene->prefer_above = prefer_above;
    scene->anchored_below = anchored_below;
    scene->active = true;
    if (!continuing) saturating_increment(scene->opens);
    saturating_increment(scene->revision);
    if (scene->selected_index != ~0u) {
        bool revealed = false;
        if (!ui_widget_manager_focus(&scene->widgets, scene->rows[scene->selected_index].widget) ||
            !reveal_selection(scene, &revealed))
            return failure(PopupSceneError::layout);
    }
    return PopupSceneResult{PopupSceneError::none, true};
}
} // namespace

PopupSceneResult popup_scene_open(PopupScene* scene, PopupKind kind, u64 owner_id,
                                  const ConstSlice<PopupItem>& items, const UiRect& anchor, const UiRect& viewport,
                                  float preferred_width, bool prefer_above, float grid_scroll_fraction,
                                  float category_scroll_fraction, u32 source_revision,
                                  const UiPopupFeedback* feedback) noexcept {
    return open_popup(scene, kind, owner_id, items, anchor, viewport, preferred_width, prefer_above,
                      grid_scroll_fraction, category_scroll_fraction, source_revision, feedback, false);
}

PopupSceneResult popup_scene_open_below(PopupScene* scene, u64 owner_id, ConstSlice<PopupItem> items,
                                        const UiRect& anchor, const UiRect& viewport, float preferred_width) noexcept {
    return open_popup(scene, PopupKind::context_menu, owner_id, items, anchor, viewport, preferred_width, false, 0.f,
                      0.f, 0, nullptr, true);
}

void popup_scene_set_gradient_panel(PopupScene* scene) noexcept {
    if (scene->panel_material != PopupPanelMaterial::gradient) {
        scene->panel_material = PopupPanelMaterial::gradient;
        ++scene->revision;
    }
}

bool popup_scene_close(PopupScene* scene) noexcept {
    const bool changed = scene->active;
    scene->active = false;
    scene->kind = PopupKind::none;
    scene->owner_id = 0;
    scene->source_revision = 0;
    reset_value(&scene->feedback);
    scene->feedback_reserved = false;
    scene->item_count = 0;
#if defined(MAICORD_TOUCH_SHELL)
    scene->sheet_title = scene->sheet_subtitle = {};
    scene->sheet_title_start = false;
    scene->sheet_picture = {};
    scene->sheet_picture_width = scene->sheet_picture_height = 0;
    scene->sheet_button_width = 0;
    scene->card = {};
    scene->suggestion_title = {};
#endif
    scene->selected_index = ~0u;
    scene->pointer_selection = false;
    scene->scroll_offset = 0.0f;
    scene->picker_scroll_offset = scene->picker_scroll_extent = 0.0f;
    scene->scroll_max = 0.0f;
    ui_widget_manager_reset(&scene->widgets);
    if (changed) {
        saturating_increment(scene->closes);
        saturating_increment(scene->revision);
    }
    return changed;
}

#if defined(MAICORD_TOUCH_SHELL)
bool popup_scene_set_item_switch(PopupScene* scene, u32 index, bool on) noexcept {
    if (!scene->active || index >= scene->item_count || !(scene->items[index].media_flags & kPopupItemSheetSwitch))
        return false;
    auto& flags = scene->items[index].media_flags;
    if (((flags & kPopupItemSheetSwitchOn) != 0) != on)
        ui_touch_switch_flip(&scene->switch_flip, index + 1u, on);
    flags = static_cast<u8>(on ? flags | kPopupItemSheetSwitchOn : flags & ~kPopupItemSheetSwitchOn);
    saturating_increment(scene->revision);
    return true;
}

bool popup_scene_tick_switch(PopupScene* scene, u64 now_ms, bool reduced_motion) noexcept {
    if (!scene->active || !ui_touch_switch_tick(&scene->switch_flip, now_ms, reduced_motion)) return false;
    saturating_increment(scene->revision);
    return true;
}
#endif

PopupHit popup_scene_hit_test(const PopupScene& scene, float x, float y) noexcept {
    if (!scene.active || !ui_coordinate_valid(x) || !ui_coordinate_valid(y)) return PopupHit{};
    const bool inside = ui_rect_contains(scene.rectangle, x, y);
    // Rows scrolled out of the panel are clipped away, so only the shown run can take the point.
    u32 first = 0, end = 0;
    popup_scene_visible_rows(scene, &first, &end);
    for (u32 remaining = end; remaining != first; --remaining) {
        const u32 index = remaining - 1;
        PopupItemLayout layout{};
        if (popup_scene_resolve_item_layout(scene, index, &layout) &&
            ui_rect_contains(layout.row->rectangle, x, y) &&
            ui_rect_contains(layout.clip_rectangle, x, y)) {
#if defined(MAICORD_TOUCH_SHELL)
            // A group title takes a tap only on its link (its detail).
            UiMenuRowGeometry geometry{};
            if ((scene.items[index].flags & popup_item_group_title) && !popup_item_sheet_nudge(scene.items[index]) &&
                !(popup_scene_menu_row_geometry(scene, index, &geometry) && ui_rect_contains(geometry.detail, x, y)))
                break;
#endif
            return PopupHit{scene.items[index].action, index, true, item_enabled(scene.items[index])};
        }
    }
    return PopupHit{0, ~0u, inside, false};
}

bool popup_scene_set_hover(PopupScene* scene, float x, float y, bool* changed) noexcept {
    if (!scene->active || !ui_coordinate_valid(x) || !ui_coordinate_valid(y)) return false;
    const PopupHit hit = popup_scene_hit_test(*scene, x, y);
    const u32 next = hit.enabled ? hit.source_index : ~0u;
    // Padding, disabled rows and leaving the surface only end pointer hover.
    // Keep the last actionable row highlighted so Enter and the next arrow
    // continue from the selection the user can still see.
    *changed = next != ~0u && next != scene->selected_index;
    if (next == ~0u) return ui_widget_manager_hover(&scene->widgets, ui_widget_invalid_handle());
    const auto target = scene->rows[next].widget;
    if (!ui_widget_manager_focus(&scene->widgets, target) ||
        !ui_widget_manager_hover(&scene->widgets, target))
        return false;
    scene->selected_index = next;
    scene->pointer_selection = true;
    return true;
}

bool popup_scene_move_selection(PopupScene* scene, i32 direction, bool* changed) noexcept {
    if (!scene->active || direction == 0 || scene->item_count == 0) return false;
    const u32 old = scene->selected_index;
    u32 cursor = old != ~0u ? old : (direction > 0 ? scene->item_count - 1u : 0u);
    for (u32 step = 0; step < scene->item_count; ++step) {
        cursor = direction > 0 ? (cursor + 1u) % scene->item_count
                               : (cursor == 0 ? scene->item_count - 1u : cursor - 1u);
        if (item_enabled(scene->items[cursor])) {
            scene->selected_index = cursor;
            scene->pointer_selection = false;
            ui_widget_manager_focus(&scene->widgets, scene->rows[cursor].widget);
            ui_widget_manager_hover(&scene->widgets, scene->rows[cursor].widget);
            *changed = cursor != old;
            return reveal_selection(scene, changed);
        }
    }
    *changed = false;
    return true;
}

bool popup_scene_scroll(PopupScene* scene, float delta, bool* changed) noexcept {
    if (!scene->active || !scrollable_menu(scene->kind) ||
        !ui_coordinate_valid(delta))
        return false;
    UiWidget* panel = ui_widget_manager_resolve(&scene->widgets, scene->panel);
    const auto* panel_node = popup_scene_layout_node(*scene, scene->panel);
    // Command children own their own offsets.
    if (!panel || !panel_node || !(panel_node->spec.style.flags & ui_layout_node_scroll_vertical))
        return false;
    const float next = minimum(maximum(scene->scroll_offset + delta, 0.0f), scene->scroll_max);
    *changed = next != scene->scroll_offset;
    if (!*changed) return true;
    // Only the offset changed since the last layout, so the measured sizes stand and the nodes are only placed.
    if (!ui_widget_manager_set_scroll(&scene->widgets, scene->panel, UiPoint{0.0f, next}) ||
        !ui_widget_manager_layout_rectangle(&scene->widgets, scene->viewport, true).ok())
        return false;
    scene->scroll_offset = next;
    saturating_increment(scene->revision);
    return true;
}

bool popup_scene_page_selection(PopupScene* scene, bool reverse, bool* changed) noexcept {
    if (scene->items[0].flags & popup_item_command_category) return false;
    const auto* panel = popup_scene_layout_node(*scene, scene->panel);
    if (!panel || !(panel->spec.style.flags & ui_layout_node_scroll_vertical)) return false;
    const bool quick_strip = quick_reaction_strip({scene->items.data, scene->item_count});
    u32 quick_index = ~0u;
    if (quick_strip) {
        if (scene->selected_index < kPopupQuickReactionCount &&
            item_enabled(scene->items[scene->selected_index]))
            quick_index = scene->selected_index;
        else
            for (u32 index = 0; index < kPopupQuickReactionCount; ++index)
                if (item_enabled(scene->items[index])) {
                    quick_index = index;
                    break;
                }
    }
    PopupPageSource source{scene, panel, quick_index, quick_strip};
    const u32 count = scene->item_count - (quick_strip ? kPopupQuickReactionCount - 1 : 0);
    const u32 current = scene->selected_index >= scene->item_count ? kUiListNoSelection
                        : !quick_strip                             ? scene->selected_index
                        : scene->selected_index < kPopupQuickReactionCount
                            ? 0
                            : scene->selected_index - kPopupQuickReactionCount + 1;
    const u64 viewport = ui_extent_units(ui_rect_height(panel->content_rectangle));
    const auto target = ui_list_page(count, current, ui_extent_units(scene->scroll_offset), viewport,
                                     viewport + ui_extent_units(scene->scroll_max), reverse, page_bounds,
                                     page_eligible, &source);
    if (!target.ok()) return false;
    const u32 index = page_source_index(source, target.index);
    const float offset = minimum(ui_extent_dips(target.scroll_units), scene->scroll_max);
    bool scrolled = false;
    if (!popup_scene_scroll(scene, offset - scene->scroll_offset, &scrolled)) return false;
    *changed = scrolled || scene->selected_index != index;
    scene->selected_index = index;
    scene->pointer_selection = false;
    return ui_widget_manager_focus(&scene->widgets, scene->rows[index].widget) &&
           ui_widget_manager_hover(&scene->widgets, scene->rows[index].widget);
}

bool popup_scene_select_index(PopupScene* scene, u32 index, bool* changed) noexcept {
    if (!scene->active || index >= scene->item_count ||
        !item_enabled(scene->items[index]))
        return false;
    const u32 previous = scene->selected_index;
    scene->selected_index = index;
    scene->pointer_selection = false;
    ui_widget_manager_focus(&scene->widgets, scene->rows[index].widget);
    ui_widget_manager_hover(&scene->widgets, scene->rows[index].widget);
    *changed = previous != index;
    return reveal_selection(scene, changed);
}

u32 popup_scene_selected_action(const PopupScene& scene) noexcept {
    return scene.active && scene.selected_index < scene.item_count &&
                   item_enabled(scene.items[scene.selected_index])
               ? scene.items[scene.selected_index].action
               : 0;
}

const UiLayoutNode* popup_scene_layout_node(const PopupScene& scene, UiWidgetHandle widget) noexcept {
    return ui_widget_manager_layout_node(scene.widgets, widget);
}

UiRect popup_scene_picker_body(const PopupScene& scene) noexcept {
    const ConstSlice<PopupItem> items{scene.items.data, scene.item_count};
    const auto* panel = scene.active ? popup_scene_layout_node(scene, scene.panel) : nullptr;
    if (!panel || !popup_items_command_picker(items)) return {};
    UiRect body = panel->rectangle;
    if (picker_discovery(items)) body.left = minimum(body.right, body.left + kCommandRailColumn);
    return body;
}

UiRect popup_scene_picker_rail(const PopupScene& scene) noexcept {
    const ConstSlice<PopupItem> items{scene.items.data, scene.item_count};
    const auto* panel = scene.active ? popup_scene_layout_node(scene, scene.panel) : nullptr;
    if (!panel || !popup_items_command_picker(items) || !picker_discovery(items)) return {};
    const UiRect p = panel->rectangle;
    const float top = minimum(p.bottom, p.top + kCommandRailInset);
    const float left = minimum(p.right, p.left + kCommandRailInset);
    return {left, top, minimum(p.right, left + kCommandRailWidth), maximum(top, p.bottom - kCommandRailInset)};
}

float popup_scene_scroll_step(const PopupScene& scene) noexcept {
    return menu_metrics(scene.themed_menu ? scene.theme_styles : nullptr).menu_compact_height;
}

UiRect popup_feedback_rectangle(const PopupScene& scene) noexcept {
    if (!scene.active || !scene.feedback_reserved) return {};
    const auto* panel = popup_scene_layout_node(scene, scene.panel);
    if (!panel) return {};
    const float padding = menu_metrics(scene.themed_menu ? scene.theme_styles : nullptr).menu_padding;
    auto r = panel->rectangle;
    r.left += padding;
    r.right -= padding;
    r.bottom -= padding;
    r.top = maximum(panel->rectangle.top + padding, r.bottom - scene.feedback.style.height);
    return ui_rect_intersection(r, scene.viewport);
}

UiRect popup_feedback_slider(const PopupScene& scene) noexcept {
    const UiRect r = popup_feedback_rectangle(scene);
    if (scene.feedback.slider_count < 2 || !ui_rect_has_area(r)) return {};
    const float inset = scene.feedback.style.text_inset;
    return {r.left + inset, maximum(r.top, r.bottom - 30), r.right - inset, r.bottom - 6};
}

bool popup_scene_set_feedback_slider(PopupScene* scene, u16 value) noexcept {
    if (!scene->active || scene->feedback.slider_count < 2 || value >= scene->feedback.slider_count ||
        scene->feedback.slider_value == value)
        return false;
    scene->feedback.slider_value = value;
    saturating_increment(scene->revision);
    return true;
}

bool popup_scene_set_feedback(PopupScene* scene, const Utf8View& text, bool error) noexcept {
    if (!scene->active || !scene->feedback_reserved || text.bytes > 256 ||
        (!text.data && text.bytes) || !utf8_validate(text).valid)
        return false;
    if (!utf8_equal(scene->feedback.text, text) || scene->feedback.error != error) {
        scene->feedback.text = text;
        scene->feedback.error = error;
        saturating_increment(scene->revision);
    }
    return true;
}

bool popup_scene_resolve_item_layout(const PopupScene& scene, u32 index, PopupItemLayout* layout) noexcept {
    reset_value<PopupItemLayout>(layout);
    if (index >= scene.item_count) return false;
    const UiLayoutNode* panel = popup_scene_layout_node(scene, scene.panel);
    const UiLayoutNode* row = popup_scene_layout_node(scene, scene.rows[index].widget);
    const UiLayoutNode* label = popup_scene_layout_node(scene, scene.rows[index].label);
    if (!panel || !row || !label || !ui_rect_has_area(panel->rectangle) ||
        !ui_rect_has_area(row->rectangle) || !ui_rect_has_area(label->rectangle) ||
        !contains_rectangle(row->content_rectangle, label->rectangle))
        return false;
    UiRect clip = ui_rect_intersection(panel->rectangle, label->clip_rectangle);
    if (scene.feedback_reserved) clip.bottom = minimum(clip.bottom, popup_feedback_rectangle(scene).top);
    const ConstSlice<PopupItem> items{scene.items.data, scene.item_count};
    const bool picker = popup_items_command_picker(items);
    if (picker) {
        // The rail card and the body column sit inside the panel; rows scrolled
        // under a pinned section header are hidden (and unhittable) beneath it.
        UiRect column = panel->rectangle;
        const bool rail = (scene.items[index].flags & popup_item_command_category) != 0;
        if (picker_discovery(items))
            column = rail ? popup_scene_picker_rail(scene) : popup_scene_picker_body(scene);
        if (!rail && !(scene.items[index].flags & popup_item_command_pinned))
            for (u32 n = 0; n < items.count; ++n)
                if (items[n].flags & popup_item_command_pinned) {
                    if (const auto* pinned = popup_scene_layout_node(scene, scene.rows[n].widget))
                        column.top = minimum(column.bottom, maximum(column.top, pinned->rectangle.bottom));
                    break;
                }
        clip = ui_rect_intersection(clip, column);
    }
    // A picker row shows its own background, so any visible part counts.
    *layout = PopupItemLayout{row, label, clip,
                              ui_rect_has_area(ui_rect_intersection(picker ? row->rectangle : label->rectangle, clip))};
    return true;
}

void popup_scene_visible_rows(const PopupScene& scene, u32* first, u32* end) noexcept {
    const u32 count = minimum(scene.item_count, scene.rows.count);
    *first = 0;
    *end = count;
    const UiLayoutNode* panel = popup_scene_layout_node(scene, scene.panel);
    if (!panel || popup_items_command_picker({scene.items.data, count})) return;
    // A row without a layout node counts as shown, so the callers still meet it.
    const auto row = [&](u32 index) noexcept { return popup_scene_layout_node(scene, scene.rows[index].widget); };
    *first = sorted_lower_bound(count, [&](u32 middle) noexcept {
        const auto* node = row(middle);
        return node && node->rectangle.bottom <= panel->rectangle.top;
    });
    *end = sorted_lower_bound(
        count,
        [&](u32 middle) noexcept {
            const auto* node = row(middle);
            return !node || node->rectangle.top < panel->rectangle.bottom;
        },
        *first);
}

const UiThemeMetrics& popup_scene_metrics(const PopupScene& scene) noexcept {
    return menu_metrics(scene_styles(scene));
}

#if defined(MAICORD_TOUCH_SHELL)
UiRect popup_scene_sheet_picture(const PopupScene& scene) noexcept {
    const UiLayoutNode* panel = scene.active ? popup_scene_layout_node(scene, scene.panel) : nullptr;
    const UiRect size = sheet_picture_size(scene, scene.viewport);
    if (!panel || !popup_scene_sheet(scene, scene.kind) || !ui_rect_has_area(size)) return {};
    const UiRect& r = panel->rectangle;
    const float left = (r.left + r.right - size.right) * .5f,
                top = r.top + kUiTouchSheetContentTop + sheet_title_lines(scene);
    return {left, top, left + size.right, top + size.bottom};
}
void popup_items_sheet_cards(Slice<PopupItem> items, u32 count, u8 (*place)(const PopupItem&) noexcept) noexcept {
    for (u32 index = 1; index < count; ++index) {
        const PopupItem item = items[index];
        u32 slot = index;
        for (; slot && place(items[slot - 1]) > place(item); --slot) items[slot] = items[slot - 1];
        items[slot] = item;
    }
    for (u32 index = 0; index < count; ++index) {
        const bool first = index && (place(items[index]) >> 4) != (place(items[index - 1]) >> 4);
        items[index].flags = static_cast<u16>((items[index].flags & ~popup_item_separator_before) |
                                              (first ? popup_item_separator_before : 0));
    }
}
#endif

bool popup_scene_menu_row_geometry(const PopupScene& scene, u32 index,
                                   UiMenuRowGeometry* geometry) noexcept {
    if (index >= scene.item_count || !popup_item_menu_row(scene.items[index])) return false;
    PopupItemLayout layout{};
    if (!popup_scene_resolve_item_layout(scene, index, &layout)) return false;
    const PopupItem& item = scene.items[index];
    const auto* styles = scene_styles(scene);
    const auto& metrics = menu_metrics(styles);
    UiRect content = layout.label->content_rectangle;
    // The label column after the row's picture (popup_suggestion_picture on the suggestion card).
    const auto picture_label = [&]() noexcept {
#if defined(MAICORD_TOUCH_SHELL)
        if (popup_scene_suggestions(scene)) return popup_suggestion_label(layout.row->rectangle);
#endif
        return layout.row->rectangle.left + 48;
    };
    if (item.flags & (popup_item_avatar | popup_item_emoji_preview))
        content.left = minimum(content.right, picture_label());
    else if ((!popup_item_menu_presentation(item).icon_plus_one || popup_item_menu_presentation(item).trailing_icon) &&
             !(item.flags & (popup_item_guild_icon | kSheetTitleFlag)) && scene.icon_column) {
        // Rows without a leading icon (a trailing submenu chevron included)
        // keep their label in the menu's icon column.
        content.left = minimum(content.right, content.left + metrics.menu_icon + metrics.menu_gap);
    }
    // A checked row owns a separate trailing mark (a radio row its radio, a sheet's row opening another its chevron).
    // Reserve it before projecting existing icons, shortcut text and detail slots so their ordering stays intact.
#if defined(MAICORD_TOUCH_SHELL)
    if (item.media_flags & kPopupItemSheetSwitch) {
        // A switch (touch_table.hpp) at the row's end, as far from it as from the row's top.
        const float row = layout.row->rectangle.right - ui_touch_row_inset(ui_rect_height(layout.row->rectangle),
                                                                             kUiTouchSwitchHeight);
        content.right = maximum(content.left, minimum(content.right, row - kUiTouchSwitchWidth - metrics.menu_gap));
    } else if ((item.flags & (popup_item_checked | kSheetRadioFlag)) || (item.media_flags & kPopupItemSheetChevron)) {
#else
    if (item.flags & (popup_item_checked | kSheetRadioFlag)) {
#endif
        const float extent = minimum(metrics.menu_icon, ui_rect_width(content) * .5f);
        content.right = maximum(content.left, content.right - extent - metrics.menu_gap);
    }
    const auto presentation = popup_item_menu_presentation(item);
    const bool avatar_lane = presentation.icon_plus_one && !presentation.trailing_icon &&
                             !(item.flags & (popup_item_avatar | popup_item_emoji_preview | popup_item_guild_icon)) &&
                             scene.avatar_column;
    if (avatar_lane) {
        // Centre the glyph where member avatars sit; the label starts in their column.
        // popup_avatar_rectangle: a 24 DIP avatar 8 DIP into the row (popup_suggestion_picture on the suggestion card).
#if defined(MAICORD_TOUCH_SHELL)
        const float avatar_center = popup_scene_suggestions(scene)
                                        ? layout.row->rectangle.left + kUiTouchSuggestionInset +
                                              kUiTouchSuggestionPicture * .5f
                                        : layout.row->rectangle.left + 20;
#else
        const float avatar_center = layout.row->rectangle.left + 20;
#endif
        content.left = minimum(content.right, avatar_center - metrics.menu_icon * .5f);
    }
    if (!ui_menu_row_project(content, layout.clip_rectangle, presentation, item.detail.bytes != 0,
                             kPopupShortcutHints && item.shortcut > popup_shortcut_none &&
                                 item.shortcut < popup_shortcut_count,
                             geometry, styles))
        return false;
    if (avatar_lane) {
        const float label = minimum(content.right, picture_label());
        geometry->primary.left = maximum(geometry->primary.left, label);
        if (presentation.secondary_line) geometry->detail.left = maximum(geometry->detail.left, label);
    }
#if defined(MAICORD_TOUCH_SHELL)
    if (popup_item_sheet_button(item)) {
        // The icon and the label centred as one, the label as wide as its owner measured it (sheet_button_width).
        // The label keeps the room to the row's end: a box of exactly the shaped width can cut its last glyph.
        const UiRect& r = layout.row->rectangle;
        const float label = minimum(maximum(0.f, scene.sheet_button_width), ui_rect_width(geometry->primary));
        const float dx = (r.left + r.right - (geometry->primary.left - geometry->icon.left + label)) * .5f -
                         geometry->icon.left;
        geometry->icon.left += dx;
        geometry->icon.right += dx;
        geometry->primary.left += dx;
        geometry->primary.right = minimum(r.right, geometry->primary.right + dx);
    }
#endif
    return true;
}

PopupItem popup_placeholder_row(u32 action, u32 seed, u16 flags) noexcept {
    PopupItem item{};
    item.label = Utf8View{"Loading", 7};
    item.action = action;
    item.flags = static_cast<u16>(flags & ~popup_item_enabled);
    item.media_flags = kPopupItemPlaceholder;
    item.media_variant = seed;
    return item;
}

// One out-of-line fill for the many menu rows built from a label, an action and flags: every other field is zero.
__declspec(noinline) void popup_item_set(PopupItem* item, Utf8View label, u32 action, u16 flags) noexcept {
    *item = PopupItem{label, action, flags};
}

UiMenuRowPresentation popup_item_menu_presentation(const PopupItem& item) noexcept {
    UiMenuRowPresentation presentation = item.presentation;
    if (item.flags & popup_item_command_row) {
        presentation.secondary_line = true;
        if (!presentation.icon_plus_one && !(item.flags & (popup_item_avatar | popup_item_emoji_preview)))
            presentation = ui_menu_row_presentation(UiIcon::command, true);
    }
    return presentation;
}

float popup_item_menu_row_height(const PopupItem& item, bool compact,
                                 const UiResolvedThemeStyles* styles) noexcept {
    // A trailing submenu chevron keeps the row's rhythm; only a leading icon
    // column makes menu rows taller.
    const bool leading_icon = item.presentation.icon_plus_one && !item.presentation.trailing_icon;
    const auto& metrics = menu_metrics(styles);
#if defined(MAICORD_TOUCH_SHELL)
    // A touch sheet's group title: its line and the gap to its card; a header: its picture and the sheet's padding
    // under it (touch_table.hpp).
    if (popup_item_sheet_button(item)) return kUiTouchSheetButton;
    if (item.flags & popup_item_group_title)
        return popup_item_sheet_header(item) ? kUiTouchHeaderPicture + kUiTouchSheetPadding
                                             : kUiTouchLabelLine + kUiTouchGroupGap;
#endif
    if (item.presentation.secondary_line || (item.flags & popup_item_command_row)) {
        // Each wrapped line of the detail adds a line of the two its label and detail share inside the row's padding.
        const float height = metrics.menu_detail_height;
        const float line = (height - 2.f * (metrics.menu_padding - 1.f)) * .5f;
        return height + static_cast<float>(item.presentation.extra_detail_lines) * line;
    }
    return leading_icon || !compact ? metrics.menu_row_height : metrics.menu_compact_height;
}

} // namespace maicord
