#include "maicord/ui/media/expression_card_scene.hpp"
#include "maicord/ui/kit/scene_kit.hpp"
#include "maicord/ui/text/measure_cache.hpp"
#include "maicord/ui/text/style.hpp"
#include "maicord/core/hash.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/utf.hpp"
#include "maicord/media/core/asset.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/ui/theme/touch_table.hpp"
#endif

namespace maicord {
namespace {
constexpr float kW = kUiExpressionCardWidth, kP = kUiExpressionCardPadding, kSlide = 8;
// The picture sits 4 DIPs low beside the text.
constexpr float kPictureTop = 4, kColumnGap = 12, kTitleLine = 20, kLine = 18, kSmallLine = 16;
constexpr float kHeadingGap = 8, kGuildRow = 36, kGuildGap = 8, kListGap = 8, kButton = 32, kSkeleton = 78;
constexpr UiHoverCardMotion kEntrance{{kUiExpressionCardEntranceMs, UiMotionCurve::spring},
                                      0x4558'5052'4341'5244ull};
constexpr u64 kMeasureSource = 0x4558505243415244ull; // "EXPRCARD"

// The description's plain and bold runs (the pack's name).
u32 description_runs(const UiExpressionCardScene& s, TextStyleSpan* runs) noexcept {
    if (!s.emphasis_bytes || s.emphasis_offset + s.emphasis_bytes > s.description_bytes) {
        runs[0] = {0, s.description_bytes, text_style_subtext};
        return 1;
    }
    u32 count = 0;
    if (s.emphasis_offset) runs[count++] = {0, s.emphasis_offset, text_style_subtext};
    runs[count++] = {s.emphasis_offset, s.emphasis_bytes, text_style_subtext | text_style_bold};
    const u32 end = s.emphasis_offset + s.emphasis_bytes;
    if (end < s.description_bytes) runs[count++] = {end, s.description_bytes - end, text_style_subtext};
    return count;
}
// Measured height of text width wide (one line when single); an estimate
// without a measurement cache.
float measure(UiTextMeasureCache* cache, const Utf8View& text, const ConstSlice<TextStyleSpan>& styles, float width, bool single,
              u16 item, float line) noexcept {
    if (!text.bytes) return 0;
    const float estimate = static_cast<float>(text.bytes) * 7.f;
    float height = single ? line : line * static_cast<float>(static_cast<u32>(estimate / maximum(width, 1.f)) + 1);
    if (!cache) return height;
    UiTextMeasureValue value{};
    if (ui_text_measure_cache_measure(
            cache,
            {{kMeasureSource,
              hash64_words(hash64_words(kHash64Seed, text.data, text.bytes), styles.data,
                           styles.count * static_cast<u32>(sizeof(TextStyleSpan))),
              0, 0, item},
             text,
             styles,
             {width, 4096},
             single},
            &value)
            .ok() &&
        ui_coordinate_valid(value.size.height) && value.size.height > 0)
        height = single ? maximum(line, value.size.height) : value.size.height;
    return height;
}
UiRect at(UiRect r, float dx, float dy) noexcept {
    return ui_rect_has_area(r) ? UiRect{r.left + dx, r.top + dy, r.right + dx, r.bottom + dy} : UiRect{};
}
// Empties every placed rectangle, `picture` through the previews (adjacent members): a layout places only what it
// shows.
void clear_geometry(UiExpressionCardScene& s) noexcept {
    static_assert(__builtin_offsetof(UiExpressionCardScene, previews) ==
                  __builtin_offsetof(UiExpressionCardScene, picture) + 10 * sizeof(UiRect));
    clear_bytes(&s.picture, static_cast<u32>(10 * sizeof(UiRect) + sizeof(s.previews)));
#if defined(MAICORD_TOUCH_SHELL)
    clear_bytes(s.dividers, sizeof(s.dividers));
#endif
}
// Geometry relative to the card's top-left; returns the card's height.
float arrange(UiExpressionCardScene& s, UiTextMeasureCache* cache) noexcept {
    clear_geometry(s);
    if (s.layout == UiExpressionCardLayout::loading) {
        s.skeleton = {kP, kP, kW - kP, kP + kSkeleton};
        return kP + kSkeleton + kP;
    }
    TextStyleSpan runs[3]{};
    const u32 run_count = description_runs(s, runs);
    const TextStyleSpan bold{0, s.title_bytes, text_style_bold};
    const Utf8View title{s.title_text, s.title_bytes}, description{s.description_text, s.description_bytes};
    float bottom = 0;
    if (s.layout == UiExpressionCardLayout::pack) {
        const float inner = kW - kP * 2;
        const float title_height = measure(cache, title, {&bold, 1}, inner, true, 1, kTitleLine);
        s.title = {kP, kP, kW - kP, kP + title_height};
        const float text = measure(cache, description, {runs, run_count}, inner, false, 2, kLine);
        s.description = {kP, s.title.bottom, kW - kP, s.title.bottom + text};
        bottom = s.description.bottom;
        if (s.preview_count) {
            const float top = bottom + kListGap;
            const float step = s.preview_count > 1 ? (inner - kUiExpressionCardPreview) / (s.preview_count - 1) : 0;
            for (u32 i = 0; i < s.preview_count; ++i)
                s.previews[i] = {kP + step * static_cast<float>(i), top,
                                 kP + step * static_cast<float>(i) + kUiExpressionCardPreview,
                                 top + kUiExpressionCardPreview};
            bottom = top + kUiExpressionCardPreview + kListGap;
        }
        if (s.button_bytes) {
            s.button = {kP, bottom, kW - kP, bottom + kButton};
            bottom = s.button.bottom;
        }
        return bottom + kP;
    }
    s.picture = {kP, kP + kPictureTop, kP + kUiExpressionCardPicture, kP + kPictureTop + kUiExpressionCardPicture};
    const float left = s.picture.right + kColumnGap, width = kW - kP - left;
    const float title_height = measure(cache, title, {&bold, 1}, width, true, 1, kTitleLine);
    const float text = measure(cache, description, {runs, run_count}, width, false, 2, kLine);
    const float column = title_height + text, block = maximum(kPictureTop + kUiExpressionCardPicture, column);
    const float top = kP + (block - column) * .5f;
    s.title = {left, top, kW - kP, top + title_height};
    if (text) s.description = {left, s.title.bottom, kW - kP, s.title.bottom + text};
    bottom = kP + block + kP;
    if (!s.guild_heading_bytes) return bottom;
    s.guild_section = {0, bottom, kW, bottom + kP + kLine + kHeadingGap + kGuildRow + kP};
    s.guild_heading = {kP, bottom + kP, kW - kP, bottom + kP + kLine};
    const float row = s.guild_heading.bottom + kHeadingGap;
    s.guild_icon = {kP, row + (kGuildRow - kUiExpressionCardGuildIcon) * .5f, kP + kUiExpressionCardGuildIcon,
                    row + (kGuildRow + kUiExpressionCardGuildIcon) * .5f};
    s.guild_name = {s.guild_icon.right + kGuildGap, row, kW - kP, row + kTitleLine};
    s.guild_subtitle = {s.guild_name.left, s.guild_name.bottom, kW - kP, s.guild_name.bottom + kSmallLine};
    return s.guild_section.bottom;
}
#if defined(MAICORD_TOUCH_SHELL)
// Discord's emoji and sticker sheets on a phone (UiExpressionCardContent::wide), DIPs from the card's top with 16 to
// the sheet's sides. A sticker sheet starts 16 down, an emoji sheet at the top; the source server follows a rule, an
// emoji's button a second one; a standard sticker's sheet is its sentence, the pack's stickers and the button.
// Buttons are 40 high (a medium button) with a 44 touch target.
constexpr float kSheetSide = 16, kSheetSticker = 48, kSheetStickerGap = 16, kSheetEmoji = 40, kSheetEmojiGap = 12;
constexpr float kSheetGlyph = 48, kSheetGlyphMargin = 8, kSheetGlyphText = 56, kSheetName = 20, kSheetLine = 18;
constexpr float kSheetNameGap = 4, kSheetRuleGap = 16, kSheetHeading = 18, kSheetSourceGap = 8, kSheetSourceIcon = 40;
constexpr float kSheetSourceText = 12, kSheetNote = 16, kSheetPackSticker = 64, kSheetButton = 40, kSheetFavoriteTop = 4;
constexpr float kSheetSkeletonText = 128, kSheetRadius = 8;
constexpr u32 kSheetNameStyle = kTextStyleSizeCodeMd | text_style_bold, kSheetBodyStyle = kTextStyleSizeCodeSm,
              kSheetNoteStyle = kTextStyleSizeCodeXs;
float arrange_sheet(UiExpressionCardScene& s, UiTextMeasureCache* cache) noexcept {
    clear_geometry(s);
    const float right = s.wide - kSheetSide, inner = right - kSheetSide;
    const Utf8View description{s.description_text, s.description_bytes};
    const TextStyleSpan body_span{0, s.description_bytes, kSheetBodyStyle},
        sentence_span{0, s.description_bytes, kSheetNameStyle};
    float y = s.emoji ? 0 : kSheetSide;
    if (s.layout == UiExpressionCardLayout::loading) {
        s.skeleton = {kSheetSide, y, right, y + kSheetSticker};
        return s.skeleton.bottom;
    }
    if (s.layout == UiExpressionCardLayout::pack) {
        const float text = measure(cache, description, {&sentence_span, 1}, inner, false, 3, kSheetName);
        s.description = {kSheetSide, y, right, y + text};
        y = s.description.bottom;
        if (s.preview_count) {
            y += kSheetSide;
            const float step = s.preview_count > 1 ? (inner - kSheetPackSticker) / (s.preview_count - 1) : 0;
            for (u32 i = 0; i < s.preview_count; ++i)
                s.previews[i] = {kSheetSide + step * static_cast<float>(i), y,
                                 kSheetSide + step * static_cast<float>(i) + kSheetPackSticker, y + kSheetPackSticker};
            y += kSheetPackSticker;
        }
        if (s.button_bytes) {
            y += kSheetSide;
            s.button = {kSheetSide, y, right, y + kSheetButton};
            y = s.button.bottom;
        }
        return y;
    }
    const bool glyph = s.emoji && s.glyph_bytes && !media_asset_key_valid(s.picture_key);
    const float picture = glyph ? kSheetGlyph : s.emoji ? kSheetEmoji : kSheetSticker;
    const float left =
        kSheetSide + (glyph ? kSheetGlyphText : picture + (s.emoji ? kSheetEmojiGap : kSheetStickerGap));
    // The name is one 20 DIP line (the phone's line height), however tall its font measures.
    const float name = s.title_bytes ? kSheetName : 0;
    const float text = measure(cache, description, {&body_span, 1}, right - left, false, 2, kSheetLine);
    const float gap = text && !s.emoji ? kSheetNameGap : 0, column = name + gap + text;
    const float row = maximum(glyph ? kSheetGlyph + 2 * kSheetGlyphMargin : picture, column);
    s.picture = {kSheetSide, y + (row - picture) * .5f, kSheetSide + picture, y + (row + picture) * .5f};
    const float top = y + (row - column) * .5f;
    s.title = {left, top, right, top + name};
    if (text) s.description = {left, s.title.bottom + gap, right, s.title.bottom + gap + text};
    y += row;
    // A rule 16 under the content so far and 16 above what follows.
    const auto rule = [&](u32 index) noexcept {
        y += kSheetRuleGap;
        s.dividers[index] = {kSheetSide, y, right, y + kUiTouchRowDivider};
        y += kUiTouchRowDivider + kSheetRuleGap;
    };
    if (s.guild_heading_bytes) {
        rule(0);
        s.guild_heading = {kSheetSide, y, right, y + kSheetHeading};
        y = s.guild_heading.bottom + kSheetSourceGap;
        s.guild_icon = {kSheetSide, y, kSheetSide + kSheetSourceIcon, y + kSheetSourceIcon};
        const float note = s.guild_icon.right + kSheetSourceText;
        s.guild_name = {note, y, right, y + kSheetName};
        s.guild_subtitle = {note, s.guild_name.bottom + kSheetNameGap, right,
                            s.guild_name.bottom + kSheetNameGap + kSheetNote};
        y = s.guild_icon.bottom;
    }
    if (s.button_bytes) {
        rule(1);
        y += glyph ? kSheetFavoriteTop : 0;
        s.button = {kSheetSide, y, right, y + kSheetButton};
        y = s.button.bottom;
    }
    return y;
}
#endif
// Right of the anchor when it fits, else left; centred on it, inside the viewport.
UiRect place(UiRect anchor, UiRect viewport, float height) noexcept {
    float left = anchor.right + kUiExpressionCardGap;
    if (left + kW > viewport.right - kUiExpressionCardGap) left = anchor.left - kUiExpressionCardGap - kW;
    left = maximum(viewport.left + kUiExpressionCardGap, left);
    float top = (anchor.top + anchor.bottom - height) * .5f;
    top = minimum(top, viewport.bottom - kUiExpressionCardGap - height);
    top = maximum(viewport.top + kUiExpressionCardGap, top);
    return {left, top, left + kW, top + height};
}
struct Frame {
    float dx, dy;
};
Frame frame(const UiExpressionCardScene& s) noexcept { return {s.panel.left, s.panel.top}; }
void slide(UiExpressionCardScene& s) noexcept {
    const float side = s.settled.left >= s.anchor.right ? -1.f : 1.f;
    const float dx = side * kSlide * (1 - s.progress);
    s.panel = {s.settled.left + dx, s.settled.top, s.settled.right + dx, s.settled.bottom};
}
#if defined(MAICORD_TOUCH_SHELL)
inline bool sheet(const UiExpressionCardScene& s) noexcept { return s.wide > 0; }
// The sheet's button has a 44 DIP touch target (Discord's minimum hit area) round its 40 DIP face.
UiRect button_target(const UiExpressionCardScene& s, Frame f) noexcept {
    UiRect r = at(s.button, f.dx, f.dy);
    if (sheet(s) && ui_rect_has_area(r)) {
        r.top -= (44 - kSheetButton) * .5f;
        r.bottom += (44 - kSheetButton) * .5f;
    }
    return r;
}
// The emoji's picture and the source's icon have the sheet's corners.
inline float picture_radius(const UiExpressionCardScene& s) noexcept {
    return sheet(s) && s.emoji ? kSheetRadius : 0;
}
inline float icon_radius(const UiExpressionCardScene& s) noexcept { return sheet(s) ? kSheetRadius : 12; }
#else
constexpr float picture_radius(const UiExpressionCardScene&) noexcept { return 0; }
constexpr float icon_radius(const UiExpressionCardScene&) noexcept { return 12; }
#endif
} // namespace

bool ui_expression_card_show(UiExpressionCardScene* s, u64 identity, const UiExpressionCardContent& content,
                             UiRect anchor, UiRect viewport, u64 now_ms, bool reduced_motion,
                             UiTextMeasureCache* measure_cache) noexcept {
    if (!identity || !ui_rect_valid(viewport) || !ui_rect_has_area(anchor) ||
        content.layout > UiExpressionCardLayout::pack || content.preview_count > kUiExpressionCardPreviews ||
        !ui_hover_card_initialize(*s, utf8_literal("Expression popout"))) {
        if (s->active) ui_hover_card_close(s);
        return false;
    }
    const bool fresh = !s->active || s->identity != identity;
    s->identity = identity;
    s->anchor = anchor;
    s->viewport = viewport;
    s->layout = content.layout;
    s->picture_key = content.picture;
    s->glyph_bytes = content.glyph.bytes <= sizeof(s->glyph) ? utf8_copy_truncated(s->glyph, content.glyph) : 0;
    s->title_bytes = utf8_copy_truncated(s->title_text, content.title);
    s->description_bytes = utf8_copy_truncated(s->description_text, content.description);
    s->emphasis_offset = content.emphasis_offset;
    s->emphasis_bytes = content.emphasis_bytes;
    s->button_bytes = utf8_copy_truncated(s->button_text, content.button);
    s->guild_heading_bytes = utf8_copy_truncated(s->guild_heading_text, content.guild_heading);
    s->guild_name_bytes = utf8_copy_truncated(s->guild_name_text, content.guild_name);
    s->guild_subtitle_bytes = utf8_copy_truncated(s->guild_subtitle_text, content.guild_subtitle);
    s->guild_acronym_bytes = utf8_copy_truncated(s->guild_acronym_text, content.guild_acronym);
    s->guild_icon_key = content.guild_icon;
    s->guild_link = content.guild_link;
#if defined(MAICORD_TOUCH_SHELL)
    s->wide = content.wide > 0 ? minimum(content.wide, kUiTouchSheetMaximumWidth) : 0;
    s->emoji = content.emoji;
    s->button_style = content.button_style;
#endif
    s->preview_count = content.preview_count;
    for (u32 i = 0; i < kUiExpressionCardPreviews; ++i)
        s->preview_keys[i] = i < content.preview_count ? content.previews[i] : MediaAssetKey{};
    if (fresh) {
        s->guild_hovered = false;
        ui_hover_card_restart(s, kEntrance, now_ms, reduced_motion);
    }
#if defined(MAICORD_TOUCH_SHELL)
    if (s->wide > 0) {
        // The sheet's content at the bottom of the viewport, as the sheet's presentation (touch_popout_sheet) puts it,
        // with no entrance of its own.
        const float height = arrange_sheet(*s, measure_cache), middle = (viewport.left + viewport.right) * .5f,
                    bottom = viewport.bottom - kUiTouchSheetPadding;
        s->settled = {middle - s->wide * .5f, bottom - height, middle + s->wide * .5f, bottom};
        s->panel = s->settled;
        s->progress = 1;
    } else
#endif
    {
        const float height = arrange(*s, measure_cache);
        s->settled = place(anchor, viewport, height);
        s->progress = s->entrance.value;
        slide(*s);
    }
    if (!ui_widget_manager_layout_rectangle(&s->widgets, viewport).ok()) {
        ui_hover_card_close(s);
        return false;
    }
    u64 hash = hash64_mix(kHash64Seed, identity);
    hash = hash64_words(hash, s->title_text, s->title_bytes);
    hash = hash64_words(hash, s->description_text, s->description_bytes);
    hash = hash64_words(hash, s->guild_name_text, s->guild_name_bytes);
    hash = hash64_words(hash, s->guild_subtitle_text, s->guild_subtitle_bytes);
    hash = hash64_words(hash, s->glyph, s->glyph_bytes);
    hash = hash64_words(hash, s->preview_keys, sizeof(s->preview_keys));
    hash = hash64_words(hash, &s->picture_key, sizeof(s->picture_key));
    hash = hash64_words(hash, &s->guild_icon_key, sizeof(s->guild_icon_key));
    hash = hash64_words(hash, &s->panel, sizeof(s->panel));
    hash = hash64_mix(hash, static_cast<u64>(s->layout) | u64{s->button_bytes} << 8 | u64{s->guild_link} << 40);
#if defined(MAICORD_TOUCH_SHELL)
    hash = hash64_words(hash, s->button_text, s->button_bytes);
    hash = hash64_mix(hash, u64{s->emoji} | u64{static_cast<u8>(s->button_style)} << 8);
#endif
    ui_hover_card_publish(s, hash);
    return true;
}

bool ui_expression_card_tick(UiExpressionCardScene* s, u64 now_ms, bool reduced_motion) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    if (sheet(*s)) return false;
#endif
    if (!ui_hover_card_advance(s, kEntrance, now_ms, reduced_motion)) return false;
    slide(*s);
    ++s->revision;
    return true;
}

u64 ui_expression_card_next_wake(const UiExpressionCardScene& s, bool reduced_motion) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    if (sheet(s)) return 0;
#endif
    return ui_hover_card_next_wake(s, kEntrance, reduced_motion);
}

