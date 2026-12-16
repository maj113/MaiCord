#include "scene_internal.hpp"
#include "maicord/core/utf.hpp"
#include "maicord/core/hash.hpp"
#include "maicord/model/chat/sorted_search.hpp"
#include "maicord/ui/text/measure_cache.hpp"
#include "maicord/ui/widgets/kit.hpp"
#include "maicord/ui/widgets/icon.hpp"
#include "maicord/ui/widgets/badge.hpp"
// Not machine-outlined (see navigation_view.cpp): the layout and hit test code is 5 to 17 % faster.
#pragma clang attribute push([[clang::no_outline]], apply_to = function)

namespace maicord {
using namespace settings_scene_detail;

namespace settings_scene_detail {
namespace {
constexpr u16 interactive = ui_widget_enabled | ui_widget_hit_test | ui_widget_focusable;
// The page heading: 24/30 in the modal, 20/26 elsewhere; the official scroll-into-view paddings.
constexpr float kTitleLine = 30, kTitleLineCompact = 26, kRevealPadding = 16, kSidebarRevealPadding = 12;
constexpr float kSubtitleGap = 8, kSubtitleWidth = 560, kStatusPadding = 20, kMeterHeight = 4, kMarkdownClip = 180,
                kFootnoteGap = 20, kDisclosureChevron = 16, kDisclosureMinimum = 48,
                kPlainLine = 20, kNavGroupBelow = 4, kNavGroupAbove = 14, kNavFootRule = 9;
} // namespace
Entry* entries(UiSettingsScene& scene) noexcept {
    return static_cast<Entry*>(scene.storage.sidecar);
}
const Entry* entries(const UiSettingsScene& scene) noexcept {
    return static_cast<const Entry*>(scene.storage.sidecar);
}
namespace {
float* prefixes(UiSettingsScene& scene) noexcept {
    return reinterpret_cast<float*>(entries(scene) + scene.capacity);
}
const float* prefixes(const UiSettingsScene& scene) noexcept {
    return reinterpret_cast<const float*>(entries(scene) + scene.capacity);
}
} // namespace
bool editor_kind(UiSettingsControlKind kind) noexcept {
    return kind == UiSettingsControlKind::edit || kind == UiSettingsControlKind::multiline;
}
namespace {
bool side_control(UiSettingsControlKind kind) noexcept {
    return kind == UiSettingsControlKind::toggle || kind == UiSettingsControlKind::action ||
           kind == UiSettingsControlKind::segments;
}
// Kinds that share a card with their neighbours, and kinds that are a card of their own.
__forceinline bool grouped_kind(UiSettingsControlKind kind) noexcept {
    return kind != UiSettingsControlKind::category && kind != UiSettingsControlKind::notice &&
           kind != UiSettingsControlKind::tabs && kind != UiSettingsControlKind::error &&
           kind != UiSettingsControlKind::status && kind != UiSettingsControlKind::footnote &&
           kind != UiSettingsControlKind::preview;
}
} // namespace
// Sectioned pages: the space after a row that ends its section (the divider
// sits in its middle); none while error rows or a footnote follow, and after the last.
float section_trailing(const UiSettingsPageContent& content, u32 index) noexcept {
    if (!content.sectioned) return 0;
    const u32 next = index + 1;
    if (next >= content.controls.count || content.controls[next].kind == UiSettingsControlKind::error ||
        content.controls[next].kind == UiSettingsControlKind::footnote)
        return 0;
    // A grid's cells continue the section of the row before them.
    if (more(content, next, ui_settings_more_cell)) return 0;
    return kSectionGap * 2 + 1;
}
const UiSettingsControlPresentation* presentation(const UiSettingsPageContent& content, u32 index) noexcept {
    return content.presentation && index < content.controls.count ? &content.presentation[index] : nullptr;
}
RowLook row_look(const UiSettingsPageContent& content, u32 index) noexcept {
    const auto* p = presentation(content, index);
    if (!p) return {};
    return {p->flags, p->more, p->variant <= UiSettingsVariant::positive ? p->variant : UiSettingsVariant::standard};
}
bool marks(const UiSettingsPageContent& content, u32 index) noexcept {
    const auto* p = presentation(content, index);
    return p && (p->flags & ui_settings_presentation_marks) && content.controls[index].choices.count <= 32;
}
bool link(const UiSettingsPageContent& content, u32 index) noexcept {
    const auto* p = presentation(content, index);
    return p && (p->flags & ui_settings_presentation_link);
}
bool has_flag(const UiSettingsPageContent& content, u32 index, u8 flag) noexcept {
    const auto* p = presentation(content, index);
    return p && (p->flags & flag);
}
bool accent(const UiSettingsPageContent& content, u32 index) noexcept {
    return has_flag(content, index, ui_settings_presentation_accent);
}
// A styled list entry that fits its control: rows and cards on action rows,
// headers on category rows.
const UiSettingsListItem* list_item(const UiSettingsPageContent& content, u32 index) noexcept {
    if (!content.list_items || index >= content.controls.count) return nullptr;
    const auto& item = content.list_items[index];
    const auto kind = content.controls[index].kind;
    const bool fits = item.style == UiSettingsListStyle::header
                          ? kind == UiSettingsControlKind::category
                          : (item.style == UiSettingsListStyle::row || item.style == UiSettingsListStyle::card) &&
                                kind == UiSettingsControlKind::action;
    return fits ? &item : nullptr;
}
bool list_style(const UiSettingsPageContent& content, u32 index, UiSettingsListStyle style) noexcept {
    const auto* item = list_item(content, index);
    return item && item->style == style;
}
namespace {
// Action rows may carry list decorations: chips are their choices (list
// rows use choices[0] as their count instead).
bool chips(const UiSettingsPageContent& content, u32 index) noexcept {
    const auto& c = content.controls[index];
    return c.kind == UiSettingsControlKind::action && c.choices.data && c.choices.count && c.choices.count <= 16 &&
           !list_item(content, index);
}
} // namespace
float button_label_width(UiTextMeasureCache* measure, const Utf8View& label) noexcept {
    return ui_kit_text_width(measure, label, kUiKitTextLabelBold);
}
#if defined(MAICORD_TOUCH_SHELL)
namespace {
// An avatar row's circle on a touch page: the row's own size in DIPs (its default_choice, as the invite page's 32 of
// Discord's table rows), else the theme's.
float row_avatar_size(const UiSettingsMetrics& m, const UiSettingsPageContent& content, u32 index) noexcept {
    const u16 own = content.presentation ? content.presentation[index].default_choice : kUiSettingsNoDefault;
    return own && own != kUiSettingsNoDefault && !more(content, index, ui_settings_more_cell) ? own : m.avatar_size;
}
} // namespace
#endif
// The circle of an avatar row's lead, after the drag handle's slot when the row has one.
UiRect avatar_rect(const UiSettingsMetrics& m, const UiSettingsPageContent& content, u32 index, const UiRect& lead) noexcept {
    // A grid cell's cover fills its lead.
    if (more(content, index, ui_settings_more_cell)) return lead;
    const float left = lead.left + (has_flag(content, index, ui_settings_presentation_grip) ? m.grip_width + 4 : 0.f);
#if defined(MAICORD_TOUCH_SHELL)
    const float size = row_avatar_size(m, content, index), cy = (lead.top + lead.bottom) * .5f;
#else
    const float size = m.avatar_size, cy = (lead.top + lead.bottom) * .5f;
#endif
    return {left, cy - size * .5f, left + size, cy + size * .5f};
}
// A status row whose button fills with the meter level (a download's progress) instead of the meter drawing a bar.
bool progress_fill(const UiSettingsPageContent& content, u32 index) noexcept {
    const u16 level = content.meters ? content.meters[index] : kUiSettingsNoMeter;
    return more(content, index, ui_settings_more_progress_button) && level != kUiSettingsNoMeter &&
           level != kUiSettingsIndeterminateMeter;
}
bool status_glyph(const UiSettingsPageContent& content, u32 index) noexcept {
    const auto& c = content.controls[index];
    return c.kind == UiSettingsControlKind::status && c.action_label.bytes && !c.checked && !progress_fill(content, index);
}
UiRect status_button_label(UiTextMeasureCache* measure, const Utf8View& label, const UiRect& button, UiRect* glyph) noexcept {
    const float group = kStatusGlyphSize + kStatusGlyphGap + ui_kit_text_width(measure, label, kUiKitTextLabelBold);
    const float left = (button.left + button.right - group) * .5f, middle = (button.top + button.bottom) * .5f;
    *glyph = {left, middle - kStatusGlyphSize * .5f, left + kStatusGlyphSize, middle + kStatusGlyphSize * .5f};
    return {left + kStatusGlyphSize + kStatusGlyphGap, button.top, button.right, button.bottom};
}
u32 status_meta_flow(UiTextMeasureCache* measure, const Utf8View& meta, const UiRect& box, StatusMetaPart* out,
                     u32* count) noexcept {
    constexpr float kGap = 4;
    const float line = ui_kit_line_height(kUiKitTextSmall), width = ui_rect_width(box);
    const auto separator = [&](u32 at) noexcept {
        return at + 3 < meta.bytes && meta.data[at] == ' ' && static_cast<u8>(meta.data[at + 1]) == 0xC2 &&
               static_cast<u8>(meta.data[at + 2]) == 0xB7 && meta.data[at + 3] == ' ';
    };
    u32 parts = 0, lines = 0, begin = 0;
    float x = 0;
    while (begin < meta.bytes && parts < kStatusMetaParts) {
        u32 end = begin;
        while (end < meta.bytes && (parts + 1 == kStatusMetaParts || !separator(end))) ++end;
        Utf8View label{meta.data + begin, end - begin};
        float left = 0, label_width = ui_kit_text_width(measure, label, parts ? kUiKitTextSmall : kUiKitTextSmallBold);
        if (!parts) lines = 1;
        else {
            // The separator belongs to the part behind it and is drawn only when that part stays on the line.
            const Utf8View dotted{meta.data + begin - 3, end - begin + 3};
            const float dotted_width = ui_kit_text_width(measure, dotted, kUiKitTextSmall);
            if (x + kGap + dotted_width <= width) {
                label = dotted;
                label_width = dotted_width;
                left = x + kGap;
            } else ++lines;
        }
#if defined(MAICORD_TOUCH_SHELL)
        // A part wider than the box (on a phone, an install's refusal) wraps on lines of its own.
        u32 rows = 1;
        if (left == 0 && label_width > width) {
            rows = maximum(1u, static_cast<u32>(ui_kit_text_height(measure, label, parts ? kUiKitTextSmall : kUiKitTextSmallBold,
                                                                   width) / line + .5f));
            label_width = width;
        }
        if (out)
            out[parts] = {label, {box.left + left, box.top + static_cast<float>(lines - 1) * line, box.left + left + label_width,
                                  box.top + static_cast<float>(lines - 1 + rows) * line}, parts == 0, rows > 1};
        lines += rows - 1;
#else
        if (out)
            out[parts] = {label, {box.left + left, box.top + static_cast<float>(lines - 1) * line, box.left + left + label_width,
                                  box.top + static_cast<float>(lines) * line}, parts == 0};
#endif
        x = left + label_width;
        ++parts;
        begin = end + (end < meta.bytes ? 4 : 0);
    }
    if (count) *count = parts;
    return lines;
}
RowContext row_context(const UiSettingsScene& scene) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    return {scene.measure, &scene.markdown, scene.presentation == UiSettingsPresentation::modal || stacked(scene),
            stacked(scene), stacked(scene) && scene.search.view.text.bytes != 0, touch_hero(scene)};
#else
    return {scene.measure, &scene.markdown, scene.presentation == UiSettingsPresentation::modal};
#endif
}
u8 card_edges(const UiSettingsPageContent& content, u32 index, const RowContext& context) noexcept {
    if (!context.cards || content.sectioned) return card_none;
    const auto kind = content.controls[index].kind;
#if defined(MAICORD_TOUCH_SHELL)
    // A phone's search results: each row its own card.
    if (context.results && kind == UiSettingsControlKind::disclosure)
        return card_member | card_first | card_last;
    // A hero page's status row is the page's centre, with no card.
    if (context.hero && kind == UiSettingsControlKind::status) return card_none;
#endif
    if (kind == UiSettingsControlKind::status) return card_member | card_first | card_last;
    // List rows and cards draw their own plates; the rest of the field kinds share one.
#if defined(MAICORD_TOUCH_SHELL)
    // On a touch page a field stands alone under its title, outlined, as Discord's (a grid's cells excepted).
    const auto member = [&](u32 i) noexcept {
        return i < content.controls.count && grouped_kind(content.controls[i].kind) && !list_item(content, i) &&
               !(context.touch && editor_kind(content.controls[i].kind) && !more(content, i, ui_settings_more_cell));
    };
#else
    const auto member = [&](u32 i) noexcept {
        return i < content.controls.count && grouped_kind(content.controls[i].kind) && !list_item(content, i);
    };
#endif
    if (!member(index)) return card_none;
    return static_cast<u8>(card_member | (index && member(index - 1) ? 0 : card_first) |
                           (member(index + 1) ? 0 : card_last));
}
UiMarkdown* markdown_block(const UiSettingsPageContent& content, u32 index, const RowContext& context) noexcept {
    const auto& c = content.controls[index];
    if (c.kind != UiSettingsControlKind::markdown || !context.markdown || c.description.bytes > kUiMarkdownSourceMaximum)
        return nullptr;
    auto* block = ui_markdown_bank_block(context.markdown, c.id);
    return block && ui_markdown_parse(block, c.description, text_size_sm, ui_markdown_bank_scratch(*context.markdown))
               ? block
               : nullptr;
}
u8 chip_tone(const UiSettingsPageContent& content, u32 index, u32 chip) noexcept {
    const auto* p = presentation(content, index);
    return p && chip < 8 ? static_cast<u8>((p->chip_tones >> (chip * 2)) & 3) : u8{0};
}
void flow_chips(const UiSettingsControl& c, UiTextMeasureCache* measure, float left, float top, float width, UiRect* out,
                float* height) noexcept {
    float x = 0, y = 0;
    for (u32 i = 0; i < c.choices.count && i < 8; ++i) {
        const float chip = ui_chip_width(ui_kit_text_width(measure, c.choices[i], kUiKitTextSmall));
        if (x > 0 && x + kUiKitChipGap + chip > width) {
            x = 0;
            y += kUiKitChipHeight + kUiKitChipGap;
        }
        if (x > 0) x += kUiKitChipGap;
        out[i] = {left + x, top + y, left + x + chip, top + y + kUiKitChipHeight};
        x += chip;
    }
    *height = c.choices.count ? y + kUiKitChipHeight : 0;
}
namespace {
// Slider labels are estimated generously so a value never ellipsizes.
float slider_label_width(const Utf8View& label) noexcept {
    return ui_settings_text_width(label, kUiSettingsDescriptionEm) * 1.25f + 4;
}
// The value label of a slider without marks sits at the end of its label
// line, as wide as its widest end or current label.
__forceinline float slider_value_width(const UiSettingsControl& c) noexcept {
    if (!c.choices.count) return 0;
    const Utf8View ends[]{c.choices[0], c.choices[c.choices.count - 1],
                          c.choices[minimum(c.selected_choice, c.choices.count - 1)]};
    float width = 0;
    for (const auto label : ends) width = maximum(width, slider_label_width(label));
    return width;
}
// Mark sliders inset their track so the end labels, centred on the end
// ticks, stay inside the column.
float slider_mark_inset(const UiSettingsLayoutTokens& t, const UiSettingsControl& c) noexcept {
    if (!c.choices.count) return 0;
    const float half = maximum(slider_label_width(c.choices[0]), slider_label_width(c.choices[c.choices.count - 1])) * .5f;
    return maximum(0.f, half - t.metric.slider_grabber * .5f);
}

// Multi-line fields grow with their text from three lines (four with a
// counter) to the style's height, then scroll; lines are estimated like other
// settings text.
float multiline_height(const UiSettingsStyle& style, const UiSettingsControl& c, float width) noexcept {
    const float inner = maximum(1.f, width - style.field_padding * 2);
    const Utf8View text = c.editor ? c.editor->view.text : Utf8View{};
    u32 lines = 0, start = 0;
    for (u32 i = 0; i <= text.bytes; ++i)
        if (i == text.bytes || text.data[i] == '\n') {
            lines += maximum(1u, ui_settings_text_lines({text.data + start, i - start}, kUiSettingsLabelEm, inner));
            start = i + 1;
        }
    const u32 minimum_lines = c.action_label.bytes ? 4u : 3u;
    const float grown =
        static_cast<float>(maximum(lines, minimum_lines)) * kUiSettingsLabelLine + style.field_padding * 2;
    return minimum(grown, maximum(style.multiline_height, style.single_height));
}

} // namespace
ListParts list_parts(const UiSettingsLayoutTokens& t, const UiSettingsPageContent& content, u32 index,
                     const UiRect& row) noexcept {
    const auto& m = t.metric;
    ListParts parts{};
    const auto* item = list_item(content, index);
    if (!item) return parts;
    const float cy = (row.top + row.bottom) * .5f;
    if (item->style == UiSettingsListStyle::card) {
        const float inset = m.row_padding * .5f;
        parts.content = {row.left, row.top + inset, row.right, row.bottom - inset};
        const float pad = m.notice_padding, tile = m.avatar_size;
        parts.icon = {parts.content.left + pad, cy - tile * .5f, parts.content.left + pad + tile, cy + tile * .5f};
        const float right = parts.content.right - pad;
        parts.chevron = {right - m.list_icon, cy - m.list_icon * .5f, right, cy + m.list_icon * .5f};
        return parts;
    }
    parts.content = {row.left + m.lead_gap, row.top, row.right - m.lead_gap, row.bottom};
    // Every row keeps the grip's slot so glyphs align whether it drags or not.
    float x = parts.content.left + m.grip_width + m.chip_gap;
    parts.icon = {x, cy - m.list_icon * .5f, x + m.list_icon, cy + m.list_icon * .5f};
    // The lock keeps a fixed slot so names line up on every row.
    x = parts.icon.right + m.chip_gap * 2;
    const float lock = m.list_icon * .75f;
    parts.lock = {x, cy - lock * .5f, x + lock, cy + lock * .5f};
    float right = parts.content.right;
    for (u32 i = kUiSettingsListActions; i-- > 0;) {
        parts.actions[i] = {right - m.list_action, cy - m.list_action * .5f, right, cy + m.list_action * .5f};
        right -= m.list_action + m.chip_gap;
    }
    parts.column = {right - m.list_column, cy - m.list_action * .5f, right - m.chip_gap, cy + m.list_action * .5f};
    return parts;
}
namespace {
float lead_width(const UiSettingsLayoutTokens& t, const UiSettingsControl& c, u8 flags) noexcept {
    if (c.kind != UiSettingsControlKind::action) return 0;
    const auto& m = t.metric;
    float width = flags & ui_settings_presentation_grip ? m.grip_width + 4 : 0;
    if (flags & ui_settings_presentation_avatar) width += m.avatar_size + m.lead_gap + 4;
    else if (flags & ui_settings_presentation_accent) width += m.accent_dot + m.lead_gap;
    return width;
}
float text_block(const UiSettingsMetrics& m, const Utf8View& label, const Utf8View& description, float width,
                 UiTextMeasureCache* measure) noexcept {
    float height = label.bytes ? kUiSettingsLabelLine : 0;
    if (description.bytes)
        height += (label.bytes ? m.label_gap : 0) + ui_kit_text_height(measure, description, kUiKitTextSmall, width);
    return height;
}
// The trailing dropdown of a choice row: as wide as its current value, within the select width and 40% of the row.
__forceinline float dropdown_width(const UiSettingsLayoutTokens& t, const UiSettingsControl& c, float row_width,
                     UiTextMeasureCache* measure) noexcept {
    const Utf8View value = c.selected_choice < c.choices.count ? c.choices[c.selected_choice] : utf8_literal("Select\xE2\x80\xA6");
    return ui_dropdown_width(t, ui_kit_text_width(measure, value, kUiKitTextLabel), minimum(320.f, row_width * .4f));
}
// Segmented text look: equal items measured from the labels, bold so the selected one fits.
float segmented_width(const UiSettingsLayoutTokens& t, const UiSettingsControl& c, UiTextMeasureCache* measure) noexcept {
    float widths[kUiSegmentedMaximum]{};
    const u32 count = minimum<u32>(c.choices.count, kUiSegmentedMaximum);
    for (u32 i = 0; i < count; ++i)
        widths[i] = ui_kit_text_width(measure, c.choices[i], kUiKitTextLabelBold);
    return ui_segmented_width(t, ui_segmented_item_width(widths, count), count);
}
// Shifts every rectangle of a row down (centring a short row in its minimum height).
void shift_rows(RowLayout* r, float dy) noexcept {
    UiRect* const parts[]{&r->label, &r->description, &r->control, &r->lead, &r->chips, &r->value};
    for (UiRect* rect : parts)
        if (ui_rect_has_area(*rect)) rect->top += dy, rect->bottom += dy;
}
__forceinline float swatch_rows_height(const UiSettingsLayoutTokens& t, u32 count, float width) noexcept {
    const u32 columns = ui_swatch_columns(t, width);
    const u32 rows = (count + columns - 1) / columns;
    return rows ? rows * (t.metric.swatch + ui_swatch_label_height()) + (rows - 1) * t.metric.swatch_gap * .5f + 4
                : 0;
}
} // namespace
bool more(const UiSettingsPageContent& content, u32 index, u8 flag) noexcept {
    const auto* p = presentation(content, index);
    return p && (p->more & flag);
}
namespace {
inline bool cell_kind(UiSettingsControlKind kind) noexcept {
    return kind == UiSettingsControlKind::edit || kind == UiSettingsControlKind::action;
}
// Rows i and j are cells of one run: both cells, of one kind and column count.
bool same_run(const UiSettingsPageContent& content, u32 i, u32 j) noexcept {
    return more(content, i, ui_settings_more_cell) && more(content, j, ui_settings_more_cell) &&
           content.controls[i].kind == content.controls[j].kind && cell_kind(content.controls[i].kind) &&
           content.presentation[i].default_choice == content.presentation[j].default_choice;
}
} // namespace
CellPlace cell_place(const UiSettingsPageContent& content, u32 index) noexcept {
    CellPlace place{};
    if (index >= content.controls.count || !more(content, index, ui_settings_more_cell) ||
        !cell_kind(content.controls[index].kind))
        return place;
    place.cell = true;
    place.run_first = index;
    while (place.run_first && same_run(content, place.run_first - 1, index)) --place.run_first;
    place.run_end = index + 1;
    while (place.run_end < content.controls.count && same_run(content, place.run_end, index))
        ++place.run_end;
    const u16 columns = content.presentation[index].default_choice;
    place.columns = columns && columns <= 8 ? columns : 1;
    place.column = (index - place.run_first) % place.columns;
    place.line_first = index - place.column;
    place.line_end = minimum(place.line_first + place.columns, place.run_end);
    return place;
}
float cell_width(const UiSettingsLayoutTokens& t, float width, u32 columns) noexcept {
    const float gaps = t.metric.lead_gap * static_cast<float>(columns - 1);
    return maximum(1.f, (width - gaps) / static_cast<float>(columns));
}
UiRect banner_tile_rect(const UiSettingsLayoutTokens& t, const UiRect& field, u32 index) noexcept {
    const float width = cell_width(t, ui_rect_width(field), kBannerTileColumns), height = width * .6f;
    const float x = field.left + static_cast<float>(index % kBannerTileColumns) * (width + t.metric.lead_gap);
    const float y = field.top + static_cast<float>(index / kBannerTileColumns) * (height + t.metric.lead_gap);
    return {x, y, x + width, y + height};
}
inline float banner_tiles_height(const UiSettingsLayoutTokens& t, u32 count, float width) noexcept {
    const u32 lines = (count + kBannerTileColumns - 1) / kBannerTileColumns;
    const float tile = cell_width(t, width, kBannerTileColumns) * .6f;
    return lines ? static_cast<float>(lines) * tile + static_cast<float>(lines - 1) * t.metric.lead_gap : 0;
}
u32 banner_tile_hit(const UiSettingsLayoutTokens& t, const UiRect& field, u32 count, float x, float y) noexcept {
    for (u32 i = 0; i < count; ++i)
        if (ui_rect_contains(banner_tile_rect(t, field, i), x, y)) return i;
    return ~0u;
}
namespace {
// Room around the outer tiles for the selection ring.
constexpr float kGlyphTileRing = 3;
u32 glyph_columns(const UiSettingsLayoutTokens& t, float width) noexcept {
    const float pitch = kGlyphTile + t.metric.lead_gap;
    return maximum(1u, static_cast<u32>((width - kGlyphTileRing * 2 + t.metric.lead_gap) / pitch));
}
} // namespace
UiRect glyph_tile_rect(const UiSettingsLayoutTokens& t, const UiRect& field, u32 index) noexcept {
    const u32 columns = glyph_columns(t, ui_rect_width(field));
    const float pitch = kGlyphTile + t.metric.lead_gap;
    const float x = field.left + kGlyphTileRing + static_cast<float>(index % columns) * pitch;
    const float y = field.top + kGlyphTileRing + static_cast<float>(index / columns) * pitch;
    return {x, y, x + kGlyphTile, y + kGlyphTile};
}
inline float glyph_tiles_height(const UiSettingsLayoutTokens& t, u32 count, float width) noexcept {
    const u32 columns = glyph_columns(t, width), lines = (count + columns - 1) / columns;
    return lines ? static_cast<float>(lines) * (kGlyphTile + t.metric.lead_gap) - t.metric.lead_gap + kGlyphTileRing * 2
                 : 0;
}
u32 glyph_tile_hit(const UiSettingsLayoutTokens& t, const UiRect& field, u32 count, float x, float y) noexcept {
    for (u32 i = 0; i < count; ++i)
        if (ui_rect_contains(glyph_tile_rect(t, field, i), x, y)) return i;
    return ~0u;
}
const UiSettingsGlyphTile* glyph_tile(const UiSettingsPageContent& content, u32 index, u32 offset) noexcept {
    if (!content.glyph_tiles || !content.presentation || index >= content.controls.count) return nullptr;
    const u32 at = content.presentation[index].default_choice + offset;
    return at < content.glyph_tile_count ? &content.glyph_tiles[at] : nullptr;
}
bool glyph_image(const UiSettingsGlyphTile* glyph) noexcept {
    return glyph && glyph->media.key.kind == MediaAssetKind::profile_image && glyph->media.key.id &&
           glyph->media.url.bytes;
}
UiRect glyph_image_rect(const UiRect& tile) noexcept {
    return ui_rect_shrink(tile, (kGlyphTile - kUiSettingsGlyphImageDips) * .5f);
}
UiRect glyph_chip_image_rect(const UiRect& tag) noexcept {
    const float cy = (tag.top + tag.bottom) * .5f, x = tag.left + kUiBadgeCompactPadding;
    return {x, cy - kUiBadgeCompactIcon * .5f, x + kUiBadgeCompactIcon, cy + kUiBadgeCompactIcon * .5f};
}
inline UiRect cell_lead_button(const UiSettingsLayoutTokens& t, const UiRect& field) noexcept {
    const float size = t.metric.chip_height, cy = (field.top + field.bottom) * .5f;
    const float left = field.left + t.metric.chip_padding;
    return {left, cy - size * .5f, left + size, cy + size * .5f};
}
inline UiRect cell_clear_button(const UiSettingsLayoutTokens& t, const UiRect& field) noexcept {
    const float size = t.metric.chip_height, cy = (field.top + field.bottom) * .5f;
    const float right = field.right - t.metric.chip_padding;
    return {right - size, cy - size * .5f, right, cy + size * .5f};
}
RowLayout row_layout(const UiSettingsLayoutTokens& t, const UiSettingsStyle& style, const UiSettingsPageContent& content,
                     u32 index, float left, float top, float width, const RowContext& context) noexcept {
    const auto& m = t.metric;
    const auto& c = content.controls[index];
    auto* measure = context.measure;
    const auto look = row_look(content, index);
    RowLayout r{};
#if defined(MAICORD_TOUCH_SHELL)
    if (context.touch && c.kind == UiSettingsControlKind::category && !c.label.bytes && !c.description.bytes) {
        // A touch page's untitled group: only the gap between two cards.
        r.height = kUiTouchCardGap;
        r.row = {left, top, left + width, top + r.height};
        return r;
    }
#endif
    if (c.kind == UiSettingsControlKind::category) {
        const float gap = index ? m.category_gap : 0;
        // Headings of a card page sit 4 DIP in, where the card's corner curve starts.
        const float indent = context.cards && !content.sectioned ? 4.f : 0.f;
        float right = left + width - (look.flags & ui_settings_presentation_link ? 24 : 0);
        if (list_style(content, index, UiSettingsListStyle::header)) {
            // The column title sits over the list rows' count column.
            const float column_right = left + width - m.lead_gap - (m.list_action + m.chip_gap) * kUiSettingsListActions;
            r.value = {column_right - m.list_column, top + gap, column_right - m.chip_gap,
                       top + gap + kUiSettingsLabelLine};
            right = minimum(right, r.value.left - m.control_gap);
        }
        r.label = {left + indent, top + gap, right, top + gap + kUiSettingsLabelLine};
        if (c.detail.bytes) {
            // An inline note after the title ("Synced with your Discord account").
            const float title = ui_kit_text_width(measure, c.label, kUiKitTextBodyBold);
            const float at = minimum(right, r.label.left + title + 12);
            r.tag = {at, r.label.top + 1, right, r.label.bottom};
            r.label.right = at - 4;
        }
        float bottom = r.label.bottom;
        if (c.description.bytes) {
            const float lines = text_block(m, {}, c.description, right - left - indent, measure);
            r.description = {left + indent, bottom + m.label_gap, right, bottom + m.label_gap + lines};
            bottom = r.description.bottom;
        }
        r.height = bottom - top + m.category_heading_gap;
        r.row = {left, top, left + width, top + r.height};
        return r;
    }
    if (c.kind == UiSettingsControlKind::notice) {
        const float pad = m.notice_padding;
        const bool button = c.action_label.bytes != 0;
        const float button_width =
            button ? ui_settings_button_width(t, UiSettingsButtonSize::compact, button_label_width(measure, c.action_label)) : 0;
        const float text_width = width - pad * 2 - (button ? button_width + pad : 0);
        const float text_height = maximum(kUiSettingsDescriptionLine, text_block(m, c.label, c.description, text_width, measure));
        const float inner = maximum(text_height, button ? m.button_small : 0.f);
        const float box_top = top + m.row_padding * .5f;
        r.row = {left, top, left + width, box_top + inner + pad * 2 + m.row_padding * .5f};
        r.control = {left, box_top, left + width, box_top + inner + pad * 2};
        r.label = {left + pad, box_top + pad, left + pad + text_width, box_top + pad + kUiSettingsLabelLine};
        if (c.description.bytes) {
            const float label_bottom = c.label.bytes ? r.label.bottom + m.label_gap : box_top + pad;
            r.description = {left + pad, label_bottom, left + pad + text_width, box_top + pad + text_height};
        }
        if (button) {
            const float height = m.button_small, middle = (r.control.top + r.control.bottom) * .5f;
            r.control = {r.control.right - pad - button_width, middle - height * .5f, r.control.right - pad,
                         middle + height * .5f};
        } else reset_value(&r.control);
        r.height = ui_rect_height(r.row);
        return r;
    }
    if (c.kind == UiSettingsControlKind::tabs) {
        r.control = {left, top, left + width, top + kTabBarHeight};
        r.height = kTabBarHeight + kTabBarMargin;
        r.row = {left, top, left + width, top + r.height};
        return r;
    }
    if (c.kind == UiSettingsControlKind::error) {
        const float lines = static_cast<float>(ui_settings_text_lines(c.label, kUiSettingsDescriptionEm * 1.04f, width));
        r.label = {left, top + 8, left + width, top + 8 + lines * kUiSettingsDescriptionLine};
        r.height = 8 + lines * kUiSettingsDescriptionLine + section_trailing(content, index);
        r.row = {left, top, left + width, top + r.height};
        return r;
    }
#if defined(MAICORD_TOUCH_SHELL)
    if (context.hero && c.kind == UiSettingsControlKind::status) {
        // A hero page's centre: the round tile, then the title, the text and the detail (a warning) centred under it,
        // each wrapped in the page's width.
        const float text_width = maximum(1.f, width);
        const float middle = left + width * .5f, tile_top = top + kTouchHeroTop;
        r.lead = {middle - kTouchHeroTile * .5f, tile_top, middle + kTouchHeroTile * .5f, tile_top + kTouchHeroTile};
        const float title = ui_kit_text_height(measure, c.label, kUiKitTextHeading, text_width);
        r.label = {left, r.lead.bottom + kTouchHeroGap, left + width, r.lead.bottom + kTouchHeroGap + title};
        float bottom = r.label.bottom;
        if (c.description.bytes) {
            const float text = ui_kit_text_height(measure, c.description, kUiKitTextBody, text_width);
            r.description = {left, bottom + kTouchHeroTextGap, left + width, bottom + kTouchHeroTextGap + text};
            bottom = r.description.bottom;
        }
        if (c.detail.bytes) {
            const float text = ui_kit_text_height(measure, c.detail, kUiKitTextBody, text_width);
            r.value = {left, bottom + kTouchHeroTextGap, left + width, bottom + kTouchHeroTextGap + text};
            bottom = r.value.bottom;
        }
        r.height = bottom - top + kTouchHeroGap;
        r.row = {left, top, left + width, top + r.height};
        return r;
    }
    if (context.touch && c.kind == UiSettingsControlKind::status) {
        // A touch page's status card, stacked: the tile with the whole title beside it (wrapped), the meta line and the
        // chips (a wrapping row) across the card under them, then the action as a full-width button kUiTouchTarget tall
        // with its caption centred under it, and an optional meter along the bottom.
        const float pad = m.card_inset, icon = m.status_icon, gap = 12;
        const bool button = c.action_label.bytes != 0, caption = c.detail.bytes != 0;
        const float text_left = left + pad, right = left + width - pad, text_width = maximum(1.f, right - text_left);
        const float title_left = text_left + icon + gap, title_width = maximum(1.f, right - title_left);
        const float title = ui_kit_text_height(measure, c.label, kUiKitTextHeading, title_width);
        const float head = maximum(icon, title), head_top = top + pad;
        r.lead = {text_left, head_top + (head - icon) * .5f, text_left + icon, head_top + (head + icon) * .5f};
        r.label = {title_left, head_top + (head - title) * .5f, right, head_top + (head + title) * .5f};
        float bottom = head_top + head;
        const float meta_height = look.more & ui_settings_more_meta_parts
                                      ? static_cast<float>(status_meta_flow(measure, c.description, {0, 0, text_width, 0}, nullptr, nullptr)) *
                                            ui_kit_line_height(kUiKitTextSmall)
                                      : ui_kit_text_height(measure, c.description, kUiKitTextSmall, text_width);
        if (meta_height > 0) {
            r.description = {text_left, bottom + gap, right, bottom + gap + meta_height};
            bottom = r.description.bottom;
        }
        UiRect chip_rects[8];
        float chips_height = 0;
        flow_chips(c, measure, text_left, 0, text_width, chip_rects, &chips_height);
        if (chips_height > 0) {
            r.chips = {text_left, bottom + m.field_gap, right, bottom + m.field_gap + chips_height};
            bottom = r.chips.bottom;
        }
        if (button) {
            r.control = {text_left, bottom + 16, right, bottom + 16 + kUiTouchTarget};
            bottom = r.control.bottom;
        }
        if (caption) {
            const float at = bottom + (button ? 8 : gap);
            r.value = {text_left, at, right, at + kUiSettingsCaptionLine};
            bottom = r.value.bottom;
        }
        if (content.meters && content.meters[index] != kUiSettingsNoMeter && !(look.more & ui_settings_more_progress_button)) {
            r.meter = {text_left, bottom + 16, right, bottom + 16 + kMeterHeight};
            bottom = r.meter.bottom;
        }
        r.height = bottom - top + pad;
        r.row = {left, top, left + width, top + r.height};
        return r;
    }
#endif
    if (c.kind == UiSettingsControlKind::status) {
        // A card of its own: icon tile, title, meta line and chips, the action (and its caption) at the end, an
        // optional meter along the bottom.
        const float pad = kStatusPadding, icon = m.status_icon, gap = 16;
        const bool button = c.action_label.bytes != 0, caption = c.detail.bytes != 0;
        const float button_width =
            button ? ui_settings_button_width(t, UiSettingsButtonSize::regular,
                                              ui_kit_text_width(measure, c.action_label, kUiKitTextLabelBold) +
                                                  (status_glyph(content, index) ? kStatusGlyphSize + kStatusGlyphGap : 0.f))
                   : 0;
        const float caption_width = caption ? ui_kit_text_width(measure, c.detail, kUiKitTextSmall) : 0;
        const float action_width = maximum(button_width, caption_width);
        const float right = left + width - pad, text_left = left + pad + icon + gap;
        const float text_right = right - (action_width > 0 ? action_width + gap : 0);
        const float text_width = maximum(1.f, text_right - text_left);
        const float title_height = ui_kit_line_height(kUiKitTextHeading);
        const float meta_height = look.more & ui_settings_more_meta_parts
                                      ? static_cast<float>(status_meta_flow(measure, c.description, {0, 0, text_width, 0}, nullptr, nullptr)) *
                                            ui_kit_line_height(kUiKitTextSmall)
                                      : ui_kit_text_height(measure, c.description, kUiKitTextSmall, text_width);
        UiRect chip_rects[8];
        float chips_height = 0;
        flow_chips(c, measure, text_left, 0, text_width, chip_rects, &chips_height);
        const float text_height = title_height + (meta_height > 0 ? m.label_gap + meta_height : 0) +
                                  (chips_height > 0 ? m.field_gap + chips_height : 0);
        const float action_height = (button ? m.button_medium : 0) +
                                    (caption ? (button ? 4 : 0) + kUiSettingsCaptionLine : 0);
        const float inner = maximum(maximum(icon, text_height), action_height);
        const bool meter = content.meters && content.meters[index] != kUiSettingsNoMeter &&
                           !(look.more & ui_settings_more_progress_button);
        r.height = pad * 2 + inner + (meter ? gap + kMeterHeight : 0);
        r.row = {left, top, left + width, top + r.height};
        const float inner_top = top + pad;
        const float icon_top = inner_top + (inner - icon) * .5f, text_top = inner_top + (inner - text_height) * .5f;
        r.lead = {left + pad, icon_top, left + pad + icon, icon_top + icon};
        // The label's box is 2 DIP taller on each side than its line so a bold 20 pt face's descenders stay inside the clip.
        r.label = {text_left, text_top - 2, text_right, text_top + title_height + 2};
        float bottom = text_top + title_height;
        if (meta_height > 0) {
            r.description = {text_left, bottom + m.label_gap, text_right, bottom + m.label_gap + meta_height};
            bottom = r.description.bottom;
        }
        if (chips_height > 0)
            r.chips = {text_left, bottom + m.field_gap, text_right, bottom + m.field_gap + chips_height};
        const float action_top = inner_top + (inner - action_height) * .5f;
        if (button) r.control = {right - button_width, action_top, right, action_top + m.button_medium};
        if (caption) {
            const float at = button ? r.control.bottom + 4 : action_top;
            r.value = {right - caption_width, at, right, at + kUiSettingsCaptionLine};
        }
        if (meter)
            r.meter = {left + pad, inner_top + inner + gap, right, inner_top + inner + gap + kMeterHeight};
        return r;
    }
#if defined(MAICORD_TOUCH_SHELL)
    if (touch_table_row(c, context, (card_edges(content, index, context) & card_member) != 0)) {
        // A table row (ui/theme/touch_table.hpp): a search hit's label with its place under it, a link's label with
        // its description under it, or a choice's label with its value at the end; a chevron last. The whole row is
        // the control: a tap opens the hit's page, the link's page or the choice's sheet. Each search hit is a card
        // of its own, kUiTouchCardGap under the one before.
        // The chevron's glyph box is centred in a square as tall as the row at its end (ui_touch_row_inset). A hit's
        // label and place keep a line each (the place is a breadcrumb); elsewhere the texts wrap in the width the
        // value leaves, and the row grows by the lines they add.
        // A disclosure's detail (an update's dev.N tag or version) is its chip before the chevron, as the desktop's
        // tag. A plain line (a commit of the update's notes) opens nothing: it has no chevron, its chip at the end.
        const bool link = c.kind == UiSettingsControlKind::disclosure;
        const bool below = link && c.description.bytes;
        const bool plain = link && (look.more & ui_settings_more_plain);
        const float pad = m.card_inset, row = below ? kUiTouchRowTallHeight : kUiTouchRowHeight;
        const float end = plain ? left + width - pad : left + width - ui_touch_row_inset(row, kUiTouchRowIconGlyph);
        const float tag = link && c.detail.bytes ? ui_chip_width(ui_kit_text_width(measure, c.detail, kUiKitTextSmall)) : 0;
        const float tag_right = plain ? end : end - kUiTouchRowIconGlyph - kUiTouchRowChevronGap;
        const float text_right = tag > 0 ? tag_right - tag - kUiTouchRowChevronGap : tag_right;
        const Utf8View shown = link ? Utf8View{} : touch_choice_value(c);
        const float value =
            shown.bytes ? minimum(ui_kit_text_width(measure, shown, kUiKitTextLabel), width * .45f) : 0.f;
        const float label_right =
            maximum(left + pad + 1, text_right - value - (value > 0 ? kUiTouchRowChevronGap : 0.f));
        const float text_width = label_right - left - pad;
        const float label = context.results ? kUiTouchLabelLine
                                            : maximum(kUiTouchLabelLine,
                                                      ui_kit_text_height(measure, c.label, kUiKitTextBody, text_width));
        const float sub = !below           ? 0.f
                          : context.results ? kUiTouchSubLabelLine
                                            : maximum(kUiTouchSubLabelLine, ui_kit_text_height(measure, c.description,
                                                                                               kUiKitTextLabel, text_width));
        const float above = context.results && index ? kUiTouchCardGap : 0.f;
        const float height = maximum(row, label + sub + 2 * kUiTouchRowPadding);
        r.height = above + height;
        top += above;
        r.row = r.control = {left, top, left + width, top + height};
        const float middle = top + height * .5f, text_top = middle - (label + sub) * .5f;
        if (!plain)
            r.lead = {end - kUiTouchRowIconGlyph, middle - kUiTouchRowIconGlyph * .5f, end,
                      middle + kUiTouchRowIconGlyph * .5f};
        if (tag > 0)
            r.tag = {tag_right - tag, middle - kUiKitChipHeight * .5f, tag_right, middle + kUiKitChipHeight * .5f};
        r.label = {left + pad, text_top, label_right, text_top + label};
        if (below) r.description = {left + pad, r.label.bottom, label_right, r.label.bottom + sub};
        // The value is drawn at the end of its box and a pixel grid can draw it wider than measured: the box keeps the
        // label's gap to spare, which would otherwise shorten the value to an ellipsis.
        if (!link)
            r.value = {text_right - value - (value > 0 ? kUiTouchRowChevronGap : 0.f), middle - kUiTouchSubLabelLine * .5f,
                       text_right, middle + kUiTouchSubLabelLine * .5f};
        return r;
    }
    if (touch_danger_row(c, look.variant, context, (card_edges(content, index, context) & card_member) != 0)) {
        // The danger row: its glyph in a 32 box 12 from the card's edge (ui_touch_row_inset), its label from the
        // table rows' label inset, wrapped.
        const float box = ui_touch_row_inset(kUiTouchRowHeight, kUiTouchRowIconBox);
        const float text_left = left + kUiTouchRowLabelInset, text_right = left + width - m.card_inset;
        const float label = maximum(kUiTouchLabelLine, ui_kit_text_height(measure, c.label, kUiKitTextBody,
                                                                         maximum(1.f, text_right - text_left)));
        r.height = maximum(kUiTouchRowHeight, label + 2 * kUiTouchRowPadding);
        r.row = r.control = {left, top, left + width, top + r.height};
        const float middle = top + r.height * .5f;
        r.lead = {left + box, middle - kUiTouchRowIconBox * .5f, left + box + kUiTouchRowIconBox,
                  middle + kUiTouchRowIconBox * .5f};
        r.label = {text_left, middle - label * .5f, maximum(text_left + 1, text_right), middle + label * .5f};
        return r;
    }
    if (touch_option_rows(c, (look.flags & ui_settings_presentation_tristate) != 0, context.touch,
                          (card_edges(content, index, context) & card_member) != 0)) {
        // The group's label and description, then a table row per option (its label, the radio at the end). An
        // untitled group (the category row above names it) is its rows alone.
        const float pad = m.card_inset, text_width = maximum(1.f, width - pad * 2);
        float y = top;
        if (c.label.bytes || c.description.bytes) {
            const float label =
                maximum(kUiTouchLabelLine, ui_kit_text_height(measure, c.label, kUiKitTextBody, text_width));
            r.label = {left + pad, top + kUiTouchRowPadding, left + pad + text_width, top + kUiTouchRowPadding + label};
            y = r.label.bottom;
            if (c.description.bytes) {
                const float height = ui_kit_text_height(measure, c.description, kUiKitTextLabel, text_width);
                r.description = {left + pad, y + 2, left + pad + text_width, y + 2 + height};
                y = r.description.bottom;
            }
            y += kUiTouchRowPadding;
        }
        r.control = {left, y, left + width, y + static_cast<float>(c.choices.count) * kUiTouchRowHeight};
        r.height = r.control.bottom - top;
        r.row = {left, top, left + width, r.control.bottom};
        return r;
    }
#endif
    if (c.kind == UiSettingsControlKind::disclosure) {
        const bool plain = (look.more & ui_settings_more_plain) != 0;
        const float inset = m.card_inset, gap = m.lead_gap;
        const float right = left + width - inset, inner_left = left + inset;
        const float tag = c.detail.bytes ? ui_chip_width(ui_kit_text_width(measure, c.detail, kUiKitTextSmall)) : 0;
        const float meta = c.description.bytes ? ui_kit_text_width(measure, c.description, kUiKitTextSmall) : 0;
        const float lead = plain ? 0 : kDisclosureChevron + gap;
        const float text_right = right - (tag > 0 ? tag + gap : 0) - (meta > 0 ? meta + gap : 0);
        const float label_width = maximum(1.f, text_right - inner_left - lead);
        const u32 style_word = plain ? kUiKitTextLabel : kUiKitTextBodyBold;
        const float line = ui_kit_line_height(style_word);
        const float label_height =
            plain ? minimum(ui_kit_text_height(measure, c.label, style_word, label_width), line * 2) : kUiSettingsLabelLine;
        r.height = maximum(kDisclosureMinimum, label_height + m.row_padding * 2);
        r.row = {left, top, left + width, top + r.height};
        const float middle = top + r.height * .5f;
        if (!plain)
            r.lead = {inner_left, middle - kDisclosureChevron * .5f, inner_left + kDisclosureChevron,
                      middle + kDisclosureChevron * .5f};
        r.label = {inner_left + lead, middle - label_height * .5f, maximum(inner_left + lead + 1, text_right),
                   middle + label_height * .5f};
        if (tag > 0)
            r.tag = {right - tag, middle - kUiKitChipHeight * .5f, right, middle + kUiKitChipHeight * .5f};
        if (meta > 0) {
            const float end = tag > 0 ? r.tag.left - gap : right;
            r.description = {end - meta, middle - 9, end, middle + 9};
        }
        return r;
    }
    if (c.kind == UiSettingsControlKind::markdown) {
        const float inset = m.card_inset, pad = m.row_padding;
        const float text_width = maximum(1.f, width - inset * 2);
        auto* block = markdown_block(content, index, context);
        const float full = block ? ui_markdown_height(block, text_width, measure) : 0;
        const bool clipped = !c.checked && c.detail.bytes && full > kMarkdownClip;
        const float shown = clipped ? kMarkdownClip : full;
        r.body = {left + inset, top + pad, left + inset + text_width, top + pad + shown};
        if (clipped) {
            const float link_width = ui_kit_text_width(measure, c.detail, kUiKitTextLabelBold);
            r.control = {left + inset, r.body.bottom + 8, left + inset + link_width, r.body.bottom + 8 + kPlainLine};
        }
        r.height = pad * 2 + shown + (clipped ? 8 + kPlainLine : 0);
        r.row = {left, top, left + width, top + r.height};
        return r;
    }
#if defined(MAICORD_TOUCH_SHELL)
    if (context.touch && c.kind == UiSettingsControlKind::footnote) {
        // A touch page's helper text, 8 under its card, as wide as it; the next card follows kUiTouchCardGap below.
        // Its link (the invite page's "Edit invite link.") follows the text a space after it on its line when both
        // fit, else starts the next line.
        const float text_height = maximum(kUiTouchSubLabelLine, ui_kit_text_height(measure, c.label, kUiKitTextLabel, width));
        r.label = {left, top + kUiTouchGroupGap, left + width, top + kUiTouchGroupGap + text_height};
        float bottom = r.label.bottom;
        if (c.action_label.bytes) {
            constexpr float space = 4;
            const float link = ui_kit_text_width(measure, c.action_label, kUiKitTextLabel),
                        line = ui_kit_text_width(measure, c.label, kUiKitTextLabel);
            const bool beside = line + space + link <= width;
            const float x = beside ? left + line + space : left, y = beside ? r.label.top : r.label.bottom;
            r.control = {x, y, x + link, y + kUiTouchSubLabelLine};
            bottom = maximum(bottom, r.control.bottom);
        }
        r.height = bottom - top + kUiTouchCardGap;
        r.row = {left, top, left + width, top + r.height};
        return r;
    }
#endif
    if (c.kind == UiSettingsControlKind::footnote) {
        const float icon = 16, text_left = left + 4 + icon + 8;
        const float link_width = c.action_label.bytes ? ui_kit_text_width(measure, c.action_label, kUiKitTextSmall) : 0;
        const float text_width = maximum(1.f, left + width - text_left - (link_width > 0 ? link_width + 12 : 0));
        const float text_height = maximum(kUiSettingsDescriptionLine, ui_kit_text_height(measure, c.label, kUiKitTextSmall, text_width));
        r.lead = {left + 4, top + kFootnoteGap + 1, left + 4 + icon, top + kFootnoteGap + 1 + icon};
        r.label = {text_left, top + kFootnoteGap, text_left + text_width, top + kFootnoteGap + text_height};
        if (link_width > 0)
            r.control = {left + width - link_width, top + kFootnoteGap, left + width, top + kFootnoteGap + kUiSettingsDescriptionLine};
        r.height = kFootnoteGap + text_height;
        r.row = {left, top, left + width, top + r.height};
        return r;
    }
    if (!kUiTouchShell && c.kind == UiSettingsControlKind::preview && content.preview) {
        // Accessibility's preview, as the official card: its title, then a card (24 DIP of padding) of two messages
        // beside a column, 8 DIP apart. Each message is its own group (cozy: a 40 DIP avatar, the name and time
        // over the text; compact: a time column, then the name and the text on one line), the first with its
        // reactions. The column right-aligns three status avatars (32 DIP, 6 apart) over the example button, 20
        // apart. The sample is chat text: its lines, time column and reaction pills follow the chat size, the rest
        // of the card keeps the interface's.
        const auto& s = *content.preview;
        const float em = s.text_size > 0 ? s.text_size : 16.f, scale = em / 16.f;
        const float line = em * 1.375f, button = ui_kit_text_width(measure, c.action_label, kUiKitTextLabelBold) + 32;
        const bool cozy = !s.compact;
        r.label = {left, top, left + width, top + kUiSettingsLabelLine};
        const float card_top = r.label.bottom + 8, inner = left + 1 + kPreviewPadding;
        const float edge = left + width - 1 - kPreviewPadding - 8, y0 = card_top + 1 + kPreviewPadding;
        const float text_left = cozy ? inner + 56 : inner + 60 * scale;
#if defined(MAICORD_TOUCH_SHELL)
        // On a touch page the example button goes under the messages, so their lines keep the width up to the
        // status column.
        const float text_right = maximum(text_left + 1, edge - (context.touch ? kPreviewStatusAvatar
                                                                              : maximum(kPreviewStatusAvatar, button)) -
                                                            8);
#else
        const float text_right = maximum(text_left + 1, edge - maximum(kPreviewStatusAvatar, button) - 8);
#endif
        r.icon = {edge - kPreviewStatusAvatar, y0, edge, y0 + 2 * kPreviewStatusPitch + kPreviewStatusAvatar};
        r.control = {edge - button, r.icon.bottom + 20, edge, r.icon.bottom + 20 + m.button_small};
        float y = y0;
        // A message: 2 DIP of padding, its header line (cozy), its text line.
        const auto message = [&](UiRect* text) noexcept {
            y += 2 + (cozy ? line : 0.f);
            *text = {text_left, y, text_right, y + line};
            y += line;
        };
        message(&r.description);
        if (cozy) {
            r.tag = {text_left, r.description.top - line, text_right, r.description.top};
            r.lead = {inner, r.tag.top + 2, inner + kPreviewAvatar, r.tag.top + 2 + kPreviewAvatar};
        } else {
            r.tag = {inner, r.description.top, text_left - 8, r.description.bottom};
        }
        if (s.reactions) {
            r.chips = {text_left, y + 4, text_right, y + 4 + kPreviewReaction};
            y = r.chips.bottom + 2;
        }
        // The group's padding and min-height (44 cozy), then the gap before the next group.
        y = maximum(y + 2, y0 + (cozy ? 44.f : 0.f)) + s.group_gap;
        message(&r.value);
#if defined(MAICORD_TOUCH_SHELL)
        if (context.touch) r.control = {text_left, y + 12, text_left + button, y + 12 + m.button_small};
#endif
        r.body = {left, card_top, left + width, maximum(y + 2, r.control.bottom) + kPreviewPadding + 1};
        r.height = r.body.bottom - top;
        r.row = {left, top, left + width, top + r.height};
        return r;
    }
    if ((look.more & ui_settings_more_cell) &&
        (c.kind == UiSettingsControlKind::edit || c.kind == UiSettingsControlKind::action)) {
        // A grid cell: the run's last cell carries the section's trailing space; a run right under a field (the game
        // search) starts lead_gap below it.
        const float trailing = section_trailing(content, index);
        const auto place = cell_place(content, index);
        const float above = place.line_first == place.run_first && place.run_first &&
                                    editor_kind(content.controls[place.run_first - 1].kind)
                                ? m.lead_gap
                                : 0.f;
        const float start = top + above;
        if (c.kind == UiSettingsControlKind::edit) {
            // A trait: the field with its emoji button at the start and the clear button at the end.
            const float height = maximum(m.control_height, style.single_height);
            r.control = {left, start, left + width, start + height};
            r.lead = cell_lead_button(t, r.control);
            if (c.action_label.bytes) r.value = cell_clear_button(t, r.control);
            r.height = above + height + trailing;
        } else {
            // A game tile: a 3:4 cover, its check at the top end, the name under it.
            const float cover = width * 4.f / 3.f;
            r.lead = {left, start, left + width, start + cover};
            const float check = m.chip_height, inset = m.chip_gap * 1.5f;
            r.icon = {r.lead.right - inset - check, r.lead.top + inset, r.lead.right - inset, r.lead.top + inset + check};
            r.label = {left, r.lead.bottom + m.label_gap * 2, left + width,
                       r.lead.bottom + m.label_gap * 2 + kUiSettingsDescriptionLine};
            r.control = {left, start, left + width, r.label.bottom};
            r.height = r.label.bottom - top + trailing;
        }
        r.row = {left, top, left + width, top + r.height};
        return r;
    }
    if (const auto* item = list_item(content, index)) {
        if (item->style == UiSettingsListStyle::card) {
            const float pad = m.notice_padding, inset = m.row_padding * .5f;
            const float text_left = left + pad + m.avatar_size + m.lead_gap;
            const float text_width = maximum(1.f, left + width - pad - m.list_icon - m.control_gap - text_left);
            const float text_height = text_block(m, c.label, c.description, text_width, measure);
            const float inner = maximum(m.avatar_size, text_height);
            r.height = inset * 2 + pad * 2 + inner;
            r.row = {left, top, left + width, top + r.height};
            const float text_top = top + inset + pad + (inner - text_height) * .5f;
            r.label = {text_left, text_top, text_left + text_width, text_top + kUiSettingsLabelLine};
            if (c.description.bytes)
                r.description = {text_left, r.label.bottom + m.label_gap, text_left + text_width,
                                 text_top + text_height};
            return r;
        }
        const float pad = m.row_padding * .5f, inner = maximum(kUiSettingsLabelLine, m.list_action);
        r.height = pad * 2 + inner;
        r.row = {left, top, left + width, top + r.height};
        const auto parts = list_parts(t, content, index, r.row);
        const float text_left = parts.lock.right + m.lead_gap;
        const float label_top = top + pad + (inner - kUiSettingsLabelLine) * .5f;
        r.lead = {parts.content.left, top + pad, text_left, top + pad + inner};
        r.label = {text_left, label_top, maximum(text_left, parts.column.left - m.control_gap),
                   label_top + kUiSettingsLabelLine};
        r.value = parts.column;
        return r;
    }
    const bool card = (card_edges(content, index, context) & card_member) != 0;
    const bool compact = (look.flags & ui_settings_presentation_compact) != 0;
    const float pad = compact ? m.row_padding * .5f : m.row_padding;
    // Sections start at their title and end with the divider spacing.
    const float pad_top = content.sectioned ? 0.f : pad;
    const float pad_bottom = content.sectioned ? section_trailing(content, index) : pad;
    const float row_left = left, row_width = width;
    // Rows of a card keep the card's side padding; compact list rows inset inside the hover and selection fill.
    if (card) left += m.card_inset, width = maximum(1.f, width - m.card_inset * 2);
    else if (compact) left += m.lead_gap, width = maximum(1.f, width - m.lead_gap * 2);
    const bool tristate = c.kind == UiSettingsControlKind::segments && (look.flags & ui_settings_presentation_tristate);
    const bool marked = (look.flags & ui_settings_presentation_marks) && c.choices.count <= 32; // marks()
    const bool trailing_slider = card && c.kind == UiSettingsControlKind::slider && !marked
#if defined(MAICORD_TOUCH_SHELL)
                                 // On a touch page the track runs the card's width under its label and value.
                                 && !context.touch
#endif
        ;
    float control_width = 0, control_height = 0;
    if (c.kind == UiSettingsControlKind::toggle)
        control_width = m.switch_width, control_height = m.switch_height;
    else if (c.kind == UiSettingsControlKind::action && c.action_label.bytes)
        control_width = ui_settings_button_width(t, UiSettingsButtonSize::compact,
                                                 ui_kit_text_width(measure, c.action_label, kUiKitTextLabelBold)),
        control_height = m.button_small;
    else if (c.kind == UiSettingsControlKind::segments && tristate)
        control_width = ui_tristate_width(t), control_height = m.segment_size;
    else if (c.kind == UiSettingsControlKind::segments)
        control_width = segmented_width(t, c, measure), control_height = m.control_height;
    else if (card && c.kind == UiSettingsControlKind::choice)
        control_width = dropdown_width(t, c, width, measure), control_height = m.control_height;
    else if (trailing_slider)
        control_width = m.slider_width + 8 + m.value_width, control_height = ui_slider_height(t, false);
    // A segmented track wider than 60% of its row goes under the text instead of beside it.
    const bool side = (side_control(c.kind) || trailing_slider || (card && c.kind == UiSettingsControlKind::choice)) &&
                      !(c.kind == UiSettingsControlKind::segments && !tristate && !ui_segmented_fits(control_width, width))
#if defined(MAICORD_TOUCH_SHELL)
                      // On a touch page only a switch, a tri-state and a button that leaves the text most of the
                      // width stand beside the text: the rest go under it, so the text keeps the card's width.
                      && (!context.touch || c.kind == UiSettingsControlKind::toggle || tristate ||
                          (c.kind == UiSettingsControlKind::action && control_width <= width * .45f))
#endif
        ;
#if defined(MAICORD_TOUCH_SHELL)
    const float lead = lead_width(t, c, look.flags) +
                       (c.kind == UiSettingsControlKind::action && (look.flags & ui_settings_presentation_avatar)
                            ? row_avatar_size(m, content, index) - m.avatar_size
                            : 0.f);
#else
    const float lead = lead_width(t, c, look.flags);
#endif
    const float text_left = left + lead;
    const float text_width = side ? maximum(1.f, width - lead - control_width - m.control_gap) : width;
    float text_height = text_block(m, c.label, c.description, text_width, measure);
    const float content_top = top + pad_top;
    r.label = {text_left, content_top, text_left + text_width, content_top + kUiSettingsLabelLine};
    if (c.kind == UiSettingsControlKind::slider && !marked && !trailing_slider) {
        const float value = minimum(slider_value_width(c), text_width * .5f);
        r.value = {r.label.right - value, r.label.top, r.label.right, r.label.bottom};
        r.label.right = maximum(r.label.left, r.value.left - m.control_gap);
    }
#if defined(MAICORD_TOUCH_SHELL)
    if (context.touch && c.label.bytes) {
        // A touch page's label wraps in its width instead of ending in an ellipsis; the text block grows by the
        // lines it adds.
        const float extra = ui_kit_text_height(measure, c.label, kUiKitTextBody, ui_rect_width(r.label)) -
                            ui_kit_line_height(kUiKitTextBody);
        if (extra > 0) r.label.bottom += extra, text_height += extra;
    }
#endif
    if (c.description.bytes) {
        const float desc_top = c.label.bytes ? r.label.bottom + m.label_gap : content_top;
        r.description = {text_left, desc_top, text_left + text_width, content_top + text_height};
    }
    // chips() and an action row's meter (a progress bar, thousandths): list rows returned above.
    if (c.kind == UiSettingsControlKind::action && c.choices.data && c.choices.count && c.choices.count <= 16) {
        const float height = ui_admin_chips_height(
            t, ui_admin_chip_rows(t, c.choices, (look.flags & ui_settings_presentation_accent) != 0, text_width));
        r.chips = {text_left, content_top + text_height + 8, text_left + text_width,
                   content_top + text_height + 8 + height};
        text_height += 8 + height;
    }
    if (c.kind == UiSettingsControlKind::action && content.meters && content.meters[index] != kUiSettingsNoMeter) {
        const float bar_top = content_top + text_height + m.field_gap;
        r.value = {text_left, bar_top, text_left + text_width, bar_top + m.slider_bar};
        text_height += m.field_gap + m.slider_bar;
    }
    const bool avatar = c.kind == UiSettingsControlKind::action &&
                        (look.flags & ui_settings_presentation_avatar);
    const bool decorated = avatar || ui_rect_has_area(r.chips);
    float inner = text_height;
    if (side) {
#if defined(MAICORD_TOUCH_SHELL)
        inner = maximum(maximum(text_height, control_height), avatar ? row_avatar_size(m, content, index) : 0.f);
#else
        inner = maximum(maximum(text_height, control_height), avatar ? m.avatar_size : 0.f);
#endif
        // Cards centre the trailing control on the text block; elsewhere it sits on the first line.
        const float control_top =
            !card && c.description.bytes && !decorated ? content_top + (kUiSettingsLabelLine - control_height) * .5f
                                                       : content_top + (inner - control_height) * .5f;
        const float top_edge = maximum(content_top - 2, control_top);
        r.control = {left + width - control_width, top_edge, left + width, top_edge + control_height};
        if (trailing_slider) {
            r.value = {left + width - m.value_width, top_edge, left + width, top_edge + control_height};
            r.control.right = r.value.left - 8;
        }
        if (card ? inner > text_height : (!c.description.bytes || (decorated && inner > text_height))) {
            const float shift = (inner - text_height) * .5f;
            r.label.top += shift, r.label.bottom += shift;
            if (c.description.bytes) r.description.top += shift, r.description.bottom += shift;
            if (ui_rect_has_area(r.chips)) r.chips.top += shift, r.chips.bottom += shift;
        }
    } else {
        float height = maximum(m.control_height, style.single_height);
        if (c.kind == UiSettingsControlKind::multiline) height = multiline_height(style, c, width);
        else if (c.kind == UiSettingsControlKind::radio) height = ui_radio_group_height(t, c.choices.count);
        else if (c.kind == UiSettingsControlKind::slider) height = ui_slider_height(t, marked);
        else if (c.kind == UiSettingsControlKind::palette)
            height = swatch_rows_height(t, c.choices.count, width);
        else if (c.kind == UiSettingsControlKind::swatches)
            height = look.more & ui_settings_more_banner_tiles ? banner_tiles_height(t, c.choices.count, width)
                     : look.more & ui_settings_more_glyphs     ? glyph_tiles_height(t, c.choices.count, width)
                                                               : ui_color_grid_height(t, c.choices.count, width - 8);
        else if (c.kind == UiSettingsControlKind::buttons) height = m.button_small;
        else if (c.kind == UiSettingsControlKind::colors)
#if defined(MAICORD_TOUCH_SHELL)
            height = touch_colors_bare(c, context.touch)
                         ? kColorSwatchHeight
                         : kColorSwatchHeight + kColorCaption +
                               (color_row(t, c, width, measure).button_below ? kColorButtonGap + m.button_small : 0);
#else
            height = kColorSwatchHeight + kColorCaption +
                     (color_row(t, c, width, measure).button_below ? kColorButtonGap + m.button_small : 0);
#endif
        else if (c.kind == UiSettingsControlKind::segments && !tristate) height = control_height;
        const float control_top = content_top + text_height + (text_height > 0 ? m.field_gap : 0);
        const float control_right = c.kind == UiSettingsControlKind::choice ? left + minimum(width, 360.f)
                                    : c.kind == UiSettingsControlKind::segments ? left + minimum(width, control_width)
                                                                                : left + width;
        r.control = {left, control_top, control_right, control_top + height};
        if (c.kind == UiSettingsControlKind::edit && c.action_label.bytes) {
            // The button beside the field (a list search's create button).
            const float button = ui_settings_button_width(t, UiSettingsButtonSize::compact,
                                                          ui_kit_text_width(measure, c.action_label, kUiKitTextLabelBold));
            const float middle = (r.control.top + r.control.bottom) * .5f;
            r.value = {r.control.right - button, middle - m.button_small * .5f, r.control.right,
                       middle + m.button_small * .5f};
            r.control.right = maximum(r.control.left + 1, r.value.left - m.control_gap);
        }
        if (c.kind == UiSettingsControlKind::slider && marked) {
            const float inset = slider_mark_inset(t, c);
            r.control.left += inset, r.control.right -= inset;
            r.control.top += 4, r.control.bottom += 4, height += 4;
        }
#if defined(MAICORD_TOUCH_SHELL)
        if (context.touch && c.kind == UiSettingsControlKind::slider) {
            // A touch slider's − and + at the track's ends step its value (ui_settings_scene_slider_step).
            const float middle = (r.control.top + r.control.bottom) * .5f, half = kTouchSliderStep * .5f;
            r.icon = {left, middle - half, left + kTouchSliderStep, middle + half};
            r.tag = {left + width - kTouchSliderStep, middle - half, left + width, middle + half};
            r.control.left = maximum(r.control.left, r.icon.right + 8);
            r.control.right = minimum(r.control.right, r.tag.left - 8);
        } else if (context.touch && c.kind == UiSettingsControlKind::action)
            r.control.right = left + minimum(width, control_width);
#endif
        inner = text_height + (text_height > 0 ? m.field_gap : 0) + height;
    }
    r.lead = {left, content_top, text_left, content_top + inner};
    r.height = pad_top + pad_bottom + inner;
    // A card's rows are at least row_min_height tall, their content centred.
    if (card && r.height < m.row_min_height) {
        shift_rows(&r, (m.row_min_height - r.height) * .5f);
        r.height = m.row_min_height;
    }
    if (c.kind == UiSettingsControlKind::action && (look.more & ui_settings_more_name_tag) && c.detail.bytes) {
        // The server tag chip right after the name, as the author line draws it (ui_badge_compact_layout).
        const float name = minimum(ui_kit_text_width(measure, c.label, kUiKitTextBodyBold), ui_rect_width(r.label));
        const float chip = kUiBadgeCompactPadding * 2 + kUiBadgeCompactIcon + kUiBadgeCompactIconGap +
                           ui_kit_text_width(measure, c.detail, kUiKitTextSmallBold);
        const float chip_left = r.label.left + name + m.chip_gap, middle = (r.label.top + r.label.bottom) * .5f;
        r.tag = {chip_left, middle - kUiBadgeCompactHeight * .5f, chip_left + chip, middle + kUiBadgeCompactHeight * .5f};
    }
    r.row = {row_left, top, row_left + row_width, top + r.height};
    return r;
}

namespace {
bool page_registered(const UiSettingsScene& scene, UiPageKey key) noexcept {
    for (u32 i = 0; i < scene.registry->count; ++i)
        if (ui_page_key_equal(scene.registry->storage[i].key, key)) return true;
    return false;
}
// Flat sidebar rows: the bound entries, or a header plus every registered page when nothing is bound. Pinned
// entries are the trailing ones.
#if defined(MAICORD_TOUCH_SHELL)
void visit_nav_rows(const UiSettingsScene& scene, UiVisitRef<const NavRow&> visit) noexcept {
#else
void visit_nav(const UiSettingsScene& scene, UiVisitRef<const NavRow&> visit) noexcept {
#endif
    if (scene.presentation == UiSettingsPresentation::dialog) return;
    if (!scene.navigation.count) {
        if (!visit(NavRow{UiSettingsNavKind::header, false, false, UiIcon::count, utf8_literal("Settings"), {}, 0}))
            return;
        for (u32 i = 0; i < scene.registry->count; ++i) {
            const auto& page = scene.registry->storage[i];
            if (!visit(NavRow{UiSettingsNavKind::page, false, false, UiIcon::count, page.label,
                              {UiSettingsTargetKind::page, page.key, 0}, 0}))
                return;
        }
        return;
    }
    for (u32 i = 0; i < scene.navigation.count; ++i) {
        const auto& e = scene.navigation[i];
        NavRow row{e.kind, e.destructive, e.pinned, e.icon, e.label, {}, e.badge};
#if defined(MAICORD_TOUCH_SHELL)
        row.value = e.value;
#endif
        if (e.kind == UiSettingsNavKind::page) {
            if (!page_registered(scene, e.page)) continue;
            row.target = {UiSettingsTargetKind::page, e.page, 0};
            row.subpage = e.subpage;
        } else if (e.kind == UiSettingsNavKind::action
#if defined(MAICORD_TOUCH_SHELL)
                   || e.kind == UiSettingsNavKind::banner
#endif
        )
            row.target = {UiSettingsTargetKind::action, {}, e.action};
        if (!visit(row)) return;
    }
}
#if defined(MAICORD_TOUCH_SHELL)
// On the touch shell's list the pages and actions sit in cards: a header, a separator, a pinned row after an unpinned
// one or a destructive row after another starts a new card.
bool card_break(const NavRow& a, const NavRow& b) noexcept {
    const auto row = [](const NavRow& r) noexcept {
        return r.kind == UiSettingsNavKind::page || r.kind == UiSettingsNavKind::action;
    };
    return !row(a) || !row(b) || a.pinned != b.pinned || a.destructive != b.destructive;
}
// The sidebar rows; on the touch shell's list each with its card edges and the gap above it: a card or a group title
// kUiTouchCardGap below the one before, the first 8 below the search field (whose own padding makes 24).
void visit_nav(const UiSettingsScene& scene, UiVisitRef<const NavRow&> visit) noexcept {
    if (stacked(scene)) {
        // Each row goes out once the next is known: whether its card ends at it.
        NavRow held{};
        bool holding = false, going = true;
        visit_nav_rows(scene, [&](const NavRow& row) noexcept {
            NavRow next = row;
            const bool header = holding && held.kind == UiSettingsNavKind::header;
            next.card_first = !holding || card_break(held, row);
            next.above = !next.card_first || header ? 0.f : holding ? kUiTouchCardGap : 8.f;
            if (holding) {
                held.card_last = next.card_first;
                going = visit(held);
            }
            held = next;
            holding = true;
            return going;
        });
        if (going && holding) {
            held.card_last = true;
            visit(held);
        }
        return;
    }
    visit_nav_rows(scene, visit);
}
// Whether the sidebar keeps pinned rows in its foot: a modal's does, the touch shell's list ends with them in cards.
__forceinline bool pins(const UiSettingsScene& scene) noexcept {
    return scene.presentation == UiSettingsPresentation::modal && !stacked(scene);
}
#endif
// Pinned rows, which a modal sidebar keeps in its foot: the bound entries visit_nav keeps that pin. Only pinned
// entries need the registry lookup.
__forceinline u32 pinned_count(const UiSettingsScene& scene) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    if (!pins(scene))
#else
    if (scene.presentation != UiSettingsPresentation::modal)
#endif
        return 0;
    u32 count = 0;
    for (u32 i = 0; i < scene.navigation.count; ++i) {
        const auto& e = scene.navigation[i];
        count += e.pinned && (e.kind != UiSettingsNavKind::page || page_registered(scene, e.page));
    }
    return count;
}
} // namespace
bool nav_selected(const UiSettingsScene& scene, const NavRow& row) noexcept {
    return row.kind == UiSettingsNavKind::page &&
           (ui_page_key_equal(row.target.page, scene.selected_page) ||
            (row.subpage.owner_id && ui_page_key_equal(row.subpage, scene.selected_page)));
}
void visit_nav_widgets(const UiSettingsScene& scene, UiVisitRef<const NavWidget&> visit) noexcept {
    // Build adds one widget for each row in visit order, so the rows and their widget slots go forward together.
    u32 index = 0, slot = 0;
    visit_nav(scene, [&](const NavRow& row) noexcept {
        const u32 at = index++;
        while (slot < scene.widgets.count &&
               (entries(scene)[slot].role != EntryRole::nav || entries(scene)[slot].source_index < at))
            ++slot;
        if (slot == scene.widgets.count) return false;
        if (entries(scene)[slot].source_index != at) return true;
        NavWidget widget{{static_cast<u16>(slot++), scene.widgets.generation}, nullptr, row};
        // Only a modal has a foot to pin rows to.
#if defined(MAICORD_TOUCH_SHELL)
        widget.row.pinned = row.pinned && pins(scene);
#else
        widget.row.pinned = row.pinned && scene.presentation == UiSettingsPresentation::modal;
#endif
        widget.node = ui_widget_manager_layout_node(scene.widgets, widget.handle);
        return !widget.node || !ui_rect_has_area(ui_rect_overlap(widget.node->rectangle, widget.node->clip_rectangle)) ||
               visit(widget);
    });
}
namespace {
// Group headers: 12 bold caps, 4 DIP above the first, 14 above the rest.
float nav_height(const UiSettingsMetrics& m, UiSettingsNavKind kind, u32 index) noexcept {
    return kind == UiSettingsNavKind::header      ? m.nav_header_height + (index ? kNavGroupAbove : kNavGroupBelow)
           : kind == UiSettingsNavKind::separator ? 1 + m.separator_margin * 2
                                                  : m.nav_item_height + m.nav_item_gap;
}
#if defined(MAICORD_TOUCH_SHELL)
// A row's height; on the touch shell's list a group title line and a row take the gap above them (NavRow::above).
__forceinline float nav_height(const UiSettingsScene& scene, const UiSettingsMetrics& m, const NavRow& row,
                               u32 index) noexcept {
    if (stacked(scene))
        return row.above + (row.kind == UiSettingsNavKind::header      ? m.nav_header_height
                            : row.kind == UiSettingsNavKind::separator ? 0.f
                            : row.kind == UiSettingsNavKind::banner    ? kTouchBannerHeight
                                                                       : m.nav_item_height);
    return nav_height(m, row.kind, index);
}
#endif
} // namespace
float nav_extent(const UiSettingsScene& scene, const UiSettingsMetrics& m, u32* rows) noexcept {
    float extent = 0;
    u32 index = 0;
    visit_nav(scene, [&](const NavRow& row) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
        if (!(row.pinned && pins(scene))) extent += nav_height(scene, m, row, index);
#else
        if (!(row.pinned && scene.presentation == UiSettingsPresentation::modal))
            extent += nav_height(m, row.kind, index);
#endif
        ++index;
        return true;
    });
    if (rows) *rows = index;
    return extent;
}
float scroll_extent(const UiSettingsScene& scene, bool sidebar, const UiSettingsMetrics& m) noexcept {
    return sidebar ? nav_extent(scene, m) : content_extent(scene, m);
}

