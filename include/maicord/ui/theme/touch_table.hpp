#pragma once
#include "maicord/ui/core/transition.hpp"
#include "maicord/ui/theme/surface_elevation.hpp"

namespace maicord {

// Discord Android's bottom sheets and table-row cards, the touch layout's one look for menus, sheets and settings
// lists (DiscordMobileRef.md §1.2-§1.4, the mobile refresh's values, measured on capture 01). DIPs; text sizes in sp.

// A table row: 56 high (64 with a sub-label), 12 padding all round; the leading icon box 32 x 32 holds a 24 glyph
// centred, with no fill; the label starts 56 from the card's edge, where the 1-DIP divider between rows starts too and
// runs to the card's right edge; a trailing chevron 12 wide (in a 24 glyph box), 8 from the trailing text.
inline constexpr float kUiTouchRowHeight = 56, kUiTouchRowTallHeight = 64, kUiTouchRowPadding = 12;
inline constexpr float kUiTouchRowIconBox = 32, kUiTouchRowIconGlyph = 24, kUiTouchRowLabelInset = 56;
inline constexpr float kUiTouchRowDivider = 1, kUiTouchRowChevronGap = 8;
// A row's leading or trailing element (an icon, a chevron, a switch, a badge) sits centred in a square as tall as the
// row at the row's end: its gap to the card's edge equals its gap to the row's top and bottom (the owner's rule, as
// Discord's rows: a 24 glyph ends 16 from the edge of a 56 row, a 32 icon box starts 12 from it).
constexpr float ui_touch_row_inset(float row_height, float element) noexcept {
    return (row_height - element) * .5f;
}
// Rows sit in cards: radius 12, 16 from the sheet's or the page's sides, 24 between cards; a group's title sits 8 above
// its card and a helper text 8 below it.
inline constexpr float kUiTouchCardRadius = 12, kUiTouchCardMargin = 16, kUiTouchCardGap = 24, kUiTouchGroupGap = 8;
// Text: a row label body-md (16/20, medium) in the normal text colour; a sub-label, trailing text and a group's
// description body-sm (14/18) muted; a group title body-md medium in the muted colour, sentence case.
inline constexpr float kUiTouchLabelLine = 20, kUiTouchSubLabelLine = 18;

// A bottom sheet: full width up to 500, top corners 24; the drag handle 36 x 4 (fully rounded) 8 from the top; the
// first content 30 from the top; 16 of padding at the sides and at least 16 at the bottom, above the navigation bar.
inline constexpr float kUiTouchSheetRadius = 24, kUiTouchSheetMaximumWidth = 500, kUiTouchSheetPadding = 16;
inline constexpr float kUiTouchHandleWidth = 36, kUiTouchHandleHeight = 4, kUiTouchHandleTop = 8;
inline constexpr float kUiTouchSheetContentTop = 30;
// A sheet's picture (an attachment's, capture composer-attachments-2) at most 40% of the window high (45% of the
// tallest sheet), a card's gap under it; a sheet's filled button (Remove file) 48 high.
inline constexpr float kUiTouchSheetPictureShare = .4f, kUiTouchSheetButton = 48;
// Detents (Discord's sheet host, PhoenixRE.md §1.2): a sheet is as tall as its content up to the window less its top
// inset (the status bar, which the touch shell sets in g_ui_touch_sheet_top_inset) and a 56 header, and opens with 60%
// of the screen showing when taller, its rest a drag up. The expression keyboard's fling counts from 300 DIP/s (RN's).
inline constexpr float kUiTouchSheetStart = .6f, kUiTouchSheetHeader = 56;
inline constexpr float kUiTouchSheetFling = 300;
inline float g_ui_touch_sheet_top_inset;
inline float ui_touch_sheet_cap(const UiRect& viewport) noexcept {
    return maximum(0.f, viewport.bottom - viewport.top - g_ui_touch_sheet_top_inset - kUiTouchSheetHeader);
}
// A list sheet's header (a long-pressed channel or conversation, captures 18 and 19): a 48 picture (a server's icon
// with radius 16, a user's avatar round) at the content top, the name 12 beside it in bold, the first card 16 below.
inline constexpr float kUiTouchHeaderPicture = 48, kUiTouchHeaderPictureRadius = 16, kUiTouchHeaderGap = 12;
// A member row's name line (Discord's mobile UserRow, PhoenixRE.md): the name, the group owner's crown (16, centred
// on the line) and the tag chip in a row, 4 apart.
inline constexpr float kUiTouchMemberCrown = 16, kUiTouchNameLineGap = 4;

// Controls in rows: a switch 56 x 28 with a 20 knob; a radio 24 with an 8 dot; a check box 24 with radius 4.
inline constexpr float kUiTouchSwitchWidth = 56, kUiTouchSwitchHeight = 28, kUiTouchSwitchKnob = 20;
inline constexpr float kUiTouchRadio = 24, kUiTouchRadioDot = 8, kUiTouchCheck = 24, kUiTouchCheckRadius = 4;
// A choice that moves (a segmented plate slides, a radio's dot fades to the new option) takes 240 ms, ease-in-out
// (Discord's mobile client, the owner's recording discord-ref/51: the plate 240 ms smoothstep, the dot 220-240 ms).
inline constexpr UiMotionStyle kUiTouchSelectionMotion{240, UiMotionCurve::ease_in_out};
// A tile (the message sheet's reactions, the server sheet's actions): 48 square, radius 8, a 24 glyph centred.
inline constexpr float kUiTouchTile = 48, kUiTouchTileRadius = 8, kUiTouchTileGlyph = 24;
// The message sheet's reaction row (capture 01): six tiles spread across the content width; the nudge under them
// ("Double tap a message to {emoji} Edit", body-sm muted) 44 high, its line centred, the first card at its bottom.
inline constexpr u32 kUiTouchReactionTiles = 6;
inline constexpr float kUiTouchNudgeHeight = 44;
// Discord's server rail popout (capture 54): a card 220 wide beside the server's icon, its top at the icon's, a 1
// border, card radius; a header (the name, bold, 16 in) over rows, all 44 high: a 20 glyph 10 in, the label 40 in. A 3
// divider under the header, 1 between the rows.
inline constexpr float kUiTouchPopoutWidth = 220, kUiTouchPopoutRow = 44, kUiTouchPopoutGlyph = 20,
                       kUiTouchPopoutGlyphInset = 10, kUiTouchPopoutHeaderInset = 16, kUiTouchPopoutHeaderDivider = 3;
// The composer's suggestions (Discord Android's autocomplete, measured on its capture of ":sk"): a card as wide as the
// composer's box, kUiTouchSuggestionGap above it, with the box's corners; a row kUiTouchSuggestionRow high whose
// picture (an emoji, an avatar, a glyph) is kUiTouchSuggestionPicture square kUiTouchSuggestionInset from the card's
// edge, its label as far again after it; a title ("Emoji matching :sk", body-sm bold) kUiTouchSuggestionTitleInset in
// on a kUiTouchSuggestionTitle line, else kUiTouchSuggestionGap over the first row; kUiTouchSuggestionGap under the
// last; at most kUiTouchSuggestionRows rows high, the rest scrolling. Its corners are the box's
// (kMessageComposerTouchRadius).
inline constexpr float kUiTouchSuggestionRow = 64, kUiTouchSuggestionPicture = 32, kUiTouchSuggestionInset = 16,
                       kUiTouchSuggestionGap = 8, kUiTouchSuggestionTitle = 44, kUiTouchSuggestionTitleInset = 12,
                       kUiTouchSuggestionRadius = 16;
inline constexpr u32 kUiTouchSuggestionRows = 3;

// The colours, from the theme's tokens (capture 01 on a dark theme: sheet #0A0A0C, card #151517, tile #1B1B1E,
// divider #2F2F32, label #DCDCDF, handle #2C2C2F); the page behind under Discord's sheet scrim, black at 80%. Cards and
// tiles are Discord's translucent neutral #97979F over the sheet: a card at 8% (12% light, its table-row fill), a tile
// at 12% (mod-subtle). Flat themes compose them onto the sheet's colour; on a gradient theme they stay translucent
// over the page, stronger (the desktop settings' card fill and mod-normal), so the theme shows through them. A
// segmented control's chosen segment is the neutral at a third over its tile-coloured track (Onyx #39393D), and a held
// table row the neutral at 20% (TABLEROW_BACKGROUND_PRESSED, #262626 over the sheet).
struct UiTouchTableColors {
    Color sheet, card, tile, divider, label, muted, handle, scrim, danger, segment, pressed;
};
constexpr UiTouchTableColors ui_touch_table_colors(const Theme& theme) noexcept {
    const bool gradient = theme.background.color_count != 0, light = theme.appearance == ThemeAppearance::light;
    constexpr Color neutral{151 / 255.f, 151 / 255.f, 159 / 255.f, 1};
    const auto over = [&](float alpha) noexcept {
        if (gradient) return Color{neutral.red, neutral.green, neutral.blue, alpha};
        const Color& s = theme.surface;
        return Color{s.red + (neutral.red - s.red) * alpha, s.green + (neutral.green - s.green) * alpha,
                     s.blue + (neutral.blue - s.blue) * alpha, 1};
    };
    return {theme.surface,
            over(gradient ? (light ? .16f : .122f) : light ? .122f : .078f),
            over(gradient ? (light ? .22f : .161f) : .122f),
            theme.tokens.border.subtle,
            theme.tokens.text.normal,
            theme.tokens.text.muted,
            theme.tokens.border.strong,
            {0, 0, 0, .8f},
            theme.tokens.text.danger,
            over(.333f),
            over(.2f)};
}

// The ground of a touch sheet or page, as Settings' touch pages lie on it: the sheet colour on a flat theme; on a
// gradient theme the theme's gradient (the ui shader's tinted surface, kind -7) at the view canvas's share, so sheets,
// the expression keyboard and pages show the theme as the chat under them does. A docked panel (the expression
// keyboard: beside the chat with no scrim between) takes the in-view bars' lift above it (surface_elevation.hpp), so it
// stands apart from the chat. A quad in the sheet colour (the renderer's sheet panel) takes the ground with
// ui_touch_ground_quad; a scene paints it with ui_touch_ground_paint (ui_touch_docked_ground_paint), and a cut-out disc
// in the ground's colour (an avatar's ring) the same way, which keeps it seamless with the ground.
inline PaintQuad ui_touch_ground_quad(PaintQuad quad, const Theme& theme, bool docked = false) noexcept {
    if (ui_background_active(theme)) {
        quad.fill = {theme.base_lowest.red, theme.base_lowest.green, theme.base_lowest.blue, quad.fill.alpha};
        quad.border = {};
        quad.border_width = -7;
        quad.reserved_x = 0;
        quad.reserved_y = docked ? ui_elevation_gradient_share(theme, UiElevation::banner)
                                 : 1 - ui_background_tier_opacity(theme, UiBackgroundTier::chat);
    }
    return quad;
}
inline bool ui_touch_ground_push(PaintStream* stream, const UiRect& rectangle, const Theme& theme, float radius,
                                 bool docked) noexcept {
    const u32 first = stream ? stream->count : 0;
    if (!paint_stream_push_rounded(stream, rectangle, ui_touch_table_colors(theme).sheet, radius))
        return false;
    if (stream->count != first)
        stream->quads[first] = ui_touch_ground_quad(stream->quads[first], theme, docked);
    return true;
}
inline bool ui_touch_ground_paint(PaintStream* stream, const UiRect& rectangle, const Theme& theme,
                                  float radius) noexcept {
    return ui_touch_ground_push(stream, rectangle, theme, radius, false);
}
inline bool ui_touch_docked_ground_paint(PaintStream* stream, const UiRect& rectangle, const Theme& theme,
                                         float radius) noexcept {
    return ui_touch_ground_push(stream, rectangle, theme, radius, true);
}
// The composer box's accessories (Discord's floating accessory colours): the reply strip across the box's top and the
// suggestion card over the box. The floating background on a flat theme; on a gradient theme the box's own gradient
// material (the composer paints its box at the highest tier) two tiers lower, between the chat and the box, so the
// strip stays darker than the box as Discord's does and both show the theme. The border takes the gradient's palette
// edge.
inline bool ui_touch_accessory_paint(PaintStream* stream, const UiRect& rectangle, const Theme& theme,
                                     const Color& border, float radius, float border_width) noexcept {
    return ui_background_paint_surface(stream, rectangle, theme, theme.tokens.background.floating, border, radius,
                                       border_width, 1, UiBackgroundSurfaceMode::gradient, UiBackgroundTier::high,
                                       UiBackgroundBorderTone::palette);
}

} // namespace maicord