UiExpressionCardControl ui_expression_card_hit(const UiExpressionCardScene& s, float x, float y) noexcept {
    if (!s.active) return UiExpressionCardControl::none;
    const auto f = frame(s);
#if defined(MAICORD_TOUCH_SHELL)
    if (ui_rect_contains(button_target(s, f), x, y))
#else
    if (ui_rect_contains(at(s.button, f.dx, f.dy), x, y))
#endif
        return UiExpressionCardControl::button;
    if (s.guild_link && (ui_rect_contains(at(s.guild_icon, f.dx, f.dy), x, y) ||
                         ui_rect_contains(at(s.guild_name, f.dx, f.dy), x, y)))
        return UiExpressionCardControl::guild;
    return UiExpressionCardControl::none;
}

bool ui_expression_card_set_hover(UiExpressionCardScene* s, float x, float y) noexcept {
    const auto hit = ui_expression_card_hit(*s, x, y);
    const bool guild = hit == UiExpressionCardControl::guild;
    const bool changed = guild != s->guild_hovered;
    s->guild_hovered = guild;
    if (changed) ++s->revision;
    return ui_hover_card_set_hovered(s, hit == UiExpressionCardControl::button) || changed;
}

bool ui_expression_card_media(const UiExpressionCardScene& s, u32 index, UiExpressionCardMedia* output) noexcept {
    if (!s.active || index >= kUiExpressionCardMediaCount) return false;
    const auto f = frame(s);
    const float a = clamp_unit(s.progress);
    if (index == 0) {
        if (!media_asset_key_valid(s.picture_key) || !ui_rect_has_area(s.picture)) return false;
        *output = {s.picture_key, at(s.picture, f.dx, f.dy), s.panel, picture_radius(s), a};
        return true;
    }
    if (index <= kUiExpressionCardPreviews) {
        if (index > s.preview_count || !media_asset_key_valid(s.preview_keys[index - 1])) return false;
        *output = {s.preview_keys[index - 1], at(s.previews[index - 1], f.dx, f.dy), s.panel, 0, a};
        return true;
    }
    if (!media_asset_key_valid(s.guild_icon_key) || !ui_rect_has_area(s.guild_icon)) return false;
    // The icon is masked to a squircle; a 12 DIP radius approximates it.
    *output = {s.guild_icon_key, at(s.guild_icon, f.dx, f.dy), s.panel, icon_radius(s), a};
    return true;
}