// Dialog footer band: buttons between the shared notice padding.
float dialog_footer_height(const UiSettingsMetrics& m) noexcept {
    return m.button_small + m.notice_padding * 2 + 8;
}
namespace {
// The subtitle's text height: one or two lines at 13/18, at most 560 wide in the modal.
__forceinline float description_text_height(const UiSettingsScene& scene) noexcept {
    if (!scene.content.description.bytes || scene.content.host) return 0;
    const bool modal = scene.presentation == UiSettingsPresentation::modal;
    const float width = modal ? minimum(ui_rect_width(scene.layout.column), kSubtitleWidth) : ui_rect_width(scene.layout.column);
    const float height = ui_kit_text_height(scene.measure, scene.content.description, kUiKitTextSmall, width);
    return modal ? minimum(height, kUiSettingsDescriptionLine * 2) : height;
}
} // namespace
Frame frame(const UiSettingsScene& scene, const UiSettingsMetrics& m) noexcept {
    const auto& l = scene.layout;
    Frame f{};
    const bool modal = scene.presentation == UiSettingsPresentation::modal;
    const u32 pinned = pinned_count(scene);
    float nav_top = l.sidebar.top + m.sidebar_top + (modal ? m.search_height + m.sidebar_padding : 0);
    const float inset = modal ? m.sidebar_padding : 0;
    f.nav = {l.sidebar.left + inset, nav_top, l.sidebar.right - inset, l.sidebar.bottom - m.sidebar_top};
    if (!modal) {
        // Layer sidebars right-align a fixed column inside a growing region.
        f.nav.left = maximum(l.sidebar.left + 8, l.sidebar.right - m.sidebar_width + 8);
        f.nav.right = l.sidebar.right - 8;
        f.nav.top = l.sidebar.top + 56;
        f.nav.bottom = l.sidebar.bottom - 24;
    }
#if defined(MAICORD_TOUCH_SHELL)
    // The touch shell's list page (Server Settings): its sections fill the page under the header, as Settings' do.
    if (!modal && stacked(scene))
        f.nav = {l.sidebar.left + m.sidebar_padding, l.sidebar.top + m.sidebar_top, l.sidebar.right - m.sidebar_padding,
                 l.sidebar.bottom - m.sidebar_top};
#endif
    // The note's lines (12/16 under an 8 DIP gap), a modal sidebar's last.
    u32 note_lines = 0;
    if (modal && scene.navigation_note.bytes) {
        note_lines = 1;
        for (u32 i = 0; i < scene.navigation_note.bytes; ++i)
            note_lines += scene.navigation_note.data[i] == '\n';
        note_lines = minimum(note_lines, kUiSettingsNavigationNoteLines);
    }
    if (pinned || note_lines) {
        // The foot: a hairline, then the pinned rows and the note; the scrolling list ends where it starts.
        const float note = note_lines ? 8.f + static_cast<float>(note_lines) * kNavNoteLine : 0.f;
        const float foot = kNavFootRule + static_cast<float>(pinned) * (m.nav_item_height + m.nav_item_gap) + note;
        f.nav_foot = {f.nav.left, maximum(f.nav.top, f.nav.bottom - foot), f.nav.right, f.nav.bottom};
        f.nav_rule = {f.nav_foot.left, f.nav_foot.top, f.nav_foot.right, f.nav_foot.top + 1};
        if (note_lines)
            f.nav_note = {f.nav_foot.left + m.nav_item_padding, maximum(f.nav_foot.top, f.nav_foot.bottom - note + 8),
                          f.nav_foot.right - m.nav_item_padding, f.nav_foot.bottom};
        f.nav.bottom = f.nav_foot.top;
    }
    const bool dialog = scene.presentation == UiSettingsPresentation::dialog;
    if (dialog) f.nav = {l.modal.left, l.modal.top, l.modal.left, l.modal.top};
    const bool host = scene.content.host;
    const float line = modal ? kTitleLine : kTitleLineCompact;
    // A host page draws its own header: the column starts at the top of the panel's padding.
    f.title = {l.column.left, l.column.top, l.column.right, l.column.top + (host ? 0.f : line)};
    if (dialog) f.title.right = maximum(f.title.left + 1, minimum(f.title.right, l.close.left - 8));
    const float description = description_text_height(scene);
    const float description_gap = modal ? kSubtitleGap : 4;
    f.description = {l.column.left, f.title.bottom + (description ? description_gap : 0),
                     modal ? minimum(l.column.right, l.column.left + kSubtitleWidth) : l.column.right,
                     f.title.bottom + (description ? description_gap : 0) + description};
#if defined(MAICORD_TOUCH_SHELL)
    if (stacked(scene)) {
        // The touch shell's page: its title in the header band after the back button, no description; a query's
        // results start at the column's top. A page that is not one of Settings' own (a dialog, a channel's or a
        // server's settings) centres its title, and its footer's save button stands at the band's end.
        const bool own = scene.presentation == UiSettingsPresentation::modal;
        // A hero page's save is a button at the page's bottom instead (below).
        const float save = scene.footer.visible && !touch_hero(scene)
                               ? button_label_width(scene.measure, touch_save_label(scene)) + 2 * kUiTouchRowPadding
                               : 0.f;
        if (save > 0) f.footer = {l.panel.right - 4 - save, l.close.top, l.panel.right - 4, l.close.bottom};
        const float side = maximum(l.close.right - l.panel.left + 8, save + 8);
        f.title = scene.search.view.text.bytes ? UiRect{l.column.left, l.column.top, l.column.right, l.column.top}
                  : own ? UiRect{l.close.right + 8, l.close.top,
                                 maximum(l.close.right + 9, l.panel.right - 16 - save), l.close.bottom}
                        : UiRect{l.panel.left + side, l.close.top, maximum(l.panel.left + side + 1, l.panel.right - side),
                                 l.close.bottom};
        f.description = {l.column.left, l.column.top, l.column.right, l.column.top};
        f.body = {l.column.left, l.column.top, l.panel.right - kUiSettingsBodyEdgeInset,
                  maximum(l.column.top + 1, l.panel.bottom)};
        f.rule = {l.panel.left, l.column.top - 1, l.panel.right, l.column.top};
        if (scene.footer.visible && touch_hero(scene)) {
            // The hero page's buttons across the column at its bottom, the body above them.
            const float bottom = l.panel.bottom - kUiTouchCardMargin;
            f.footer = {l.column.left, bottom - touch_hero_footer_height(scene), l.column.right, bottom};
            f.body.bottom = maximum(f.body.top + 1, f.footer.top - kTouchHeroButtonGap);
        }
        return f;
    }
#endif
    const float body_top = host ? f.title.bottom : (description ? f.description.bottom : f.title.bottom) + m.title_gap;
    const float footer_height = m.button_small + m.notice_padding * 2, footer_gap = m.notice_padding;
    if (dialog) {
        // A full-width band closes the dialog; the body scrolls above it.
        const float band = scene.footer.visible ? dialog_footer_height(m) : 0;
        f.body = {l.column.left, body_top, l.panel.right - kUiSettingsBodyEdgeInset,
                  maximum(body_top + 1, l.panel.bottom - band)};
        if (scene.footer.visible) f.footer = {l.modal.left, f.body.bottom, l.modal.right, l.modal.bottom};
        return f;
    }
    const float footer = scene.footer.visible ? footer_height + footer_gap * 2 : 0;
    f.body = {l.column.left, body_top, l.panel.right - kUiSettingsBodyEdgeInset,
              maximum(body_top + 1, l.panel.bottom - footer)};
    f.rule = {l.panel.left, body_top - 1, l.panel.right, body_top};
    if (scene.footer.visible)
        f.footer = {l.column.left, f.body.bottom + footer_gap, l.column.right, f.body.bottom + footer_gap + footer_height};
    return f;
}
float body_width(const UiSettingsScene& scene) noexcept {
    return maximum(1.f, ui_rect_width(scene.layout.column));
}
AsideLayout aside_layout(const UiSettingsPageContent& c, float full) noexcept {
    AsideLayout a{};
    if (!(c.aside_width > 0) || !(c.aside_height > 0) || c.aside_row > c.controls.count) return a;
    a.active = true;
    a.width = minimum(c.aside_width, full);
    a.block = (c.aside_label.bytes ? kUiSettingsLabelLine + kAsideHeadingGap : 0) + c.aside_height;
    a.beside = full >= c.aside_width + kAsideGap + kAsideFormMinimum;
    a.form = a.beside ? minimum(full - c.aside_width - kAsideGap, kAsideFormMaximum) : full;
    return a;
}
namespace {
float row_width(const UiSettingsPageContent& content, const AsideLayout& aside, float width, u32 index) noexcept {
    return aside.beside && index >= content.aside_row ? aside.form : width;
}
} // namespace
float row_start(const UiSettingsScene& scene, u32 row) noexcept {
    return prefixes(scene)[row];
}
float content_extent(const UiSettingsScene& scene, const UiSettingsMetrics& m) noexcept {
    float rows = row_start(scene, scene.content.controls.count);
    const auto aside = aside_layout(scene.content, body_width(scene));
    if (aside.active && aside.beside)
        rows = maximum(rows, row_start(scene, scene.content.aside_row) + aside.block);
    return rows +
           (scene.presentation == UiSettingsPresentation::dialog ? kUiSettingsDialogBodyEnd : m.panel_padding_bottom);
}
namespace {
u32 first_row(const UiSettingsScene& scene, float offset) noexcept {
    return sorted_lower_bound(scene.content.controls.count,
                              [&](u32 middle) noexcept { return prefixes(scene)[middle + 1] <= offset; });
}
float visible_height(const Frame& f, bool sidebar) noexcept {
    return maximum(1.f, ui_rect_height(sidebar ? f.nav : f.body));
}
} // namespace
float clamp_offset(float offset, float extent, const Frame& f, bool sidebar) noexcept {
    return maximum(0.0f, minimum(offset, maximum(0.0f, extent - visible_height(f, sidebar))));
}

