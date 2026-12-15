#include "maicord/ui/shell/popup_presentation.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/ui/kit/scene_kit.hpp"
#include "maicord/ui/text/regional_flag.hpp"
#include "maicord/ui/widgets/presence.hpp"
#include "maicord/ui/theme/surface_elevation.hpp"
#include "maicord/ui/theme/foreground_color.hpp"
#include "maicord/ui/controls/settings_controls.hpp"
#include "maicord/ui/text/measure_cache.hpp"
#include "maicord/core/hash.hpp"
#include "maicord/ui/shell/popup_scene.hpp"
#include "maicord/ui/controls/settings_tokens.hpp"
#include "maicord/ui/theme/style_projection.hpp"
#include "maicord/media/core/asset.hpp"
#include "maicord/media/core/asset_key.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/ui/theme/touch_table.hpp"
#endif

namespace maicord {
namespace {
const UiThemeMetrics& popup_paint_metrics(const PopupScene& scene, const Theme& theme) noexcept {
    return scene.themed_menu && theme.styles && theme.styles->ready ? theme.styles->metrics
                                                                    : kUiThemeMetricsDefault;
}
Color menu_row_foreground(const PopupItem& item, const Theme& theme) noexcept;
bool paint_popup_presence(PaintStream* paint, const UiRect& rectangle, UiPresence status, const Color& background,
                          bool highlighted, const Theme& theme) noexcept {
    if (highlighted && status == UiPresence::offline) {
        const float extent = minimum(ui_rect_width(rectangle), ui_rect_height(rectangle));
        return UiPaint{paint, theme}
            .rounded_border(ui_rect_shrink(rectangle, -2), theme.text_secondary, background, extent * .5f + 2, 2)
            .rounded(ui_rect_shrink(rectangle, extent * .25f), background, extent * .25f)
            .ok();
    }
    return ui_presence_paint(paint, rectangle, status, background, theme);
}

bool paint_menu_row_check(const PopupScene& scene, u32 index, const Theme& theme,
                          PaintStream* paint) noexcept {
    const auto& item = scene.items[index];
#if defined(MAICORD_TOUCH_SHELL)
    const bool radio = (item.flags & popup_item_radio) != 0, chevron = (item.media_flags & kPopupItemSheetChevron) != 0;
    if ((item.media_flags & kPopupItemSheetSwitch) && popup_item_menu_row(item)) {
        // A switch at the row's end (touch_table.hpp; Discord's sheet rows), the touch layout's one switch.
        PopupItemLayout row{};
        if (!popup_scene_resolve_item_layout(scene, index, &row)) return false;
        const UiRect r = row.row->rectangle;
        const float inset = ui_touch_row_inset(ui_rect_height(r), kUiTouchSwitchHeight), cy = (r.top + r.bottom) * .5f;
        const float radius = kUiTouchSwitchHeight * .5f;
        const UiRect track{r.right - inset - kUiTouchSwitchWidth, cy - radius, r.right - inset, cy + radius};
        const bool on = (item.media_flags & kPopupItemSheetSwitchOn) != 0;
        if (item.media_flags & kPopupItemSheetCheckbox) {
            // A check box at the switch's end (touch_table.hpp): an outline, filled with the accent under a check
            // while on.
            constexpr float side = kUiTouchCheck;
            const UiRect box{track.right - side, cy - side * .5f, track.right, cy + side * .5f};
            UiPaint p{paint, theme};
            p.clip(row.clip_rectangle)
                .rounded_border(box, on ? theme.tokens.emphasis.fill : Color{},
                                on ? theme.tokens.emphasis.fill : theme.text_secondary,
                                kUiTouchCheckRadius, 2);
            if (on) p.icon(UiIcon::check, ui_rect_shrink(box, 3), kDefaultTheme.text_primary);
            return p.end();
        }
        UiSettingsTokens tokens; // the switch's colours
        ui_settings_fill_tokens(theme, &tokens);
        UiPaint p{paint, theme};
        p.clip(row.clip_rectangle);
        return p
            .use<ui_touch_switch_paint>(tokens, track, on, ui_touch_switch_elapsed(scene.switch_flip, index + 1u, on),
                                        scene.switch_flip.reduced, 1.f, false)
            .end();
    }
    if ((!(item.flags & (popup_item_checked | popup_item_radio)) && !chevron) || !popup_item_menu_row(item))
        return true;
#else
    if (!(item.flags & popup_item_checked) || !popup_item_menu_row(item)) return true;
#endif
    PopupItemLayout layout{};
    if (!popup_scene_resolve_item_layout(scene, index, &layout)) return false;
    auto content = layout.label->content_rectangle;
    if (item.flags & (popup_item_avatar | popup_item_emoji_preview))
#if defined(MAICORD_TOUCH_SHELL)
        content.left = minimum(content.right, popup_scene_suggestions(scene)
                                                  ? popup_suggestion_label(layout.row->rectangle)
                                                  : layout.row->rectangle.left + 48);
#else
        content.left = minimum(content.right, layout.row->rectangle.left + 48);
#endif
    const float extent = minimum(popup_scene_metrics(scene).menu_icon, ui_rect_width(content) * .5f);
    const float top = (content.top + content.bottom - extent) * .5f;
    const UiRect slot{content.right - extent, top, content.right, top + extent};
    const auto clip = ui_rect_intersection(slot, layout.clip_rectangle);
    if (!ui_rect_has_area(clip)) return true;
    UiPaint p{paint, theme};
#if defined(MAICORD_TOUCH_SHELL)
    // The touch radio (ui_touch_radio_paint), as the settings pages' option rows: its end where the slot's is.
    if (radio) {
        const float y = (slot.top + slot.bottom) * .5f, radius = kUiTouchRadio * .5f;
        const UiRect ring{slot.right - kUiTouchRadio, y - radius, slot.right, y + radius};
        UiSettingsTokens tokens; // the radio's colours
        ui_settings_fill_tokens(theme, &tokens);
        p.clip(ui_rect_intersection(ring, layout.clip_rectangle));
        return p.use<ui_touch_radio_paint>(tokens, ring, (item.flags & popup_item_checked) != 0 ? 1.f : 0.f, 1.f).end();
    }
    if (chevron)
        return p.clip(clip).icon(UiIcon::chevron_right, slot, menu_row_foreground(item, theme)).end();
#endif
    return p.clip(clip).icon(UiIcon::check, slot, menu_row_foreground(item, theme)).end();
}

Color menu_row_foreground(const PopupItem& item, const Theme& theme) noexcept {
    if (item.flags & popup_item_command_row) return theme.text_primary;
#if defined(MAICORD_TOUCH_SHELL)
    if (popup_item_sheet_button(item)) return theme.tokens.text.on_accent;
#endif
    if (!(item.flags & popup_item_enabled)) return theme.text_secondary;
    return item.flags & popup_item_danger ? ui_foreground_color(theme, theme.notification)
                                          : theme.text_primary;
}

bool paint_menu_row_icon(const PopupScene& scene, u32 index, const Theme& theme,
                         PaintStream* paint) noexcept {
    const PopupItem& item = scene.items[index];
    if (!popup_item_menu_row(item)) return true;
    const auto presentation = popup_item_menu_presentation(item);
    if (!presentation.icon_plus_one) return true;
    UiMenuRowGeometry geometry{};
    if (!popup_scene_menu_row_geometry(scene, index, &geometry)) return false;
    const UiRect icon_clip = ui_menu_row_slot_clip(geometry, geometry.icon);
    if (!ui_rect_has_area(icon_clip)) return true;
    UiPaint p{paint, theme};
    if (!p.clip(icon_clip)) return false;
    const bool status_icon = item.status && !(item.flags & popup_item_avatar);
    const bool highlighted = (item.flags & popup_item_enabled) &&
                             (scene.selected_index == index || (item.flags & popup_item_checked));
    Color icon_color = menu_row_foreground(item, theme);
    if ((item.media_flags & kPopupItemMediaIconTint) && item.media_variant &&
        !(item.flags & (popup_item_avatar | popup_item_emoji_preview)) && (item.flags & popup_item_enabled)) {
        // Role colours are server data and pass through every theme unchanged.
        icon_color = color_from_rgb24(item.media_variant);
    }
#if defined(MAICORD_TOUCH_SHELL)
    // A sheet's status row (the Account sheet's Online Status): Discord's 16 DIP status icon, its cutouts in the card's
    // colour.
    if (status_icon && popup_scene_sheet(scene, scene.kind)) {
        if (!ui_presence_paint(paint, ui_rect_centered(geometry.icon, 16), static_cast<UiPresence>(item.status),
                               ui_touch_table_colors(theme).card, theme))
            p.fail();
        return p.end();
    }
#endif
    if (!status_icon) p.icon(ui_menu_row_icon(presentation), geometry.icon, icon_color);
    else if (!paint_popup_presence(paint, ui_rect_centered(geometry.icon, 10), static_cast<UiPresence>(item.status),
                                   highlighted ? theme.surface_high : theme.base_lower, highlighted, theme))
        p.fail();
    return p.end();
}
UiRect popup_avatar_rectangle(const UiLayoutNode& row) noexcept {
    const float y = (row.rectangle.top + row.rectangle.bottom) * .5f - 12;
    return {row.rectangle.left + 8, y, row.rectangle.left + 32, y + 24};
}
// A row's picture: the avatar's place, or on the suggestion card its own (popup_suggestion_picture).
#if defined(MAICORD_TOUCH_SHELL)
UiRect row_picture(const PopupScene& scene, const UiLayoutNode& row) noexcept {
    return popup_scene_suggestions(scene) ? popup_suggestion_picture(row.rectangle) : popup_avatar_rectangle(row);
}
#else
inline UiRect row_picture(const PopupScene&, const UiLayoutNode& row) noexcept { return popup_avatar_rectangle(row); }
#endif

// The command picker: rows pad their 40-DIP content by 8
// DIPs, an app image is 32 DIPs 4 DIPs below the content top with 16 DIPs
// after it, headers show a 16-DIP icon 8 DIPs in and their label 4 DIPs
// after it, and rail icons fill their 32-DIP slot (Built-in and Frequently
// Used glyphs 24 DIPs inside it).
constexpr float kPickerRowPadding = 8, kPickerImage = 32, kPickerImageGap = 16, kPickerHeaderIcon = 16,
                kPickerHeaderGap = 4, kPickerRailGlyph = 24, kPickerTitleLine = 20, kPickerLineGap = 4;
// Usage chips: 8 DIPs apart, 4 DIPs of padding, a text-sm line; the optional
// count follows a 1-DIP divider with 8 DIPs on both sides.
constexpr float kPickerChipGap = 8, kPickerChipPadding = 4, kPickerChipHeight = 18;
// Loading skeletons: 16-DIP pill bars, 8 DIPs apart.
constexpr float kPickerBar = 16, kPickerBarGap = 8;
inline bool picker_discovery(const PopupScene& scene) noexcept {
    return (scene.items[0].flags & popup_item_command_category) != 0;
}
inline bool picker_scene(const PopupScene& scene) noexcept {
    return popup_items_command_picker({scene.items.data, scene.item_count});
}
UiRect picker_media_rectangle(const PopupItem& item, const UiLayoutNode& row) noexcept {
    const UiRect r = row.rectangle;
    if (item.flags & popup_item_command_category) return r;
    if (item.flags & popup_item_command_section) {
        const float y = (r.top + r.bottom - kPickerHeaderIcon) * .5f;
        return {r.left + kPickerRowPadding, y, r.left + kPickerRowPadding + kPickerHeaderIcon, y + kPickerHeaderIcon};
    }
    // A Generic row's small icon (a game's) sits centred on its line.
    if (!(item.flags & popup_item_command_row)) {
        const float y = (r.top + r.bottom - kPickerHeaderIcon) * .5f;
        return {r.left + kPickerRowPadding, y, r.left + kPickerRowPadding + kPickerHeaderIcon, y + kPickerHeaderIcon};
    }
    const float top = r.top + kPickerRowPadding + kPickerLineGap;
    return {r.left + kPickerRowPadding, top, r.left + kPickerRowPadding + kPickerImage, top + kPickerImage};
}
// A rail app icon is a circle that becomes a rounded square (30%) while
// hovered or selected, as a server icon does.
float picker_media_radius(const PopupScene& scene, u32 index, const UiRect& media) noexcept {
    const PopupItem& item = scene.items[index];
    const float extent = minimum(ui_rect_width(media), ui_rect_height(media));
    const bool morph = (item.flags & popup_item_command_category) &&
                       ((item.flags & popup_item_checked) || scene.selected_index == index);
    return extent * (morph ? .3f : .5f);
}
float picker_text_left(const PopupItem& item, const UiLayoutNode& row) noexcept {
    if (item.flags & popup_item_command_section)
        return item.presentation.icon_plus_one || (item.flags & popup_item_avatar)
                   ? row.rectangle.left + kPickerRowPadding + kPickerHeaderIcon + kPickerHeaderGap
                   : row.rectangle.left + kPickerRowPadding;
    const bool icon = (item.flags & popup_item_avatar) || item.presentation.icon_plus_one;
    if (!(item.flags & popup_item_command_row))
        return row.rectangle.left + kPickerRowPadding + (icon ? kPickerHeaderIcon + kPickerImageGap * .5f : 0.f);
    return row.rectangle.left + kPickerRowPadding + (icon ? kPickerImage + kPickerImageGap : 0.f);
}
bool picker_keyboard_focus(const PopupScene& scene, u32 index) noexcept {
    return scene.selected_index == index && !scene.pointer_selection &&
           !ui_widget_handle_equal(scene.widgets.hovered, scene.rows[index].widget);
}
float picker_measure(UiTextMeasureCache* measure, const PopupScene& scene, const Utf8View& value, u32 flags,
                     float limit, u16 tag) noexcept {
    if (!measure || !value.bytes) return limit;
    // Unstyled text goes without a span, as shell_text_width measures it: the native shaper refuses an empty span.
    const TextStyleSpan span{0, value.bytes, flags};
    UiTextMeasureValue measured{};
    if (!ui_text_measure_cache_measure(
             measure,
             {{scene.owner_id, hash64_words(kHash64Seed, value.data, value.bytes), 0, tag, 0}, value,
              flags ? ConstSlice<TextStyleSpan>{&span, 1} : ConstSlice<TextStyleSpan>{},
              {maximum(1.f, limit), kCommandRowHeight}, true},
             &measured)
             .ok())
        return limit;
    return minimum(limit, measured.size.width);
}
// A loading bar's width: drawn between lo and hi at random;
// the seed keeps a row's bars steady from frame to frame.
float placeholder_width(u32 seed, u32 bar, float lo, float hi) noexcept {
    const u64 mixed = hash64_mix(hash64_mix(kHash64Seed, seed), bar);
    return lo + static_cast<float>(mixed % 1000u) * (hi - lo) / 999.f;
}
// The skeleton bars of a placeholder row: in the picker the command skeleton
// (usage 60-120 on the strong fill, description 200-600, source
// 45-90), elsewhere the generic Loading row (one 60-120 bar). Base-low bars
// take that tier's gradient material on background themes.
bool paint_placeholder(PaintStream* paint, const PopupItem& item, const UiRect& content, bool command,
                       const Theme& theme) noexcept {
    const u32 seed = item.media_variant;
    const float radius = kPickerBar * .5f;
    const auto bar = [&](float left, float top, float width, bool strong) noexcept {
        const float right = minimum(content.right, left + width);
        const UiRect r{left, top, right, top + kPickerBar};
        return right <= left ||
               (strong ? paint_stream_push_rounded(paint, r, theme.tokens.fill.muted, radius)
                       : ui_background_paint_surface(paint, r, theme, theme.base_low, theme.base_low, radius, 0, .9f,
                                                     UiBackgroundSurfaceMode::gradient, UiBackgroundTier::low));
    };
    if (!command)
        return bar(content.left, (content.top + content.bottom - kPickerBar) * .5f,
                   placeholder_width(seed, 0, 60, 120), false);
    const float source = placeholder_width(seed, 2, 45, 90);
    const float info_right = content.right - source - kPickerImageGap;
    return bar(content.right - source, (content.top + content.bottom - kPickerBar) * .5f, source, false) &&
           bar(content.left, content.top, minimum(info_right - content.left, placeholder_width(seed, 0, 60, 120)),
               true) &&
           bar(content.left, content.top + kPickerBar + kPickerBarGap,
               minimum(info_right - content.left, placeholder_width(seed, 1, 200, 600)), false);
}
// A command row's columns: description, source and usage summary from the
// detail ("description\x1Fsource\x1Fsummary", summary parts \x1E-separated:
// the required option names, then "+N optional"); the summary shows only on
// the selected row (hover or keyboard selection).
inline constexpr u32 kPickerChipCapacity = 8;
struct PickerRow {
    Utf8View description, source;
    UiRect source_rectangle, title, description_rectangle;
    // The usage summary: the chips (required names), the optional count and
    // the divider before it; chip_count is zero when the summary is hidden.
    Utf8View chips[kPickerChipCapacity], optional;
    UiRect chip_rectangles[kPickerChipCapacity], optional_rectangle;
    u32 chip_count;
    float divider;
    bool summary;
};
PickerRow picker_row(const PopupScene& scene, u32 index, const PopupItemLayout& layout,
                     UiTextMeasureCache* measure) noexcept {
    const PopupItem& item = scene.items[index];
    PickerRow row{};
    Utf8View summary{};
    Utf8View* parts[] = {&row.description, &row.source, &summary};
    for (u32 at = 0, begin = 0, part = 0; at <= item.detail.bytes && part < 3; ++at)
        if (at == item.detail.bytes || item.detail.data[at] == '\x1F') {
            *parts[part++] = {item.detail.data + begin, at - begin};
            begin = at + 1;
        }
    const UiRect r = layout.row->rectangle;
    const float left = picker_text_left(item, *layout.row);
    const float top = r.top + kPickerRowPadding, bottom = r.bottom - kPickerRowPadding;
    float right = r.right - kPickerRowPadding;
    if (row.source.bytes) {
        // The app column takes its text's width, at most 40% of the row.
        const float width = picker_measure(measure, scene, row.source, kTextStyleSizeCodeXs,
                                           (right - r.left - kPickerRowPadding) * .4f, 0x4353);
        row.source_rectangle = {right - width, top, right, bottom};
        right = maximum(left, right - width - kPickerImageGap);
    }
    row.title = {left, top, right, top + kPickerTitleLine};
    row.description_rectangle = {left, row.title.bottom + kPickerLineGap, right, bottom};
    if (!summary.bytes || scene.selected_index != index) return row;
    row.summary = true;
    // Without a shaper the name and summary take bounded halves, never byte estimates.
    const float name = measure ? picker_measure(measure, scene, item.label, text_style_bold, right - left, 0x4352)
                               : (right - left) * .5f;
    float x = minimum(right, left + name);
    row.title.right = x;
    u32 parts_count = 0;
    for (u32 at = 0, begin = 0; at <= summary.bytes; ++at)
        if (at == summary.bytes || summary.data[at] == '\x1E') {
            const Utf8View part{summary.data + begin, at - begin};
            begin = at + 1;
            if (part.bytes && part.data[0] == '+') row.optional = part;
            else if (part.bytes && row.chip_count < kPickerChipCapacity) row.chips[row.chip_count++] = part;
            ++parts_count;
        }
    const float slot = parts_count ? maximum(0.f, right - x) / static_cast<float>(parts_count) : 0.f;
    const float chip_top = (row.title.top + row.title.bottom - kPickerChipHeight) * .5f;
    for (u32 n = 0; n < row.chip_count; ++n) {
        const float text = measure ? picker_measure(measure, scene, row.chips[n], kTextStyleSizeCodeSm,
                                                    maximum(1.f, right - x), 0x434F)
                                   : maximum(0.f, slot - kPickerChipGap - 2 * kPickerChipPadding);
        const float chip_left = minimum(right, x + kPickerChipGap);
        const float chip_right = minimum(right, chip_left + text + 2 * kPickerChipPadding);
        row.chip_rectangles[n] = {chip_left, chip_top, chip_right, chip_top + kPickerChipHeight};
        x = chip_right;
    }
    if (row.optional.bytes) {
        row.divider = minimum(right, x + kPickerChipGap);
        row.optional_rectangle = {minimum(right, row.divider + 1 + kPickerChipGap), row.title.top, right,
                                  row.title.bottom};
    }
    return row;
}
bool paint_picker_item(const PopupScene& scene, u32 index, const PopupItemLayout& layout, const Theme& theme,
                       PaintStream* paint, UiTextMeasureCache* measure) noexcept {
    const PopupItem& item = scene.items[index];
    const UiRect r = layout.row->rectangle;
    UiPaint p{paint, theme};
    if (!p.clip(layout.clip_rectangle)) return false;
    const bool pointed = scene.selected_index == index && (item.flags & popup_item_enabled);
    if (item.flags & popup_item_command_category) {
        // Built-in's extra 8 DIPs hold the divider unless only Frequently Used
        // (itself a built-in section) leads.
        const bool after_clock = index && (scene.items[index - 1].flags & popup_item_command_category) &&
                                 scene.items[index - 1].presentation.icon_plus_one &&
                                 ui_menu_row_icon(scene.items[index - 1].presentation) == UiIcon::recent;
        if ((item.flags & popup_item_separator_before) && !after_clock)
            p.separator({r.left, r.top - kCommandRailDivider * .5f, r.right, r.top - kCommandRailDivider * .5f + 1});
        // The selected entry is background-base-low, the low tier's gradient
        // material on background themes; hover is the translucent hover token.
        const bool active = (item.flags & popup_item_checked) != 0;
        if (active)
            p.use<ui_background_paint_surface>(r, theme, theme.base_low, theme.base_low, theme.scale.radius_md, 0.f, .9f,
                                               UiBackgroundSurfaceMode::gradient, UiBackgroundTier::low,
                                               UiBackgroundBorderTone::semantic);
        else if (pointed) p.rounded(r, theme.tokens.state.hover, theme.scale.radius_md);
        if (picker_keyboard_focus(scene, index))
            p.rounded_border(ui_rect_shrink(r, -2), Color{}, theme.tokens.border.focus, theme.scale.radius_md + 2, 2);
        if (item.flags & popup_item_avatar)
            p.rounded(r, theme.interactive, picker_media_radius(scene, index, r));
        else if (item.presentation.icon_plus_one)
            p.icon(ui_menu_row_icon(item.presentation), ui_rect_shrink(r, (kCommandRailIcon - kPickerRailGlyph) * .5f),
                   active || pointed ? theme.text_primary : theme.text_secondary);
    } else if (item.flags & popup_item_command_section) {
        const UiRect icon = picker_media_rectangle(item, *layout.row);
        if (item.flags & popup_item_avatar) p.rounded(icon, theme.interactive, kPickerHeaderIcon * .5f);
        else if (item.presentation.icon_plus_one)
            p.icon(ui_menu_row_icon(item.presentation), icon, theme.text_primary);
    } else if (popup_item_placeholder(item)) {
        const bool command = (item.flags & popup_item_command_row) != 0;
        // The Loading row's bar sits 8 DIPs down its text line.
        if (!paint_placeholder(paint, item,
                               {r.left + kPickerRowPadding, r.top + kPickerRowPadding + (command ? 0.f : kPickerBarGap),
                                r.right - kPickerRowPadding,
                                command ? r.bottom - kPickerRowPadding : r.top + kPickerRowPadding + kPickerBarGap +
                                                                             kPickerBar},
                               command, theme))
            p.fail();
    } else if (!(item.flags & popup_item_command_row)) {
        // A Generic row (the selected command's option and choice lists, the
        // composer's game results with their icons).
        if (pointed)
            p.rounded(r, ui_background_hover_color(theme, theme.surface_high, .28f), theme.scale.radius_sm);
        if (item.flags & popup_item_avatar)
            p.rounded(picker_media_rectangle(item, *layout.row), theme.interactive, theme.scale.radius_sm);
        else if (item.presentation.icon_plus_one)
            p.icon(ui_menu_row_icon(item.presentation), picker_media_rectangle(item, *layout.row), theme.text_secondary);
    } else {
        if (pointed)
            p.rounded(r, ui_background_hover_color(theme, theme.surface_high, .28f), theme.scale.radius_sm);
        if (item.flags & popup_item_avatar)
            p.rounded(picker_media_rectangle(item, *layout.row), theme.interactive, kPickerImage * .5f);
        else if (item.presentation.icon_plus_one)
            p.icon(ui_menu_row_icon(item.presentation), picker_media_rectangle(item, *layout.row), theme.text_secondary);
        // The usage summary's chips (the composer option chip's fill) and the
        // divider before the optional count.
        const PickerRow row = p && measure ? picker_row(scene, index, layout, measure) : PickerRow{};
        for (u32 n = 0; n < row.chip_count; ++n)
            if (ui_rect_has_area(row.chip_rectangles[n]))
                p.rounded(row.chip_rectangles[n], theme.tokens.option.fill, theme.scale.radius_sm);
        if (row.optional.bytes && ui_rect_has_area(row.optional_rectangle))
            p.separator({row.divider, (row.title.top + row.title.bottom - kPickerChipHeight) * .5f, row.divider + 1,
                         (row.title.top + row.title.bottom + kPickerChipHeight) * .5f});
    }
    return p.end();
}
void push_picker_text(UiTextPen<>& text, const PopupScene& scene, u32 index, const PopupItemLayout& layout,
                      const Utf8View& value, const UiRect& rectangle, const Color& color, u32 flags,
                      UiTextAlignment horizontal = UiTextAlignment::start) noexcept {
    if (value.bytes && !(rectangle.right <= rectangle.left))
        text.emit({value,
                   {&scene.widgets, scene.rows[index].label},
                   rectangle,
                   ui_rect_intersection(layout.clip_rectangle, rectangle),
                   color,
                   flags,
                   horizontal,
                   UiTextAlignment::center,
                   TextWrapping::no_wrap,
                   TextOverflow::ellipsis});
}
void picker_text(UiTextPen<>& text, const PopupScene& scene, u32 index, const Theme& theme,
                 UiTextMeasureCache* measure) noexcept {
    const PopupItem& item = scene.items[index];
    PopupItemLayout layout{};
    if (!popup_scene_resolve_item_layout(scene, index, &layout)) {
        text.fail();
        return;
    }
    if (!layout.visible || (item.flags & popup_item_command_category) || popup_item_placeholder(item))
        return;
    const UiRect r = layout.row->rectangle;
    const float left = picker_text_left(item, *layout.row);
    if (item.flags & popup_item_command_section) {
        if (picker_discovery(scene)) {
            push_picker_text(text, scene, index, layout, item.label, {left, r.top, r.right - kPickerRowPadding, r.bottom},
                             theme.text_primary, text_style_bold | kTextStyleSizeCodeSm);
            return;
        }
        // The title ("COMMANDS MATCHING /QUERY"), with an optional
        // emphasised detail after it.
        constexpr u32 flags = text_style_bold | kTextStyleSizeCodeXs;
        const float right = r.right - kPickerRowPadding;
        const float width = item.detail.bytes ? picker_measure(measure, scene, item.label, flags,
                                                               (right - left) * .5f, 0x4354)
                                              : right - left;
        push_picker_text(text, scene, index, layout, item.label, {left, r.top, left + width, r.bottom},
                         theme.text_secondary, flags);
        push_picker_text(text, scene, index, layout, item.detail, {left + width, r.top, right, r.bottom},
                         theme.text_primary, flags);
        return;
    }
    if (!(item.flags & popup_item_enabled)) {
        push_picker_text(text, scene, index, layout, item.label,
                         {left, r.top + kPickerRowPadding, r.right - kPickerRowPadding, r.bottom - kPickerRowPadding},
                         theme.text_secondary, text_style_none);
        return;
    }
    if (!(item.flags & popup_item_command_row)) {
        // The Generic row: its text, then the description right-aligned and
        // muted in the rest of the line (16 DIPs after the text, at least ten characters).
        const float right = r.right - kPickerRowPadding;
        const float detail_minimum = item.detail.bytes ? 70.f : 0.f;
        // Without a description the text takes the whole line, so rounding never cuts a label that fits.
        const float width = item.detail.bytes ? picker_measure(measure, scene, item.label, text_style_none,
                                                               maximum(1.f, right - left - detail_minimum), 0x4347)
                                              : right - left;
        const float detail_left = minimum(right, left + width + kPickerImageGap);
        push_picker_text(text, scene, index, layout, item.label, {left, r.top, left + width, r.bottom},
                         theme.text_primary, text_style_none);
        push_picker_text(text, scene, index, layout, item.detail, {detail_left, r.top, right, r.bottom},
                         theme.text_secondary, kTextStyleSizeCodeXs, UiTextAlignment::end);
        return;
    }
    const PickerRow row = picker_row(scene, index, layout, measure);
    push_picker_text(text, scene, index, layout, row.source, row.source_rectangle, theme.text_secondary,
                     kTextStyleSizeCodeXs, UiTextAlignment::end);
    push_picker_text(text, scene, index, layout, item.label, row.title, theme.text_primary, text_style_bold);
    push_picker_text(text, scene, index, layout, row.description, row.description_rectangle, theme.text_secondary,
                     kTextStyleSizeCodeXs);
    for (u32 n = 0; n < row.chip_count; ++n) {
        const UiRect chip = row.chip_rectangles[n];
        push_picker_text(text, scene, index, layout, row.chips[n],
                         {chip.left + kPickerChipPadding, chip.top, chip.right - kPickerChipPadding, chip.bottom},
                         theme.text_primary, kTextStyleSizeCodeSm);
    }
    push_picker_text(text, scene, index, layout, row.optional, row.optional_rectangle, theme.text_secondary,
                     kTextStyleSizeCodeSm);
}
#if defined(MAICORD_TOUCH_SHELL)
// A list sheet's header picture (popup_item_sheet_header): kUiTouchHeaderPicture square at its row's start, a user's
// avatar round, a server's icon with its corners rounded.
UiRect sheet_header_picture(const UiRect& row) noexcept {
    return {row.left, row.top, row.left + kUiTouchHeaderPicture, row.top + kUiTouchHeaderPicture};
}
float sheet_header_radius(const PopupItem& item) noexcept {
    return item.flags & popup_item_avatar ? kUiTouchHeaderPicture * .5f : kUiTouchHeaderPictureRadius;
}
// A touch sheet (touch_table.hpp): its panel on the touch ground with its top corners rounded and its drag handle,
// then, under the rows' content top, each run of rows between separators and group titles on a card, a divider
// between its rows from the label's start.
void paint_sheet(const PopupScene& scene, const Theme& theme, UiPaint* p, const UiRect& panel) noexcept {
    const UiTouchTableColors colors = ui_touch_table_colors(theme);
    const float middle = (panel.left + panel.right) * .5f;
    p->use<ui_touch_ground_paint>(UiRect{panel.left, panel.top, panel.right, panel.bottom + kUiTouchSheetRadius}, theme,
                                  kUiTouchSheetRadius)
        .rounded({middle - kUiTouchHandleWidth * .5f, panel.top + kUiTouchHandleTop, middle + kUiTouchHandleWidth * .5f,
                  panel.top + kUiTouchHandleTop + kUiTouchHandleHeight},
                 colors.handle, kUiTouchHandleHeight * .5f)
        .clip({panel.left, panel.top + kUiTouchSheetContentTop, panel.right, panel.bottom});
    for (u32 index = 0; index < scene.item_count && (scene.items[index].flags & popup_item_quick_reaction); ++index) {
        PopupItemLayout layout{};
        if (!popup_scene_resolve_item_layout(scene, index, &layout)) continue;
        const UiRect r = layout.row->rectangle;
        p->rounded(r, colors.tile, kUiTouchTileRadius);
        if (scene.items[index].presentation.icon_plus_one)
            p->icon(ui_menu_row_icon(scene.items[index].presentation), ui_rect_centered(r, kUiTouchTileGlyph),
                    colors.muted);
    }
    // Cards first (pass 0), then the dividers over them (pass 1); a filled button's card in the danger colour. The row
    // a finger holds (its hover, set by the touch shell) takes the pressed fill in its card's shape.
    UiRect held{};
    for (u32 pass = 0; pass < 2; ++pass) {
        UiRect card{};
        bool button = false;
        const auto flush = [&]() noexcept {
            if (ui_rect_has_area(card) && !pass) {
                p->rounded(card, button ? theme.tokens.accent.danger : colors.card, kUiTouchCardRadius);
                if (!button && ui_rect_has_area(held) && held.top >= card.top && held.bottom <= card.bottom)
                    p->clip(held).rounded(card, colors.pressed, kUiTouchCardRadius).unclip();
            }
            card = {};
            button = false;
        };
        for (u32 index = 0; index < scene.item_count; ++index) {
            const PopupItem& item = scene.items[index];
            PopupItemLayout layout{};
            const bool row = popup_item_menu_row(item) && !(item.flags & popup_item_group_title) &&
                             popup_scene_resolve_item_layout(scene, index, &layout);
            if (!row || (item.flags & popup_item_separator_before)) flush();
            if (!row) continue;
            const UiRect r = layout.row->rectangle;
            if (!pass && ui_widget_handle_equal(scene.widgets.hovered, scene.rows[index].widget)) held = r;
            UiMenuRowGeometry geometry{};
            if (ui_rect_has_area(card) && pass)
                p->fill({popup_scene_menu_row_geometry(scene, index, &geometry) ? geometry.primary.left
                                                                                 : r.left + kUiTouchRowLabelInset,
                         r.top, r.right, r.top + kUiTouchRowDivider},
                        colors.divider);
            card = ui_rect_has_area(card) ? UiRect{card.left, card.top, card.right, r.bottom} : r;
            button = popup_item_sheet_button(item);
        }
        flush();
    }
}
// The suggestion card (popup_scene_suggestions): the composer box's accessory material in the box's corners, its
// border the strong border (on a gradient theme the palette's edge, as the box's), no shadow; the row a finger holds
// takes the pressed state's tint inside the border.
void paint_suggestions(const PopupScene& scene, const Theme& theme, UiPaint* p, const UiRect& panel) noexcept {
    p->use<ui_touch_accessory_paint>(panel, theme,
                                     ui_background_active(theme) ? theme.interactive : theme.tokens.border.strong,
                                     kUiTouchSuggestionRadius, 1.f);
    for (u32 index = 0; index < scene.item_count; ++index) {
        PopupItemLayout layout{};
        if (!ui_widget_handle_equal(scene.widgets.hovered, scene.rows[index].widget) ||
            !popup_scene_resolve_item_layout(scene, index, &layout) || !layout.visible)
            continue;
        p->clip(layout.clip_rectangle)
            .rounded(ui_rect_shrink(panel, 1), theme.tokens.state.pressed, kUiTouchSuggestionRadius - 1)
            .unclip();
    }
}
// An anchored card (PopupScene::card; kUiTouchPopout*): one bordered card, a thick divider under its header and a
// divider over each row after it, across the card.
void paint_card(const PopupScene& scene, const Theme& theme, UiPaint* p, const UiRect& panel) noexcept {
    const UiTouchTableColors colors = ui_touch_table_colors(theme);
    p->rounded_border(panel, colors.card, colors.divider, kUiTouchCardRadius, kUiTouchRowDivider);
    for (u32 index = 1; index < scene.item_count; ++index) {
        PopupItemLayout layout{};
        if (!popup_scene_resolve_item_layout(scene, index, &layout)) continue;
        const UiRect r = layout.row->rectangle;
        // The row a finger holds takes the pressed fill inside the card's border (paint_sheet).
        if (ui_widget_handle_equal(scene.widgets.hovered, scene.rows[index].widget))
            p->clip(r)
                .rounded(ui_rect_shrink(panel, kUiTouchRowDivider), colors.pressed,
                         kUiTouchCardRadius - kUiTouchRowDivider)
                .unclip();
        p->fill({r.left, r.top, r.right, r.top + (index == 1 ? kUiTouchPopoutHeaderDivider : kUiTouchRowDivider)},
                colors.divider);
    }
}
#endif
} // namespace

bool popup_presentation_build(const PopupScene& scene, const Theme& theme, PaintStream* paint,
                              UiTextMeasureCache* measure) noexcept {
    if (!scene.active || scene.item_count == 0) return !scene.active;
    const UiLayoutNode* panel = popup_scene_layout_node(scene, scene.panel);
    if (!panel) return false;
    const float panel_radius = popup_paint_metrics(scene, theme).menu_radius;
    // The drop shadow falls outside the panel clip, so it paints first. The pushed clip also forces a distinct
    // paint batch, so the overlay cannot merge into the last base batch and draw under media/text sharing the
    // root clip. Every popup kind shares the popover elevation material on gradient themes.
    UiPaint p{paint, theme};
#if defined(MAICORD_TOUCH_SHELL)
    // A card's and the suggestions' rows paint as a sheet's: no pointer plates.
    const bool card = popup_scene_card(scene), suggestions = popup_scene_suggestions(scene),
               sheet = card || suggestions || popup_scene_sheet(scene, scene.kind);
    if (card) paint_card(scene, theme, &p, panel->rectangle);
    else if (suggestions) paint_suggestions(scene, theme, &p, panel->rectangle);
    else if (sheet) paint_sheet(scene, theme, &p, panel->rectangle);
    else
#else
    constexpr bool sheet = false;
#endif
        p.popover(panel->rectangle, panel_radius, false);
    const bool picker = picker_scene(scene);
    // The picker rail is an inset rounded card in the darkest surface
    // (background-base-lowest) with the composer's corner radius, floating in
    // the panel; on background themes it is the lowest tier of the panel's
    // gradient material, as the media picker's rail.
    if (picker && picker_discovery(scene))
        p.use<ui_background_paint_card>(popup_scene_picker_rail(scene), theme, theme.base_lowest,
                                        ui_theme_metrics(theme.styles).edit_radius, UiBackgroundTier::lowest);
    // Rows sit the panel padding inside its corners, so their fills share its corner centres.
    const float row_radius = ui_inner_radius(panel_radius, popup_scene_metrics(scene).menu_padding);
    u32 first = 0, end = 0;
    popup_scene_visible_rows(scene, &first, &end);
    for (u32 index = first; p && index < end; ++index) {
        const PopupItem& item = scene.items[index];
        PopupItemLayout item_layout{};
        if (!popup_scene_resolve_item_layout(scene, index, &item_layout)) {
            p.fail();
            break;
        }
        if (!item_layout.visible) continue;
        if (picker) {
            if (!paint_picker_item(scene, index, item_layout, theme, paint, measure)) p.fail();
            continue;
        }
        const UiLayoutNode* layout = item_layout.row;
#if defined(MAICORD_TOUCH_SHELL)
        // A header's picture waits on a placeholder in its shape.
        if (sheet && popup_item_sheet_header(item)) {
            p.rounded(sheet_header_picture(layout->rectangle), theme.interactive, sheet_header_radius(item));
            continue;
        }
#endif
        if (!sheet && (item.flags & popup_item_separator_before) != 0) {
            const float gap = (item.flags & popup_item_quick_reaction) != 0 ||
                                      (scene.item_count >= kPopupQuickReactionCount &&
                                       (scene.items[0].flags & popup_item_quick_reaction) != 0)
                                  ? kPopupContextSeparatorGap
                                  : popup_scene_metrics(scene).menu_gap;
            const float y = layout->rectangle.top - gap * 0.5f;
            p.fill({layout->rectangle.left + 4.0f, y, layout->rectangle.right - 4.0f, y + 1.0f}, theme.interactive);
        }
        // A checked (not pointed-at) row uses the emphasis selected tint at
        // popover elevation, never the hover fill, so the pointed-at row stays
        // distinguishable from checked ones.
        const bool checked_only = scene.selected_index != index && (item.flags & popup_item_checked);
        const Color highlight = checked_only ? ui_emphasis_selected(theme, UiElevation::popover)
                                             : ui_background_hover_color(theme, theme.surface_high, .28f);
        const bool lit = (item.flags & popup_item_enabled) &&
                         (scene.selected_index == index || (item.flags & popup_item_checked));
        // Stacked rows inset their plate; quick reaction cells stand apart already.
        if (lit && !sheet)
            p.rounded_border(ui_menu_row_plate(layout->rectangle,
                                               item.flags & popup_item_quick_reaction ? 0.f : theme.scale.space_1),
                             highlight, highlight, row_radius, 0.0f);
        if (item.flags & popup_item_avatar) {
            const auto avatar = row_picture(scene, *layout);
            p.rounded(avatar, theme.interactive, theme.scale.radius_lg);
#if defined(MAICORD_TOUCH_SHELL)
            // A sheet's avatar row without a status (Switch Accounts' rows) shows no dot, as Discord's.
            if (!sheet || item.status)
#endif
            if (p && !(item.flags & popup_item_command_row) &&
                !paint_popup_presence(paint, {avatar.right + 1, avatar.bottom - 7, avatar.right + 8, avatar.bottom},
                                      static_cast<UiPresence>(item.status), lit ? highlight : theme.base_lower, lit,
                                      theme))
                p.fail();
        }
        if (p && (!paint_menu_row_icon(scene, index, theme, paint) || !paint_menu_row_check(scene, index, theme, paint)))
            p.fail();
    }
    const auto feedback = popup_feedback_rectangle(scene);
    if (ui_rect_has_area(feedback))
        p.separator({feedback.left, feedback.top, feedback.right, feedback.top + 1});
    if (const UiRect track = popup_feedback_slider(scene); ui_rect_has_area(track)) {
        const UiSettingsThemeTokens tokens(theme);
        const u32 count = scene.feedback.slider_count;
        p.use<ui_slider_paint>(tokens, ui_slider_geometry(tokens, track, count, scene.feedback.slider_value, false),
                               count, count, UiControlState{});
    }
    if (panel->spec.style.flags & ui_layout_node_scroll_vertical)
        p.scrollbar(ui_scrollbar_geometry(scene.rectangle, scene.scroll_offset,
                                          ui_rect_height(scene.rectangle) + scene.scroll_max));
    // The picker list's thin scrollbar over its body column (the owner
    // publishes the virtual offset and content height).
    if (picker && scene.picker_scroll_extent > 0)
        p.scrollbar(ui_scrollbar_geometry(popup_scene_picker_body(scene), scene.picker_scroll_offset,
                                          scene.picker_scroll_extent));
    return p.end();
}

bool popup_text_presentation_build_output(const PopupScene& scene, const Theme& theme,
                                          UiTextOutput* output, UiTextMeasureCache* measure) noexcept {
    UiTextPen text{output, scene.widgets, kUiNoRect};
    if (!text.ok() || !scene.active || scene.item_count == 0) return !scene.active;
    const bool picker = popup_items_command_picker({scene.items.data, scene.item_count});
#if defined(MAICORD_TOUCH_SHELL)
    // A touch sheet's labels are body-md, its group titles muted with their link in the link colour, and its title
    // heading-md, centred under the handle or at the sheet's start (touch_table.hpp).
    const bool sheet = popup_scene_sheet(scene, scene.kind), card = popup_scene_card(scene);
    const UiTouchTableColors colors = ui_touch_table_colors(theme);
    if (const UiLayoutNode* panel = popup_scene_layout_node(scene, scene.panel);
        sheet && scene.sheet_title.bytes && panel) {
        const UiRect r = panel->rectangle, title{r.left + kUiTouchSheetPadding, r.top + kUiTouchSheetContentTop,
                                                 r.right - kUiTouchSheetPadding, r.top + kUiTouchSheetContentTop + 22};
        text.emit({scene.sheet_title, {&scene.widgets, scene.panel}, title, r, colors.label,
                   text_style_heading_3 | text_style_bold,
                   scene.sheet_title_start ? UiTextAlignment::start : UiTextAlignment::center,
                   UiTextAlignment::center, TextWrapping::no_wrap, TextOverflow::ellipsis});
        const UiRect subtitle{title.left, title.bottom + 4, title.right, title.bottom + 4 + kUiTouchLabelLine};
        if (scene.sheet_subtitle.bytes)
            text.emit({scene.sheet_subtitle, {&scene.widgets, scene.panel}, subtitle, r, colors.label,
                       text_style_none, UiTextAlignment::center, UiTextAlignment::center, TextWrapping::no_wrap,
                       TextOverflow::ellipsis});
    }
    // The suggestion card's rows are body-md, its emoji glyphs the expression keyboard's, and its title body-sm bold
    // on its line over the rows (touch_table.hpp's kUiTouchSuggestion*).
    const bool suggestions = popup_scene_suggestions(scene);
    if (const UiLayoutNode* panel = popup_scene_layout_node(scene, scene.panel);
        suggestions && scene.suggestion_title.bytes && panel) {
        const UiRect r = panel->rectangle;
        text.emit({scene.suggestion_title, {&scene.widgets, scene.panel},
                   {r.left + kUiTouchSuggestionTitleInset, r.top, r.right - kUiTouchSuggestionTitleInset,
                    r.top + kUiTouchSuggestionTitle},
                   r, colors.label, kTextStyleSizeCodeSm | text_style_bold, UiTextAlignment::start,
                   UiTextAlignment::center, TextWrapping::no_wrap, TextOverflow::ellipsis});
    }
#endif
    u32 first = 0, end = 0;
    popup_scene_visible_rows(scene, &first, &end);
    for (u32 index = first; text.ok() && index < end; ++index) {
        const PopupItem& item = scene.items[index];
        if (picker) {
            picker_text(text, scene, index, theme, measure);
            continue;
        }
        if ((item.flags & popup_item_custom_emoji) != 0 ||
            ((item.flags & popup_item_emoji) &&
             !(item.flags & (popup_item_custom_emoji | popup_item_avatar | popup_item_guild_icon)) &&
             regional_flag_sequence(item.label)) ||
#if defined(MAICORD_TOUCH_SHELL)
            ((item.flags & popup_item_guild_icon) && item.media_variant && !popup_item_sheet_header(item))) {
#else
            ((item.flags & popup_item_guild_icon) && item.media_variant)) {
#endif
            continue;
        }
        const PopupRowWidget& row = scene.rows[index];
        PopupItemLayout item_layout{};
        if (!popup_scene_resolve_item_layout(scene, index, &item_layout)) return false;
        if (!item_layout.visible) continue;
        const UiLayoutNode* label = item_layout.label;
#if defined(MAICORD_TOUCH_SHELL)
        const bool group = sheet && (item.flags & popup_item_group_title);
        // A card's header: its name in bold, kUiTouchPopoutHeaderInset in.
        if (card && index == 0) {
            const UiRect r = item_layout.row->rectangle;
            text.emit({item.label, {&scene.widgets, row.label},
                       {r.left + kUiTouchPopoutHeaderInset, r.top, r.right - kUiTouchPopoutHeaderInset, r.bottom},
                       item_layout.clip_rectangle, colors.label, kTextStyleSizeCodeMd | text_style_bold,
                       UiTextAlignment::start, UiTextAlignment::center, TextWrapping::no_wrap,
                       TextOverflow::ellipsis});
            continue;
        }
        // A header's name: bold, kUiTouchHeaderGap beside its picture.
        if (group && popup_item_sheet_header(item)) {
            const UiRect r = item_layout.row->rectangle;
            // A server without a picture: its acronym in the tile (list_sheet_header).
            if ((item.flags & popup_item_guild_icon) && !item.media_variant && item.detail.bytes)
                text.emit({item.detail, {&scene.widgets, row.label}, sheet_header_picture(r), item_layout.clip_rectangle,
                           colors.label,
                           item.detail.bytes <= 2 ? text_style_heading_3 | text_style_bold : text_style_bold,
                           UiTextAlignment::center, UiTextAlignment::center, TextWrapping::no_wrap,
                           TextOverflow::clip});
            text.emit({item.label, {&scene.widgets, row.label},
                       {r.left + kUiTouchHeaderPicture + kUiTouchHeaderGap, r.top, r.right,
                        r.top + kUiTouchHeaderPicture},
                       item_layout.clip_rectangle, colors.label, text_style_heading_3 | text_style_bold,
                       UiTextAlignment::start, UiTextAlignment::center, TextWrapping::no_wrap,
                       TextOverflow::ellipsis});
            continue;
        }
        // The Add reaction tile shows its glyph (paint_sheet), no text.
        if (sheet && (item.flags & popup_item_quick_reaction) && item.presentation.icon_plus_one) continue;
        // The nudge: its line in body-sm, muted, centred with its link (the detail) after it.
        if (group && popup_item_sheet_nudge(item)) {
            const UiRect r = item_layout.row->rectangle;
            const float y = (r.top + r.bottom) * .5f, line = kUiTouchSubLabelLine * .5f, space = 4;
            const float width = ui_rect_width(r),
                        said = picker_measure(measure, scene, item.label, kTextStyleSizeCodeSm, width, 0x4E55),
                        link = picker_measure(measure, scene, item.detail, kTextStyleSizeCodeSm, width, 0x4E4C);
            const float left = maximum(r.left, (r.left + r.right - said - space - link) * .5f);
            text.emit({item.label, {&scene.widgets, row.label}, {left, y - line, left + said, y + line},
                       item_layout.clip_rectangle, colors.muted, kTextStyleSizeCodeSm, UiTextAlignment::start,
                       UiTextAlignment::center, TextWrapping::no_wrap, TextOverflow::ellipsis});
            text.emit({item.detail, {&scene.widgets, row.label},
                       {left + said + space, y - line, minimum(r.right, left + said + space + link), y + line},
                       item_layout.clip_rectangle, ui_emphasis_ink(theme), kTextStyleSizeCodeSm,
                       UiTextAlignment::start, UiTextAlignment::center, TextWrapping::no_wrap, TextOverflow::clip});
            continue;
        }
        const Color color = group ? colors.muted : menu_row_foreground(item, theme);
#else
        const Color color = menu_row_foreground(item, theme);
#endif
        const bool centered = (item.flags & popup_item_emoji) != 0;
        const Utf8View hints[] = {{},
                                  utf8_literal("Ctrl+Z"),
                                  utf8_literal("Ctrl+Y"),
                                  utf8_literal("Ctrl+X"),
                                  utf8_literal("Ctrl+C"),
                                  utf8_literal("Ctrl+V"),
                                  utf8_literal("Del"),
                                  utf8_literal("Ctrl+A")};
        static_assert(sizeof(hints) / sizeof(hints[0]) == popup_shortcut_count);
        const auto hint = kPopupShortcutHints && !centered && item.shortcut < popup_shortcut_count
                              ? hints[item.shortcut]
                              : Utf8View{};
        UiRect label_rectangle = label->content_rectangle;
        const bool shared_row = popup_item_menu_row(item);
        UiMenuRowGeometry menu_geometry{};
        if (shared_row) {
            if (!popup_scene_menu_row_geometry(scene, index, &menu_geometry)) return false;
            label_rectangle = menu_geometry.primary;
        }
        if (!shared_row && (item.flags & (popup_item_avatar | popup_item_emoji_preview)))
            label_rectangle.left = item_layout.row->rectangle.left + 48;
        // A Unicode emoji without an image shows its glyph (the detail) in the icon column, where images sit.
        const bool glyph_icon = (item.flags & popup_item_emoji_preview) && !item.regional_flag && !item.media_id;
        if (glyph_icon && item.detail.bytes)
            text.emit({item.detail,
                       {&scene.widgets, row.label},
                       row_picture(scene, *item_layout.row),
                       item_layout.clip_rectangle,
                       color,
#if defined(MAICORD_TOUCH_SHELL)
                       suggestions ? text_style_picker_touch_emoji : text_style_none,
#else
                       text_style_none,
#endif
                       UiTextAlignment::center,
                       UiTextAlignment::center,
                       TextWrapping::no_wrap,
                       TextOverflow::clip});
        const Utf8View detail_text = glyph_icon ? Utf8View{} : item.detail;
        if (detail_text.bytes) {
            Color detail_color = theme.text_primary;
            detail_color.alpha *= .65f;
#if defined(MAICORD_TOUCH_SHELL)
            if (group) detail_color = ui_emphasis_ink(theme);
#endif
            UiRect detail = shared_row ? menu_geometry.detail : label_rectangle;
            if (!shared_row) {
                detail.left = detail.right - minimum(180.0f, ui_rect_width(label_rectangle) * .42f);
                label_rectangle.right = maximum(label_rectangle.left, detail.left - 12);
            }
            const auto presentation = popup_item_menu_presentation(item);
            text.emit({detail_text,
                       {&scene.widgets, row.label},
                       detail,
                       shared_row ? ui_menu_row_slot_clip(menu_geometry, detail) : item_layout.clip_rectangle,
                       detail_color,
                       text_style_none,
                       shared_row && presentation.secondary_line ? UiTextAlignment::start : UiTextAlignment::end,
                       UiTextAlignment::center,
                       shared_row && presentation.extra_detail_lines ? TextWrapping::wrap : TextWrapping::no_wrap,
                       TextOverflow::ellipsis});
        }
        if (hint.bytes) {
            UiRect hint_rectangle = shared_row ? menu_geometry.shortcut : label_rectangle;
            if (!shared_row) {
                const float hint_width = minimum(72.0f, ui_rect_width(label_rectangle) * 0.45f);
                hint_rectangle.left = hint_rectangle.right - hint_width;
                label_rectangle.right = maximum(label_rectangle.left, hint_rectangle.left - 12.0f);
            }
            text.emit({hint,
                       {&scene.widgets, row.label},
                       hint_rectangle,
                       shared_row ? ui_menu_row_slot_clip(menu_geometry, hint_rectangle) : item_layout.clip_rectangle,
                       color,
                       text_style_none,
                       UiTextAlignment::end,
                       UiTextAlignment::center,
                       TextWrapping::no_wrap,
                       TextOverflow::ellipsis});
        }
        text.emit({item.label,
                   {&scene.widgets, row.label},
                   label_rectangle,
                   shared_row ? ui_menu_row_slot_clip(menu_geometry, label_rectangle) : item_layout.clip_rectangle,
                   color,
#if defined(MAICORD_TOUCH_SHELL)
                   (item.flags & popup_item_emoji) != 0 ? text_style_picker_emoji
                   : popup_item_sheet_button(item)      ? kPopupSheetButtonTextStyle
                   : sheet || card || suggestions       ? kTextStyleSizeCodeMd
                                                        : text_style_none,
#else
                   (item.flags & popup_item_emoji) != 0 ? text_style_picker_emoji : text_style_none,
#endif
                   centered ? UiTextAlignment::center : UiTextAlignment::start,
                   UiTextAlignment::center,
                   TextWrapping::no_wrap,
                   TextOverflow::ellipsis});
    }
    const auto feedback = popup_feedback_rectangle(scene);
    if (scene.feedback.text.bytes && ui_rect_has_area(feedback)) {
        auto label = feedback;
        label.left += scene.feedback.style.text_inset;
        label.right = maximum(label.left, label.right - scene.feedback.style.text_inset);
        if (const UiRect track = popup_feedback_slider(scene); ui_rect_has_area(track))
            label.bottom = maximum(label.top, track.top);
        const auto color =
            ui_foreground_color(theme, scene.feedback.error ? theme.notification : theme.text_secondary);
        text.emit({scene.feedback.text,
                   {&scene.widgets, scene.panel},
                   label,
                   feedback,
                   color,
                   text_style_subtext,
                   UiTextAlignment::start,
                   UiTextAlignment::center,
                   TextWrapping::no_wrap,
                   TextOverflow::ellipsis});
    }
    return text.ok();
}

PopupMediaPresentationStatus popup_media_presentation_resolve(const PopupScene& scene, u32 index,
                                                              PopupMediaCommand* command) noexcept {
    reset_value<PopupMediaCommand>(command);
    if (!scene.active || index >= scene.item_count || index >= scene.items.count)
        return PopupMediaPresentationStatus::invalid;
    const PopupItem& item = scene.items[index];
    const bool unicode_cell =
        (item.flags & popup_item_emoji) &&
        !(item.flags & (popup_item_custom_emoji | popup_item_avatar | popup_item_guild_icon));
    const u16 flag = item.regional_flag ? item.regional_flag
                     : unicode_cell     ? regional_flag_sequence(item.label)
                                        : 0;
    // A Unicode emoji row without an image (its glyph is drawn as text in the icon column) has no media.
    if (!flag && !item.media_id && (item.flags & popup_item_emoji_preview) &&
        !(item.flags & (popup_item_custom_emoji | popup_item_avatar | popup_item_guild_icon)))
        return PopupMediaPresentationStatus::skip;
    if (!flag && ((item.flags & (popup_item_custom_emoji | popup_item_avatar | popup_item_emoji_preview |
                                 popup_item_guild_icon)) == 0 ||
                  ((item.flags & popup_item_guild_icon) && !item.media_variant)))
        return PopupMediaPresentationStatus::skip;
    PopupItemLayout layout{};
    if ((!flag && item.media_id == 0) || !popup_scene_resolve_item_layout(scene, index, &layout))
        return PopupMediaPresentationStatus::invalid;
    if (!layout.visible) return PopupMediaPresentationStatus::skip;
    // Custom emoji own a fixed, centered label node in PopupScene; using its
    // rectangle keeps media and Unicode emoji on one layout path.
    *command = PopupMediaCommand{layout.label->rectangle,
                                 layout.clip_rectangle,
                                 item.media_id,
                                 item.media_flags,
                                 item.media_variant,
                                 (item.flags & popup_item_avatar) != 0,
                                 (item.flags & popup_item_guild_icon) != 0};
    command->regional_flag = flag;
    if (command->guild_icon) command->rectangle = ui_rect_centered(layout.row->rectangle, 32);
    if (command->avatar || (item.flags & popup_item_emoji_preview)) {
        const bool picker = picker_scene(scene);
        command->rectangle =
            picker ? picker_media_rectangle(item, *layout.row) : row_picture(scene, *layout.row);
        if (picker && command->avatar && (item.flags & popup_item_command_category))
            command->corner_radius = picker_media_radius(scene, index, command->rectangle);
        // A Generic row's icon (a game's) keeps its square, slightly rounded.
        else if (picker && command->avatar &&
                 !(item.flags & (popup_item_command_row | popup_item_command_section)))
            command->corner_radius = kPickerHeaderIcon * .25f;
    }
#if defined(MAICORD_TOUCH_SHELL)
    if (popup_scene_sheet(scene, scene.kind) && popup_item_sheet_header(item)) {
        command->rectangle = sheet_header_picture(layout.row->rectangle);
        command->corner_radius = command->avatar ? 0.f : kUiTouchHeaderPictureRadius;
    }
#endif
    return PopupMediaPresentationStatus::ready;
}

MediaAssetKey popup_media_url_key(u64 url_hash, MediaAttachmentFormat format) noexcept {
    // As profile media and the settings rows' default avatars: a still image by
    // URL at 512 px.
    auto key = media_asset_embed(url_hash, 1, 0, MediaEmbedResource::image, format, false,
                                 MediaResolutionTier::px512);
    key.kind = MediaAssetKind::profile_image;
    return key;
}

MediaAssetKey popup_media_asset_key(const PopupMediaCommand& command) noexcept {
    const bool animated = (command.media_flags & 1u) != 0;
    if (command.regional_flag) return media_asset_regional_flag(command.regional_flag);
    if (command.guild_icon)
        return media_asset_guild_icon(command.media_id, command.media_variant, animated);
    if (command.avatar && (command.media_flags & kPopupItemMediaUrl))
        return popup_media_url_key(command.media_id, static_cast<MediaAttachmentFormat>(command.media_variant));
    if (command.avatar) return media_asset_user_avatar(command.media_id, command.media_variant, animated);
    return media_asset_custom_emoji(command.media_id, animated);
}
} // namespace maicord