#if defined(MAICORD_TOUCH_SHELL)
namespace {
// The sheet has no surface of its own (the sheet's panel is it): the loader's shapes, the rules, the source's icon
// without a picture and the button, in Discord's variants.
bool paint_sheet(const UiExpressionCardScene& s, const Theme& theme, PaintStream* paint) noexcept {
    const UiTouchTableColors colors = ui_touch_table_colors(theme);
    const auto f = frame(s);
    UiPaint p{paint, theme};
    if (ui_rect_has_area(s.skeleton)) {
        const auto k = at(s.skeleton, f.dx, f.dy);
        p.rounded({k.left, k.top, k.left + kSheetSticker, k.bottom}, colors.tile, kSheetRadius)
            .rounded({k.left + kSheetSticker + kSheetStickerGap, k.top + 4,
                      k.left + kSheetSticker + kSheetStickerGap + kSheetSkeletonText, k.top + 4 + kSheetName},
                     colors.tile, kSheetRadius)
            .rounded({k.left + kSheetSticker + kSheetStickerGap, k.top + 8 + kSheetName, k.right,
                      k.top + 8 + kSheetName + kSheetLine},
                     colors.tile, kSheetRadius);
    }
    for (const UiRect& rule : s.dividers)
        if (ui_rect_has_area(rule)) p.fill(at(rule, f.dx, f.dy), colors.divider);
    if (ui_rect_has_area(s.guild_icon) && !media_asset_key_valid(s.guild_icon_key))
        p.rounded(at(s.guild_icon, f.dx, f.dy), colors.tile, kSheetRadius);
    if (ui_rect_has_area(s.button)) {
        Color button = s.button_style == UiExpressionCardButton::primary    ? ui_hover_card_button_color(s, theme)
                       : s.button_style == UiExpressionCardButton::tertiary ? colors.card
                                                                            : colors.tile;
        if (s.pressed) {
            const Color state = theme.tokens.state.pressed;
            button.red += (state.red - button.red) * state.alpha;
            button.green += (state.green - button.green) * state.alpha;
            button.blue += (state.blue - button.blue) * state.alpha;
        }
        p.rounded(at(s.button, f.dx, f.dy), button, kUiTouchCardRadius);
    }
    return p.end();
}

// Its text: the name and the pack's sentence bold (body-md), the descriptions body-sm, the source's note body-xs, all in
// the sheet's label colour; a standard emoji's glyph in its cell.
bool sheet_text(const UiExpressionCardScene& s, const Theme& theme, UiTextOutput* out) noexcept {
    const UiTouchTableColors colors = ui_touch_table_colors(theme);
    UiTextPen<UiTextClip::region> text{out, s.widgets, s.panel};
    const auto owner = s.owner.handle;
    const auto f = frame(s);
    if (s.glyph_bytes && !media_asset_key_valid(s.picture_key))
        text(owner, {s.glyph, s.glyph_bytes}, at(s.picture, f.dx, f.dy), colors.label, text_style_jumbo_emoji,
             ui_text_center);
    text(owner, {s.title_text, s.title_bytes}, at(s.title, f.dx, f.dy), colors.label, kSheetNameStyle);
    text(owner, {s.description_text, s.description_bytes}, at(s.description, f.dx, f.dy), colors.label,
         s.layout == UiExpressionCardLayout::pack ? kSheetNameStyle : kSheetBodyStyle, ui_text_wrap);
    text(owner, {s.guild_heading_text, s.guild_heading_bytes}, at(s.guild_heading, f.dx, f.dy), colors.label,
         kSheetBodyStyle);
    text(owner, {s.guild_name_text, s.guild_name_bytes}, at(s.guild_name, f.dx, f.dy), colors.label,
         kSheetNameStyle | (s.guild_link && s.guild_hovered ? text_style_underline : 0u));
    text(owner, {s.guild_subtitle_text, s.guild_subtitle_bytes}, at(s.guild_subtitle, f.dx, f.dy), colors.label,
         kSheetNoteStyle);
    if (!media_asset_key_valid(s.guild_icon_key))
        text(owner, {s.guild_acronym_text, s.guild_acronym_bytes}, at(s.guild_icon, f.dx, f.dy), colors.label,
             kSheetBodyStyle, ui_text_center);
    return text(owner, {s.button_text, s.button_bytes}, at(s.button, f.dx, f.dy),
                s.button_style == UiExpressionCardButton::primary ? theme.tokens.emphasis.text : colors.label,
                kSheetNameStyle, ui_text_center)
        .ok();
}
} // namespace
#endif