bool geometry_valid(const UiEditGeometry* geometry) noexcept {
    if (!geometry) return true;
    // A borrowed renderer bank is empty before its first native measure, and
    // a hidden caret may have zero width. Neither represents invalid bounds;
    // nor does a selected empty line, which the edit layout reports as a
    // zero-width rectangle (painting skips it).
    if (geometry->selection_count > 48 || !ui_rect_valid_or_empty(geometry->text) ||
        !ui_rect_valid_or_empty(geometry->caret))
        return false;
    for (u32 i = 0; i < geometry->selection_count; ++i)
        if (!ui_rect_valid_or_empty(geometry->selections[i])) return false;
    return true;
}
bool current(const UiSettingsScene& scene) noexcept {
    if (!scene.active || !scene.registry || scene.registry->revision != scene.registry_revision)
        return false;
    const auto* selected = ui_page_registry_selected(*scene.registry);
    if (!selected) return !scene.selected_page.owner_id;
    if (!ui_page_key_equal(selected->key, scene.selected_page) || !selected->context) return false;
    const auto* content = static_cast<const UiSettingsPageContent*>(selected->context);
    return content->format == kUiSettingsPageFormat && content->revision == scene.content_revision;
}
namespace {
// Choice-count limits per kind; a kind marked optional may start unselected
// (a dropdown's "pick one to add"), the rest always have a selection.
struct ChoiceRule {
    UiSettingsControlKind kind;
    u16 minimum, maximum;
    bool optional;
};
constexpr ChoiceRule kChoiceRules[]{
    {UiSettingsControlKind::choice, 1, 1024, true},   {UiSettingsControlKind::palette, 1, 12, true},
    {UiSettingsControlKind::slider, 2, 1024, false},  {UiSettingsControlKind::radio, 1, 16, true},
    {UiSettingsControlKind::segments, 2, 5, true},    {UiSettingsControlKind::swatches, 1, 32, true},
    {UiSettingsControlKind::tabs, 2, 8, false},       {UiSettingsControlKind::buttons, 1, 4, true},
    {UiSettingsControlKind::colors, 1, kUiSettingsColorsMaximum, true},
};
__forceinline const ChoiceRule* choice_rule(UiSettingsControlKind kind) noexcept {
    for (const auto& rule : kChoiceRules)
        if (rule.kind == kind) return &rule;
    return nullptr;
}
} // namespace
// utf8_validate rejects a null view with bytes itself.
bool valid_text(const Utf8View& text) noexcept { return utf8_validate(text).valid; }
bool valid_content(const UiSettingsPageContent& content) noexcept {
    if (content.format != kUiSettingsPageFormat || !content.title.bytes || !valid_text(content.title) ||
        !valid_text(content.description) ||
        content.controls.count > 8192 || (content.controls.count && !content.controls.data))
        return false;
    for (u32 i = 0; i < content.controls.count; ++i) {
        const auto& c = content.controls[i];
        if (!c.id || c.kind > UiSettingsControlKind::preview || !valid_text(c.label) || !valid_text(c.description) ||
            !valid_text(c.action_label) || !valid_text(c.detail))
            return false;
        // Notices may be text only; a radio group's options can stand alone
        // under the category row that names them (report steps).
        // A search field may stand on its placeholder alone.
#if defined(MAICORD_TOUCH_SHELL)
        // A touch page's untitled group is the gap between two cards; an untitled button row is a page's own row of
        // actions (the invite page's Share Invite and Copy Link).
        if (!c.label.bytes && !(c.kind == UiSettingsControlKind::notice && c.description.bytes) &&
            c.kind != UiSettingsControlKind::radio && c.kind != UiSettingsControlKind::markdown &&
            c.kind != UiSettingsControlKind::category && c.kind != UiSettingsControlKind::buttons &&
            !(c.kind == UiSettingsControlKind::edit && c.editor && c.editor->placeholder.bytes))
            return false;
#else
        if (!c.label.bytes && !(c.kind == UiSettingsControlKind::notice && c.description.bytes) &&
            c.kind != UiSettingsControlKind::radio && c.kind != UiSettingsControlKind::markdown &&
            !(c.kind == UiSettingsControlKind::edit && c.editor && c.editor->placeholder.bytes))
            return false;
#endif
        // Markdown rows carry their source in the description, parsed from at most this much.
        if (c.kind == UiSettingsControlKind::markdown && c.description.bytes > kUiMarkdownSourceMaximum)
            return false;
        // A preview row carries its sample.
        if (!kUiTouchShell && c.kind == UiSettingsControlKind::preview &&
            (!content.preview || !valid_text(content.preview->author) || !valid_text(content.preview->time)))
            return false;
        // Status chips are plain, non-empty labels.
        if (c.kind == UiSettingsControlKind::status && (c.choices.count > 8u || (c.choices.count && !c.choices.data)))
            return false;
        const auto* rule = choice_rule(c.kind);
        if (rule && (!c.choices.data || c.choices.count < rule->minimum || c.choices.count > rule->maximum ||
                     (c.selected_choice >= c.choices.count &&
                      !(rule->optional && c.selected_choice == kUiSettingsNoChoice))))
            return false;
        if (rule || chips(content, i) || c.kind == UiSettingsControlKind::status)
            for (u32 j = 0; j < c.choices.count; ++j)
                if (!c.choices[j].bytes || !valid_text(c.choices[j])) return false;
        // Buttonless action rows are list items and need a list decoration (or, on a touch page, are its danger rows:
        // critical, with a glyph).
#if defined(MAICORD_TOUCH_SHELL)
        const auto* look = content.presentation ? &content.presentation[i] : nullptr;
        if (c.kind == UiSettingsControlKind::action && !c.action_label.bytes && !chips(content, i) &&
            !accent(content, i) && !list_item(content, i) &&
            !has_flag(content, i, ui_settings_presentation_avatar | ui_settings_presentation_grip) &&
            !(look && look->variant == UiSettingsVariant::critical && look->icon_plus_one))
            return false;
#else
        if (c.kind == UiSettingsControlKind::action && !c.action_label.bytes && !chips(content, i) &&
            !accent(content, i) && !list_item(content, i) &&
            !has_flag(content, i, ui_settings_presentation_avatar | ui_settings_presentation_grip))
            return false;
#endif
        if (const auto* item = list_item(content, i)) {
            if (item->lead > UiIcon::count || item->count_icon > UiIcon::count ||
                item->actions[0] > UiIcon::count || item->actions[1] > UiIcon::count)
                return false;
            if (c.choices.count && (!c.choices.data || !valid_text(c.choices[0]))) return false;
        }
        if (editor_kind(c.kind) && (!c.editor || !valid_text(c.editor->view.text) ||
                                    !valid_text(c.editor->placeholder) || !geometry_valid(c.editor->geometry)))
            return false;
    }
    if (content.footer && (!valid_text(content.footer->status) || !valid_text(content.footer->save_label) ||
                           !valid_text(content.footer->reset_label)))
        return false;
    return true;
}
bool valid_navigation(ConstSlice<UiSettingsNavEntry> navigation) noexcept {
    if (navigation.count > kUiSettingsNavigationMaximum) return false;
    for (u32 i = 0; i < navigation.count; ++i) {
        const auto& e = navigation[i];
        if (!valid_text(e.label) || (e.kind != UiSettingsNavKind::separator && !e.label.bytes))
            return false;
    }
    return true;
}
const UiSettingsControl* find_control(const UiSettingsScene& scene, const UiSettingsTarget& target,
                                      u32* index) noexcept {
    if (target.kind != UiSettingsTargetKind::control || !ui_page_key_equal(target.page, scene.selected_page))
        return nullptr;
    for (u32 i = 0; i < scene.widgets.count; ++i) {
        const auto& entry = entries(scene)[i];
        // The id differs for nearly every other widget: test it inline before the whole target.
        if (entry.target.control_id != target.control_id || !ui_settings_target_equal(entry.target, target))
            continue;
        const auto& control = scene.content.controls[entry.source_index];
        if (control.id != target.control_id) continue;
        if (index) *index = entry.source_index;
        return &control;
    }
    for (u32 i = 0; i < scene.content.controls.count; ++i) {
        if (scene.content.controls[i].id != target.control_id) continue;
        if (index) *index = i;
        return &scene.content.controls[i];
    }
    return nullptr;
}
namespace {
bool focusable_control(const UiSettingsScene& scene, u32 index) noexcept {
    const auto& c = scene.content.controls[index];
    if (!c.enabled) return false;
    // Info lines and chips have nothing to focus; status cards focus their button, notices and footnotes their
    // button or link, markdown its "show all" link, a plain disclosure line nothing.
    switch (c.kind) {
    case UiSettingsControlKind::category: return link(scene.content, index);
    case UiSettingsControlKind::notice:
    case UiSettingsControlKind::status:
    case UiSettingsControlKind::footnote: return c.action_label.bytes != 0;
    case UiSettingsControlKind::error:
    case UiSettingsControlKind::preview: return false;
    case UiSettingsControlKind::markdown: return !c.checked && c.detail.bytes != 0;
    case UiSettingsControlKind::disclosure: return !more(scene.content, index, ui_settings_more_plain);
    case UiSettingsControlKind::action:
        // A name preview focuses only its button.
        return !more(scene.content, index, ui_settings_more_name_tag) || c.action_label.bytes != 0;
    default: return true;
    }
}
} // namespace
bool target_exists(const UiSettingsScene& scene, const UiSettingsTarget& target) noexcept {
    switch (target.kind) {
    case UiSettingsTargetKind::close:
        return !target.page.owner_id && !target.page.page_id && !target.control_id;
    case UiSettingsTargetKind::search:
    case UiSettingsTargetKind::search_clear:
        return scene.presentation == UiSettingsPresentation::modal && !target.page.owner_id && !target.control_id &&
               (target.kind == UiSettingsTargetKind::search || scene.search.view.text.bytes);
    case UiSettingsTargetKind::page: return !target.control_id && page_registered(scene, target.page);
    case UiSettingsTargetKind::action: {
        for (u32 i = 0; i < scene.navigation.count; ++i)
#if defined(MAICORD_TOUCH_SHELL)
            if ((scene.navigation[i].kind == UiSettingsNavKind::action ||
                 scene.navigation[i].kind == UiSettingsNavKind::banner) &&
                scene.navigation[i].action == target.control_id)
#else
            if (scene.navigation[i].kind == UiSettingsNavKind::action && scene.navigation[i].action == target.control_id)
#endif
                return !target.page.owner_id;
        return false;
    }
    case UiSettingsTargetKind::save:
    case UiSettingsTargetKind::reset:
        return !target.control_id && ui_page_key_equal(target.page, scene.selected_page) && scene.footer.visible &&
               !scene.footer.saving && (target.kind == UiSettingsTargetKind::reset || scene.footer.can_save);
    case UiSettingsTargetKind::control: {
        u32 index = 0;
        return find_control(scene, target, &index) && focusable_control(scene, index);
    }
    case UiSettingsTargetKind::host:
        return scene.content.host && target.control_id && ui_page_key_equal(target.page, scene.selected_page);
    default: return false;
    }
}
namespace {
UiSettingsTarget fallback_focus(const UiSettingsScene& scene) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    // A touch screen raises its keyboard for a focused field: the selected page's row instead of the search field.
    if (scene.touch && scene.presentation == UiSettingsPresentation::modal)
        return {UiSettingsTargetKind::page, scene.selected_page, 0};
#endif
    if (scene.presentation == UiSettingsPresentation::modal) return {UiSettingsTargetKind::search, {}, 0};
    return {UiSettingsTargetKind::close, {}, 0};
}
// Where the focus goes once its target is gone: the focusable control that took the removed row's place (else the
// one before it), else the selected page in the sidebar, else the default. Text editors are skipped: the host
// attaches text input only when it focuses an editor itself.
UiSettingsTarget recovered_focus(const UiSettingsScene& scene) noexcept {
    const auto& lost = scene.focus;
    if (lost.kind == UiSettingsTargetKind::none) return fallback_focus(scene);
    const u32 count = scene.content.controls.count;
    if (lost.kind == UiSettingsTargetKind::control && ui_page_key_equal(lost.page, scene.selected_page)) {
        const u32 row = minimum(scene.focus_row, count);
        const auto plain = [&](u32 i) noexcept {
            return focusable_control(scene, i) && !editor_kind(scene.content.controls[i].kind);
        };
        for (u32 i = row; i < count; ++i)
            if (plain(i))
                return {UiSettingsTargetKind::control, scene.selected_page, scene.content.controls[i].id};
        for (u32 i = row; i-- > 0;)
            if (plain(i))
                return {UiSettingsTargetKind::control, scene.selected_page, scene.content.controls[i].id};
    }
    if (scene.presentation == UiSettingsPresentation::modal) {
        const UiSettingsTarget selected{UiSettingsTargetKind::page, scene.selected_page, 0};
        if (target_exists(scene, selected)) return selected;
    }
    return fallback_focus(scene);
}
} // namespace
bool focus_parked(const UiSettingsScene& scene, u32* row) noexcept {
    if (scene.focus.kind != UiSettingsTargetKind::control || target_exists(scene, scene.focus))
        return false;
    // A disabled editor gives up the focus: the host owns the text input attached to it.
    const auto* control = find_control(scene, scene.focus, row);
    return control && !editor_kind(control->kind);
}
bool after_parked_focus(const UiSettingsScene& scene, const UiSettingsTarget& target, u32 row) noexcept {
    u32 other = 0;
    switch (zone_of(target)) {
    case UiSettingsFocusZone::panel:
        return target.kind != UiSettingsTargetKind::control || (find_control(scene, target, &other) && other > row);
    case UiSettingsFocusZone::close: return true;
    default: return false;
    }
}
void settle_focus(UiSettingsScene& scene) noexcept {
    const bool parked = focus_parked(scene, &scene.focus_row);
    if (!parked && !target_exists(scene, scene.focus)) scene.focus = recovered_focus(scene);
    if (!parked && scene.focus.kind == UiSettingsTargetKind::control)
        find_control(scene, scene.focus, &scene.focus_row);
    // A parked focus leaves no widget focused, so no ring and no stale handle remain.
    ui_widget_manager_focus(&scene.widgets, parked ? ui_widget_invalid_handle() : target_handle(scene, scene.focus));
}
UiWidgetHandle target_handle(const UiSettingsScene& scene, const UiSettingsTarget& target) noexcept {
    for (u32 i = 0; i < scene.widgets.count; ++i) {
        const auto& entry = entries(scene)[i].target;
        if (entry.control_id == target.control_id && ui_settings_target_equal(entry, target))
            return {static_cast<u16>(i), scene.widgets.generation};
    }
    return ui_widget_invalid_handle();
}
namespace {
UiWidgetHandle add(UiSettingsScene* scene, UiWidgetHandle parent, UiWidgetKind kind, const Utf8View& name,
                   const UiLayoutStyle& style, const UiSettingsTarget& target, u32 source_index, bool enabled,
                   EntryRole role) noexcept {
    const u32 id = scene->widgets.count + 1;
    const auto result = ui_widget_manager_add_prevalidated(
        &scene->widgets, parent,
        {id,
         kind,
         static_cast<u16>(target.kind != UiSettingsTargetKind::none && enabled ? interactive : ui_widget_none),
         {name, style}});
    if (!result.ok()) {
        scene->build_failed = true;
        return ui_widget_invalid_handle();
    }
    entries(*scene)[result.handle.slot] = {target, source_index, role};
    return result.handle;
}
// A layout-only node: no target, never interactive.
UiWidgetHandle add(UiSettingsScene* scene, UiWidgetHandle parent, UiWidgetKind kind, const Utf8View& name,
                   const UiLayoutStyle& style) noexcept {
    return add(scene, parent, kind, name, style, {}, 0, true, EntryRole::normal);
}
UiWidgetHandle add(UiSettingsScene* scene, UiWidgetHandle parent, UiWidgetKind kind, const Utf8View& name,
                   const UiLayoutStyle& style, const UiSettingsTarget& target) noexcept {
    return add(scene, parent, kind, name, style, target, 0, true, EntryRole::normal);
}
UiLayoutStyle sized(float width, float height) noexcept {
    auto style = ui_layout_style();
    style.width = width < 0 ? ui_layout_fill() : ui_layout_fixed(width);
    style.height = height < 0 ? ui_layout_fill() : ui_layout_fixed(height);
    style.flags |= ui_layout_node_allow_zero_size;
    return style;
}
UiLayoutStyle placed(const UiRect& rect, const UiRect& origin) noexcept {
    auto style = sized(maximum(0.f, ui_rect_width(rect)), maximum(0.f, ui_rect_height(rect)));
    style.margin.left = rect.left - origin.left;
    style.margin.top = rect.top - origin.top;
    return style;
}

bool row_pointer_region(const void* context, UiWidgetHandle handle, float x, float y) noexcept;
} // namespace
bool build(UiSettingsScene* scene, bool scrolled) noexcept {
    const SceneTokens t(*scene);
    const auto& m = t.metric;
    u32 navs = 0;
    const float nav_end = nav_extent(*scene, m, &navs);
    // The frame depends on neither the scroll offsets nor the rows, so one serves the whole build.
    const auto f = frame(*scene, m);
    const float min_row = kUiSettingsLabelLine + m.row_padding * 2 - 8;
    const u32 visible_rows = static_cast<u32>(visible_height(f, false) / maximum(24.f, min_row)) + 3;
    // Grid cells sit several to a line, each line one more container.
    u32 cells = 0;
    for (u32 i = 0; i < scene->content.controls.count; ++i)
        cells += more(scene->content, i, ui_settings_more_cell) ? 2u : 0u;
    const u32 required = 24 + navs + visible_rows + cells;
    const u32 prefix_required = scene->content.controls.count + 1;
    if (required > kUiSettingsMaterializedWidgetLimit) return false;
    const u32 measure_generation = scene->measure ? scene->measure->generation : 0;
    bool measured = scrolled && scene->layout_signature && scene->rows_measure_generation == measure_generation;
    if (scene->capacity < required || scene->prefix_capacity < prefix_required) {
        measured = false;
        ui_fixed_widget_storage_release(&scene->storage);
        reset_value(&scene->widgets);
        scene->capacity = 0;
        scene->prefix_capacity = 0;
        if (!ui_fixed_widget_storage_initialize(&scene->storage, required,
                                                required * static_cast<u32>(sizeof(Entry)) +
                                                    prefix_required * static_cast<u32>(sizeof(float)),
                                                alignof(Entry)))
            return false;
        scene->capacity = required;
        scene->prefix_capacity = prefix_required;
        if (!ui_widget_manager_initialize(&scene->widgets, scene->storage.widgets, scene->storage.layout_nodes))
            return false;
    } else ui_widget_manager_reset(&scene->widgets);
    scene->build_failed = false;
    scene->widgets.hit_filter = row_pointer_region;
    scene->widgets.hit_filter_context = scene;
    const float width = body_width(*scene);
    const auto aside = aside_layout(scene->content, width);
    const auto context = row_context(*scene);
    auto* prefix = prefixes(*scene);
    // Stacked asides take a block (and a section gap) before their row.
    const float stacked = aside.active && !aside.beside ? aside.block + kSectionGap : 0;
    prefix[0] = scene->content.aside_row == 0 ? stacked : 0;
    scene->rows_measure_generation = measure_generation;
    for (u32 i = 0; !measured && i < scene->content.controls.count; ++i) {
        float height = 0;
        const auto place = cell_place(scene->content, i);
        if (!place.cell)
            height = row_layout(t, scene->style, scene->content, i, 0, 0, row_width(scene->content, aside, width, i),
                                context).height;
        else if (i + 1 == place.line_end) {
            // A line of cells is as tall as its tallest cell, lead_gap above the next line.
            const float cell = cell_width(t, row_width(scene->content, aside, width, place.line_first), place.columns);
            for (u32 k = place.line_first; k < place.line_end; ++k)
                height = maximum(height, row_layout(t, scene->style, scene->content, k, 0, 0, cell, context).height);
            height += place.line_end < place.run_end ? m.lead_gap : 0;
        }
        prefix[i + 1] = prefix[i] + height + (i + 1 == scene->content.aside_row ? stacked : 0);
    }
    scene->content_offset = clamp_offset(scene->content_offset, content_extent(*scene, m), f, false);
    scene->sidebar_offset = clamp_offset(scene->sidebar_offset, nav_end, f, true);
    const auto viewport = scene->viewport;
    auto style = sized(-1, -1);
    style.flow = UiLayoutFlow::overlay;
    style.flags |= ui_layout_node_clip_children;
    const auto root =
        add(scene, ui_widget_invalid_handle(), UiWidgetKind::container, utf8_literal("Settings"), style);
    scene->search_field = ui_widget_invalid_handle();
    if (scene->presentation == UiSettingsPresentation::modal) {
        const UiRect search{f.nav.left, scene->layout.sidebar.top + m.sidebar_top, f.nav.right,
                            scene->layout.sidebar.top + m.sidebar_top + m.search_height};
        scene->search_field = add(scene, root, UiWidgetKind::text_field, utf8_literal("Search settings"),
                                  placed(search, viewport), {UiSettingsTargetKind::search, {}, 0});
    }
    style = placed(f.nav, viewport);
    style.flow = UiLayoutFlow::vertical;
    style.flags |= ui_layout_node_clip_children | ui_layout_node_scroll_vertical;
    scene->sidebar = add(scene, root, UiWidgetKind::scroll_view, utf8_literal("Pages"), style);
    // The foot holds the pinned pages under a hairline: its rows are laid out like the scrolling ones.
    UiWidgetHandle foot = ui_widget_invalid_handle();
    if (ui_rect_has_area(f.nav_foot)) {
        style = placed({f.nav_foot.left, f.nav_foot.top + kNavFootRule, f.nav_foot.right, f.nav_foot.bottom}, viewport);
        style.flow = UiLayoutFlow::vertical;
        style.flags |= ui_layout_node_clip_children;
        foot = add(scene, root, UiWidgetKind::container, utf8_literal("Pinned pages"), style);
    }
    u32 nav_index = 0;
    visit_nav(*scene, [&](const NavRow& row) noexcept {
        const u32 i = nav_index++;
        const bool button = row.kind == UiSettingsNavKind::page || row.kind == UiSettingsNavKind::action;
#if defined(MAICORD_TOUCH_SHELL)
        auto item = sized(-1, button ? m.nav_item_height : nav_height(*scene, m, row, i));
        if (button) item.margin.bottom = m.nav_item_gap;
        item.margin.top = button ? row.above : 0.f;
        add(scene, row.pinned && pins(*scene) && foot.generation ? foot : scene->sidebar,
#else
        auto item = sized(-1, button ? m.nav_item_height : nav_height(m, row.kind, i));
        if (button) item.margin.bottom = m.nav_item_gap;
        add(scene, row.pinned && foot.generation ? foot : scene->sidebar,
#endif
            row.target.kind != UiSettingsTargetKind::none ? UiWidgetKind::button : UiWidgetKind::container,
            utf8_literal("Navigation"), item, row.target, i, true, EntryRole::nav);
        return true;
    });
    scene->title = add(scene, root, UiWidgetKind::text, utf8_literal("Page title"), placed(f.title, viewport));
    scene->description =
        add(scene, root, UiWidgetKind::text, utf8_literal("Page description"), placed(f.description, viewport));
    // The viewport reaches a focus ring's outset past the column's start edge (and a host page's top, where its
    // own controls start) as padding: rows and the host's page keep the column, and a ring at its edge stays whole.
    const float reach = ui_settings_focus_reach(m), reach_top = scene->content.host ? reach : 0.f;
    style = placed({f.body.left - reach, f.body.top - reach_top, f.body.right, f.body.bottom}, viewport);
    style.padding.left = reach;
    style.padding.top = reach_top;
    style.flow = UiLayoutFlow::vertical;
    style.flags |= ui_layout_node_clip_children | ui_layout_node_scroll_vertical;
    scene->body = add(scene, root, UiWidgetKind::scroll_view, utf8_literal("Controls"), style);
    const u32 count = scene->content.controls.count;
    u32 first = first_row(*scene, scene->content_offset);
    // Lines of cells materialize whole.
    if (const auto place = cell_place(scene->content, first); place.cell) first = place.line_first;
    u32 end = first;
    const float bottom = scene->content_offset + ui_rect_height(f.body);
    while (end < count && row_start(*scene, end) < bottom) ++end;
    end = minimum(count, end + 1);
    if (const auto place = cell_place(scene->content, end - 1); end > first && place.cell)
        end = place.line_end;
    scene->rows_first = first;
    add(scene, scene->body, UiWidgetKind::container, utf8_literal("Before"), sized(width, row_start(*scene, first)));
    UiWidgetHandle line = ui_widget_invalid_handle();
    float cell = 0, cell_height = 0;
    for (u32 i = first; i < end; ++i) {
        const auto& c = scene->content.controls[i];
        const UiSettingsTarget target{UiSettingsTargetKind::control, scene->selected_page, c.id};
        const bool interactive_row = focusable_control(*scene, i);
        const auto kind = editor_kind(c.kind) ? UiWidgetKind::text_field : UiWidgetKind::button;
        const auto place = cell_place(scene->content, i);
        auto row = sized(row_width(scene->content, aside, width, i), row_start(*scene, i + 1) - row_start(*scene, i));
        if (place.cell) {
            if (i == place.line_first) {
                // The line: its cells side by side, lead_gap apart, its gap to the next line below them.
                const float line_width = row_width(scene->content, aside, width, place.line_first);
                const float line_height = row_start(*scene, place.line_end) - row_start(*scene, place.line_first);
                cell = cell_width(t, line_width, place.columns);
                cell_height = line_height - (place.line_end < place.run_end ? m.lead_gap : 0);
                auto line_style = sized(line_width, line_height);
                line_style.flow = UiLayoutFlow::horizontal;
                line_style.gap = m.lead_gap;
                line = add(scene, scene->body, UiWidgetKind::container, utf8_literal("Cells"), line_style);
            }
            row = sized(cell, cell_height);
        }
        add(scene, place.cell ? line : scene->body, interactive_row ? kind : UiWidgetKind::container,
            utf8_literal("Setting"), row, target, i, interactive_row, EntryRole::row);
    }
    add(scene, scene->body, UiWidgetKind::container, utf8_literal("After"),
        sized(width, content_extent(*scene, m) - row_start(*scene, end)));
    if (scene->content.host)
        add(scene, root, UiWidgetKind::container, utf8_literal("Store"), placed(f.body, viewport),
            {UiSettingsTargetKind::host, scene->selected_page, 1});
    scene->footer_status = scene->footer_save = scene->footer_reset = ui_widget_invalid_handle();
#if defined(MAICORD_TOUCH_SHELL)
    // The touch shell's page: the footer is its save button at the header band's end (frame); a hero page's, a
    // full-width save at the page's bottom over its reset.
    if (scene->footer.visible && settings_scene_detail::touch_hero(*scene)) {
        const UiRect save{f.footer.left, f.footer.top, f.footer.right, f.footer.top + kTouchHeroButton};
        scene->footer_save = add(scene, root, UiWidgetKind::button, touch_save_label(*scene), placed(save, viewport),
                                 {UiSettingsTargetKind::save, scene->selected_page, 0}, 0,
                                 scene->footer.can_save && !scene->footer.saving, EntryRole::normal);
        if (scene->footer.reset_label.bytes)
            scene->footer_reset = add(scene, root, UiWidgetKind::button, scene->footer.reset_label,
                                      placed({save.left, save.bottom + kTouchHeroButtonGap, save.right,
                                              save.bottom + kTouchHeroButtonGap + kTouchHeroButton},
                                             viewport),
                                      {UiSettingsTargetKind::reset, scene->selected_page, 0}, 0,
                                      !scene->footer.saving, EntryRole::normal);
    } else if (scene->footer.visible && settings_scene_detail::stacked(*scene))
        scene->footer_save = add(scene, root, UiWidgetKind::button, utf8_literal("Save draft"), placed(f.footer, viewport),
                                 {UiSettingsTargetKind::save, scene->selected_page, 0}, 0,
                                 scene->footer.can_save && !scene->footer.saving, EntryRole::normal);
    else
#endif
    if (scene->footer.visible) {
        style = placed(f.footer, viewport);
        // The bar centres its buttons; pin its own box with the bottom margin
        // so the overlay root cannot re-centre it below the frame.
        style.margin.bottom = maximum(0.f, viewport.bottom - f.footer.bottom);
        style.flow = UiLayoutFlow::horizontal;
        style.gap = 8;
        style.padding = {kUiSettingsFooterLeadingInset, kUiSettingsFooterInset, kUiSettingsFooterInset,
                         kUiSettingsFooterInset};
        if (scene->presentation == UiSettingsPresentation::dialog) {
            const float inset = (ui_rect_height(f.footer) - m.button_small) * .5f;
            style.padding = {kUiSettingsDialogPadding, inset, kUiSettingsDialogPadding, inset};
        }
        style.vertical_alignment = UiLayoutAlignment::center;
        const auto footer = add(scene, root, UiWidgetKind::container, utf8_literal("Unsaved footer"), style);
        scene->footer_status = add(scene, footer, UiWidgetKind::text, utf8_literal("Save status"), sized(-1, -1), {},
                                   0, false, EntryRole::footer_status);
        const float reset_width = ui_settings_button_width(
            t, UiSettingsButtonSize::compact,
            button_label_width(scene->measure, scene->footer.reset_label.bytes ? scene->footer.reset_label : utf8_literal("Reset")));
        const float save_width = ui_settings_button_width(
            t, UiSettingsButtonSize::compact,
            button_label_width(scene->measure, scene->footer.save_label.bytes ? scene->footer.save_label
                                                                              : utf8_literal("Save changes")));
        scene->footer_reset = add(scene, footer, UiWidgetKind::button, utf8_literal("Reset draft"),
                                  sized(reset_width, m.button_small),
                                  {UiSettingsTargetKind::reset, scene->selected_page, 0}, 0, !scene->footer.saving,
                                  EntryRole::normal);
        scene->footer_save =
            add(scene, footer, UiWidgetKind::button, utf8_literal("Save draft"), sized(save_width, m.button_small),
                {UiSettingsTargetKind::save, scene->selected_page, 0}, 0,
                scene->footer.can_save && !scene->footer.saving, EntryRole::normal);
    }
#if defined(MAICORD_TOUCH_SHELL)
    // Beside the list (stack_beside) the section has no back button: the close is the list header's cross, which a tap
    // (the window's pointer, on a tablet's widths) activates as the desktop's close button.
    scene->close = add(scene, root, UiWidgetKind::button, utf8_literal("Close settings"),
                       placed(scene->stack_beside ? ui_settings_scene_stack_back(*scene) : scene->layout.close, viewport),
                       {UiSettingsTargetKind::close, {}, 0});
#else
    scene->close = add(scene, root, UiWidgetKind::button, utf8_literal("Close settings"),
                       placed(scene->layout.close, viewport), {UiSettingsTargetKind::close, {}, 0});
#endif
    // The scroll offsets index the sidebar and body slots, so a failed add stops here.
    if (scene->build_failed ||
        !ui_widget_manager_set_scroll(&scene->widgets, scene->sidebar, {0, scene->sidebar_offset}) ||
        !ui_widget_manager_set_scroll(&scene->widgets, scene->body, {0, scene->content_offset}) ||
        !ui_widget_manager_layout_rectangle(&scene->widgets, scene->viewport).ok())
        return false;
    settle_focus(*scene);
    ++scene->revision;
    return true;
}
bool row_layout_for(const UiSettingsScene& scene, const UiSettingsLayoutTokens& t, UiWidgetHandle handle, u32 source,
                    RowLayout* layout, UiRect* clip) noexcept {
    const auto* node = ui_widget_manager_layout_node(scene.widgets, handle);
    if (!node) return false;
    *layout = row_layout(t, scene.style, scene.content, source, node->rectangle.left, node->rectangle.top,
                         ui_rect_width(node->rectangle), row_context(scene));
    if (clip) *clip = node->clip_rectangle;
    return true;
}
namespace {
// Settings controls answer the pointer only on their interactive
// part: the button, switch, select, field, slider track or an option. Rows
// that are themselves the action (navigation categories, button-less list
// rows) keep the whole row, and a grip keeps its handle for dragging.
bool row_pointer_region(const void* context, UiWidgetHandle handle, float x, float y) noexcept {
    const auto& scene = *static_cast<const UiSettingsScene*>(context);
    if (handle.slot >= scene.widgets.count) return false;
    const auto& entry = entries(scene)[handle.slot];
    if (entry.role != EntryRole::row || entry.target.kind != UiSettingsTargetKind::control) return true;
    const u32 index = entry.source_index;
    const auto& c = scene.content.controls[index];
    UiSettingsActivation activation;
    switch (c.kind) {
    case UiSettingsControlKind::category:
    case UiSettingsControlKind::disclosure: return true;
    case UiSettingsControlKind::slider:
#if defined(MAICORD_TOUCH_SHELL)
        if (ui_settings_scene_slider_step(scene, entry.target, x, y)) return true;
#endif
        return ui_settings_scene_slider_hit(scene, entry.target, x, y);
    case UiSettingsControlKind::palette:
    case UiSettingsControlKind::radio:
    case UiSettingsControlKind::segments:
    case UiSettingsControlKind::swatches:
    case UiSettingsControlKind::tabs:
    case UiSettingsControlKind::buttons:
    case UiSettingsControlKind::colors:
        return ui_settings_scene_choice_pointer(scene, entry.target, x, y, &activation);
    case UiSettingsControlKind::error: return false;
    case UiSettingsControlKind::action:
        if (!c.action_label.bytes || ui_settings_scene_grip_hit(scene, entry.target, x, y)) return true;
        break;
    case UiSettingsControlKind::toggle:
    case UiSettingsControlKind::choice:
        // The whole row of a card is the target of its switch or dropdown.
        if (card_edges(scene.content, index, row_context(scene)) & card_member) return true;
        break;
    default: break;
    }
    // Toggles, selects, editors, notice and row buttons: the control itself
    // (and the button beside an edit field).
    RowLayout row;
    UiRect clip;
#if defined(MAICORD_TOUCH_SHELL)
    if (!row_layout_for(scene, SceneTokens(scene), handle, index, &row, &clip)) return false;
    if (c.kind == UiSettingsControlKind::action && row_context(scene).touch) row.control = touch_button_target(row.control);
    return ui_rect_contains(ui_rect_overlap(row.control, clip), x, y) ||
           (c.kind == UiSettingsControlKind::edit && ui_rect_contains(ui_rect_overlap(row.value, clip), x, y));
#else
    return row_layout_for(scene, SceneTokens(scene), handle, index, &row, &clip) &&
           (ui_rect_contains(ui_rect_overlap(row.control, clip), x, y) ||
            (c.kind == UiSettingsControlKind::edit && ui_rect_contains(ui_rect_overlap(row.value, clip), x, y)));
#endif
}
} // namespace
u64 layout_signature(const UiSettingsScene& scene, const UiSettingsPageContent& content, const UiSettingsStyle& style,
                     UiRect viewport, UiPageKey page, u32 registry_revision, float width) noexcept {
    const auto aside = aside_layout(content, width);
    u64 hash = hash64_bytes(kHash64Seed, &viewport, sizeof(viewport));
    hash = hash64_mix(hash, page.owner_id);
    hash = hash64_mix(hash, page.page_id);
    hash = hash64_mix(hash, registry_revision);
    hash = hash64_mix(hash, content.controls.count);
    hash = hash64_mix(hash, content.footer && content.footer->visible);
    hash = hash64_mix(hash, static_cast<u64>(scene.presentation));
    hash = hash64_mix(hash, scene.navigation_revision);
    hash = hash64_mix(hash, scene.navigation.count);
    hash = hash64_words(hash, &style, sizeof(style));
    hash = hash64_mix(hash, content.description.bytes);
    if (content.description.bytes)
        hash = hash64_words(hash, content.description.data, content.description.bytes);
    hash = hash64_mix(hash, content.sectioned);
#if defined(MAICORD_TOUCH_SHELL)
    hash = hash64_mix(hash, content.touch_hero);
#endif
    hash = hash64_mix(hash, __builtin_bit_cast(u32, content.aside_width) |
                                static_cast<u64>(__builtin_bit_cast(u32, content.aside_height)) << 32);
    hash = hash64_mix(hash, content.aside_row);
    hash = hash64_mix(hash, content.aside_label.bytes);
    // The preview row's height follows its sample: the chat size, the group gap, compact mode and the reactions.
    if (const auto* s = content.preview) {
        hash = hash64_mix(hash, __builtin_bit_cast(u32, s->text_size) |
                                    static_cast<u64>(__builtin_bit_cast(u32, s->group_gap)) << 32);
        hash = hash64_mix(hash, static_cast<u64>(s->compact) | static_cast<u64>(s->reactions) << 1);
    }
    for (u32 i = 0; i < content.controls.count; ++i) {
        const auto& c = content.controls[i];
        hash = hash64_mix(hash, c.id);
        hash = hash64_mix(hash, static_cast<u32>(c.kind) | (c.enabled ? 0x100u : 0u));
        hash = hash64_mix(hash, c.choices.count);
        hash = hash64_words(hash, c.label.data, c.label.bytes);
        hash = hash64_words(hash, c.description.data, c.description.bytes);
        hash = hash64_words(hash, c.action_label.data, c.action_label.bytes);
        hash = hash64_words(hash, c.detail.data, c.detail.bytes);
        // The clipped state of a markdown row, and the texts of a status card's chips, change its height.
        if (c.kind == UiSettingsControlKind::markdown) hash = hash64_mix(hash, c.checked);
        if (c.kind == UiSettingsControlKind::status)
            for (u32 j = 0; j < c.choices.count; ++j)
                hash = hash64_words(hash, c.choices[j].data, c.choices[j].bytes);
        if (content.meters) hash = hash64_mix(hash, content.meters[i] != kUiSettingsNoMeter);
        if (content.presentation)
            hash = hash64_bytes(hash, &content.presentation[i], sizeof(UiSettingsControlPresentation));
        if (const auto* item = list_item(content, i))
            hash = hash64_bytes(hash, item, sizeof(UiSettingsListItem));
        if (chips(content, i))
            for (u32 j = 0; j < c.choices.count; ++j)
                hash = hash64_words(hash, c.choices[j].data, c.choices[j].bytes);
        // A multi-line field relayouts when its text grows or shrinks a line.
        if (c.kind == UiSettingsControlKind::multiline)
            hash = hash64_mix(hash, static_cast<u64>(multiline_height(style, c, row_width(content, aside, width, i)) * 4));
    }
    return hash;
}
void synchronize_input(UiSettingsScene& scene) noexcept {
    for (u32 i = 0; i < scene.widgets.count; ++i) {
        const auto target = entries(scene)[i].target;
        scene.widgets.storage[i].flags =
            target.kind != UiSettingsTargetKind::none && target_exists(scene, target) ? interactive : ui_widget_none;
    }
    ui_widget_manager_reconcile_input(&scene.widgets);
    settle_focus(scene);
}
// The control's state as seen by option `index`: hovered only when the pointer is on that option.
UiControlState hover_option(const UiSettingsScene& scene, UiControlState state, u32 index) noexcept {
    state.hovered = state.hovered && scene.palette_hovered_index == index;
    return state;
}
UiControlState widget_state(const UiSettingsScene& scene, UiWidgetHandle handle, const UiSettingsTarget& target,
                            bool enabled) noexcept {
    const bool input = ui_widget_manager_input_enabled(scene.widgets, handle);
    const bool hovered = input && ui_widget_handle_equal(scene.widgets.hovered, handle);
    const bool pressed = hovered && ui_widget_handle_equal(scene.widgets.captured, handle);
    // A parked focus (its control is not focusable now) draws no ring.
    const bool focused =
        scene.focus_visible && ui_settings_target_equal(scene.focus, target) && target_exists(scene, target);
    // The hover fade's amount; a newly hovered control the next tick has not seen yet starts from rest.
    const u64 id = hover_motion_id(handle);
    const auto& fade = scene.hover_motion;
    const bool tracked = input && !scene.reduced_motion && (id == fade.in_id || id == fade.out_id);
    const bool fading = tracked || (input && !scene.reduced_motion && hovered);
    return {enabled, hovered, pressed, focused, fading, tracked ? ui_motion_hover_amount(fade, id) : 0.f};
}
float toggle_motion(const UiSettingsScene& scene, const UiSettingsTarget& target, const UiSettingsLayoutTokens& t,
                    bool checked) noexcept {
    const auto& animation = scene.animation;
    if (!animation.started_ms || animation.control_id != target.control_id || animation.checked != checked)
        return 1;
    const u32 duration = scene.reduced_motion ? t.duration.switch_reduced_ms : t.duration.switch_ms;
    const float elapsed = scene.clock_ms > animation.started_ms ? static_cast<float>(scene.clock_ms - animation.started_ms) : 0.f;
    return duration ? minimum(1.f, elapsed / static_cast<float>(duration)) : 1.f;
}
UiSegmentedMotion segment_motion(const UiSettingsScene& scene, const UiSettingsControl& control) noexcept {
    const auto& segment = scene.segment;
    if (!segment.control_id || segment.control_id != control.id || segment.from == control.selected_choice)
        return {};
    return {segment.from, segment.transition.value};
}
float segment_selection(const UiSegmentedMotion& motion, u32 selected, u32 option) noexcept {
    return option == selected ? motion.progress : option == motion.from ? 1 - motion.progress : 0.f;
}
void reveal_range(UiSettingsScene* scene, bool sidebar, float first, float last, const UiSettingsMetrics& m) noexcept {
    auto& offset = sidebar ? scene->sidebar_offset : scene->content_offset;
    const auto f = frame(*scene, m);
    const float visible = visible_height(f, sidebar);
    const float padding = sidebar ? kSidebarRevealPadding : kRevealPadding;
    if (first - padding < offset) offset = first - padding;
    else if (last + padding > offset + visible)
        offset = last - first + padding * 2 > visible ? first - padding : last + padding - visible;
    offset = clamp_offset(offset, scroll_extent(*scene, sidebar, m), f, sidebar);
}
float nav_offset_of(const UiSettingsScene& scene, const UiSettingsMetrics& m, const UiSettingsTarget& target,
                    float* height) noexcept {
    float offset = 0;
    u32 index = 0;
    bool found = false;
    visit_nav(scene, [&](const NavRow& row) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
        const float h = nav_height(scene, m, row, index++);
        const bool pinned = row.pinned && pins(scene);
        found = ui_settings_target_equal(row.target, target);
        if (found && pinned) offset = -2, *height = h;
        else if (found) *height = h;
        else if (!pinned) offset += h;
#else
        const float h = nav_height(m, row.kind, index++);
        found = ui_settings_target_equal(row.target, target);
        if (found && row.pinned && scene.presentation == UiSettingsPresentation::modal)
            offset = -2, *height = h;
        else if (found) *height = h;
        else if (!(row.pinned && scene.presentation == UiSettingsPresentation::modal)) offset += h;
#endif
        return !found;
    });
    // -2: a pinned row, always in view; -1: not a navigation row.
    return found ? offset : -1;
}
bool apply_scroll(UiSettingsScene* scene, bool sidebar, float previous) noexcept {
    const float offset = sidebar ? scene->sidebar_offset : scene->content_offset;
    if (offset == previous) return true;
    if (!sidebar && first_row(*scene, previous) != first_row(*scene, offset)) return build(scene, true);
    const auto scroller = sidebar ? scene->sidebar : scene->body;
    // Only build writes layout specifications, so the measured sizes are current.
    if (!ui_widget_manager_set_scroll(&scene->widgets, scroller, {0, offset}) ||
        !ui_widget_manager_layout_rectangle(&scene->widgets, scene->viewport, true).ok())
        return false;
    ++scene->revision;
    return true;
}
// Ordered focus targets per zone, appended through a visitor.
bool visit_targets(const UiSettingsScene& scene, UiSettingsFocusZone zone,
                   UiVisitRef<UiSettingsTarget> visit) noexcept {
    if (zone == UiSettingsFocusZone::search)
        return scene.presentation == UiSettingsPresentation::modal && visit(UiSettingsTarget{UiSettingsTargetKind::search, {}, 0});
    if (zone == UiSettingsFocusZone::close)
        return visit(UiSettingsTarget{UiSettingsTargetKind::close, {}, 0});
    if (zone == UiSettingsFocusZone::sidebar) {
        bool visited = false;
        visit_nav(scene, [&](const NavRow& row) noexcept {
            visited = row.target.kind != UiSettingsTargetKind::none && visit(row.target);
            return !visited;
        });
        return visited;
    }
    for (u32 i = 0; i < scene.content.controls.count; ++i)
        if (focusable_control(scene, i) &&
            visit(UiSettingsTarget{UiSettingsTargetKind::control, scene.selected_page, scene.content.controls[i].id}))
            return true;
    if (scene.content.host && visit(UiSettingsTarget{UiSettingsTargetKind::host, scene.selected_page, 1}))
        return true;
    if (scene.footer.visible) {
        const UiSettingsTarget reset{UiSettingsTargetKind::reset, scene.selected_page, 0};
        const UiSettingsTarget save{UiSettingsTargetKind::save, scene.selected_page, 0};
        if ((target_exists(scene, reset) && visit(reset)) || (target_exists(scene, save) && visit(save)))
            return true;
    }
    return false;
}
UiSettingsFocusZone zone_of(const UiSettingsTarget& target) noexcept {
    switch (target.kind) {
    case UiSettingsTargetKind::search:
    case UiSettingsTargetKind::search_clear: return UiSettingsFocusZone::search;
    case UiSettingsTargetKind::page:
    case UiSettingsTargetKind::action: return UiSettingsFocusZone::sidebar;
    case UiSettingsTargetKind::control:
    case UiSettingsTargetKind::host:
    case UiSettingsTargetKind::save:
    case UiSettingsTargetKind::reset: return UiSettingsFocusZone::panel;
    case UiSettingsTargetKind::close: return UiSettingsFocusZone::close;
    default: return UiSettingsFocusZone::none;
    }
}
} // namespace settings_scene_detail
} // namespace maicord
#pragma clang attribute pop