bool ui_expression_card_paint(const UiExpressionCardScene& s, const Theme& theme, PaintStream* paint) noexcept {
    if (!s.active) return true;
#if defined(MAICORD_TOUCH_SHELL)
    if (sheet(s)) return paint_sheet(s, theme, paint);
#endif
    UiPaint p{paint, theme};
    const float a = clamp_unit(s.progress);
    const auto f = frame(s);
    const float radius = theme.scale.radius_md;
    p.use<ui_hover_card_paint_surface>(s, theme, radius);
    const Color plate = ui_theme_color_alpha(theme.tokens.fill.muted, a);
    if (ui_rect_has_area(s.skeleton)) {
        // The loader's shape: a sticker square and two lines of text.
        const auto k = at(s.skeleton, f.dx, f.dy);
        p.rounded({k.left, k.top, k.left + 58, k.top + 58}, plate, theme.scale.radius_sm)
            .rounded({k.left + 74, k.top, k.left + 151, k.top + 18}, plate, theme.scale.radius_sm)
            .rounded({k.left + 74, k.top + 34, k.right, k.top + 52}, plate, theme.scale.radius_sm);
    }
    if (ui_rect_has_area(s.guild_section)) {
        // The server section fills the card's bottom, inside its rounded corners.
        const auto g = at(s.guild_section, f.dx, f.dy);
        const Color section = ui_theme_color_alpha(theme.tokens.background.secondary, a);
        p.rounded({g.left, g.top, g.right, g.bottom - radius}, section, 0)
            .rounded({g.left, g.bottom - radius * 2, g.right, g.bottom}, section, radius);
        if (!media_asset_key_valid(s.guild_icon_key))
            p.rounded(at(s.guild_icon, f.dx, f.dy), plate, theme.scale.radius_lg);
    }
    if (ui_rect_has_area(s.button)) {
        Color button = theme.tokens.fill.muted;
        if (s.hovered) {
            const Color state = s.pressed ? theme.tokens.state.pressed : theme.tokens.state.hover;
            button.red += (state.red - button.red) * state.alpha;
            button.green += (state.green - button.green) * state.alpha;
            button.blue += (state.blue - button.blue) * state.alpha;
            button.alpha = minimum(1.f, button.alpha + state.alpha);
        }
        p.rounded(at(s.button, f.dx, f.dy), ui_theme_color_alpha(button, a), radius);
    }
    return p.end();
}

bool ui_expression_card_text_output(const UiExpressionCardScene& s, const Theme& theme, UiTextOutput* out) noexcept {
    if (!s.active) return true;
#if defined(MAICORD_TOUCH_SHELL)
    if (sheet(s)) return sheet_text(s, theme, out);
#endif
    UiTextPen<UiTextClip::region> text{out, s.widgets, s.panel};
    const auto owner = s.owner.handle;
    const float a = clamp_unit(s.progress);
    const auto f = frame(s);
    const Color normal = ui_theme_color_alpha(theme.tokens.text.normal, a);
    const Color muted = ui_theme_color_alpha(theme.tokens.text.muted, a);
    if (s.glyph_bytes && !media_asset_key_valid(s.picture_key))
        text(owner, {s.glyph, s.glyph_bytes}, at(s.picture, f.dx, f.dy), normal, text_style_jumbo_emoji, ui_text_center);
    TextStyleSpan runs[3]{};
    const u32 run_count = description_runs(s, runs);
    const TextStyleSpan bold{0, s.title_bytes, text_style_bold};
    text.emit({{s.title_text, s.title_bytes}, s.owner, at(s.title, f.dx, f.dy), s.panel, normal, text_style_bold,
               UiTextAlignment::start, UiTextAlignment::center, TextWrapping::no_wrap, TextOverflow::ellipsis,
               UiTextFace::normal, {}, {&bold, 1}});
    text.emit({{s.description_text, s.description_bytes}, s.owner, at(s.description, f.dx, f.dy), s.panel, normal,
               text_style_subtext, UiTextAlignment::start, UiTextAlignment::center, TextWrapping::wrap,
               TextOverflow::ellipsis, UiTextFace::normal, {}, {runs, run_count}});
    text(owner, {s.guild_heading_text, s.guild_heading_bytes}, at(s.guild_heading, f.dx, f.dy), muted,
         text_style_subtext);
    text(owner, {s.guild_name_text, s.guild_name_bytes}, at(s.guild_name, f.dx, f.dy), normal,
         text_style_bold | (s.guild_link && s.guild_hovered ? text_style_underline : 0u));
    text(owner, {s.guild_subtitle_text, s.guild_subtitle_bytes}, at(s.guild_subtitle, f.dx, f.dy), normal,
         kTextStyleSizeCodeXs);
    if (!media_asset_key_valid(s.guild_icon_key))
        text(owner, {s.guild_acronym_text, s.guild_acronym_bytes}, at(s.guild_icon, f.dx, f.dy), normal,
             text_style_subtext, ui_text_center);
    return text(owner, {s.button_text, s.button_bytes}, at(s.button, f.dx, f.dy), normal,
                text_style_subtext | text_style_bold, ui_text_center)
        .ok();
}
} // namespace maicord
