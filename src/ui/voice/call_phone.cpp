// A phone's voice panel (UiCallPhone, call_scene.hpp): Discord Android's pre-join sheet and call page.
#include "call_phone.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "call_stage.hpp"
#include "maicord/media/core/asset.hpp"
#include "maicord/ui/controls/settings_controls.hpp"
#include "maicord/ui/controls/settings_tokens.hpp"
#include "maicord/ui/text/style.hpp"
#include "maicord/ui/theme/touch_table.hpp"
#include "maicord/ui/shell/presentation.hpp"
#include "maicord/ui/widgets/icon.hpp"

namespace maicord {
namespace {
using call_stage::centered;
// heading-md semibold for the title, body-sm for the empty state, body-sm semibold for Join Voice and a name pill;
// the drawer's rows: body-md labels, body-sm sub-labels and group title (touch_table.hpp).
constexpr u32 kTitleStyle = kShellTouchTitleStyle, kBodyStyle = kTextStyleSizeCodeSm,
              kLabelStyle = kShellTouchCallNameStyle, kRowStyle = kTextStyleSizeCodeMd,
              kRowDetailStyle = kTextStyleSizeCodeSm;
// A name pill's text is as wide as the host measured it (UiCallParticipant::name_width).
constexpr float kPillPad = 12, kPillIcon = 16, kTitleChevron = 20;
constexpr Utf8View kEmptyLines[]{utf8_literal("No one else is here"),
                                 utf8_literal("People who join the call show here.")};
constexpr float kEmptyLine = 18;
// The raised drawer: its rows start 24 under its buttons and show from 8 under them; Discord's middle rest leaves 60%
// of the page under the drawer's top.
constexpr float kRowsTop = kUiCallPhoneDrawerPad + kUiCallPhoneButton + kUiTouchCardGap,
                kRowsClip = kUiCallPhoneDrawerPad + kUiCallPhoneButton + 8, kDrawerMiddle = .6f;
// A drawer row (UiCallDrawerRow order): its label, sub-label, glyph (none for Noise Suppression), and its end: a
// switch or a chevron.
struct DrawerRow {
    Utf8View label, detail;
    UiIcon icon;
    bool glyph, toggle, chevron;
};
constexpr DrawerRow kRows[kUiCallDrawerRows]{
    {utf8_literal("Show Chat"), {}, UiIcon::message_text, true, false, false},
    {utf8_literal("Deafen"), utf8_literal("Disables all sound"), UiIcon::headphones_off, true, true, false},
    {utf8_literal("Change Audio Output"), {}, UiIcon::speaker, true, false, true},
    {utf8_literal("Only Show Videos"), utf8_literal("Participants without video are hidden"), UiIcon::video,
     true, true, false},
    {utf8_literal("Show My Own Camera"), {}, UiIcon::user, true, true, false},
    {utf8_literal("Invite a friend"), {}, UiIcon::user_plus, true, false, true},
    {utf8_literal("Noise Suppression"), utf8_literal("Remove background noise from your microphone."), UiIcon::settings,
     false, true, false},
    {utf8_literal("Voice & Video Settings"), utf8_literal("Your voice and video settings"),
     UiIcon::settings, true, false, true},
};
// The card of each row: Show Chat; Deafen to Invite a friend (under the group title); Noise Suppression; Voice & Video
// Settings.
constexpr u8 kRowCard[kUiCallDrawerRows]{0, 1, 1, 1, 1, 1, 2, 3};
constexpr Utf8View kGroupTitle = utf8_literal("Voice & Video Settings");

inline float lerp(float a, float b, float t) noexcept { return a + (b - a) * t; }
inline UiRect& control(UiCallScene& s, UiCallControl c) noexcept { return s.controls[static_cast<u32>(c)]; }
inline const UiRect& control(const UiCallScene& s, UiCallControl c) noexcept {
    return s.controls[static_cast<u32>(c)];
}
inline UiCallControl row_control(u32 row) noexcept {
    return static_cast<UiCallControl>(static_cast<u32>(UiCallControl::drawer_chat) + row);
}
inline bool preview(const UiCallScene& s) noexcept { return s.phone == UiCallPhone::preview; }
inline bool floating(const UiCallScene& s) noexcept { return s.phone == UiCallPhone::floating; }
// The header and the drawer show: always before joining; in a call until hidden (they fade out on chrome_fade); never
// on the floating tile.
inline bool chrome(const UiCallScene& s) noexcept {
    return preview(s) || (s.phone == UiCallPhone::call && !s.chrome_hidden);
}
inline bool chrome_drawn(const UiCallScene& s) noexcept {
    return preview(s) || (s.phone == UiCallPhone::call && s.chrome_fade < 1);
}
inline float chrome_alpha(const UiCallScene& s) noexcept { return preview(s) ? 1.f : 1.f - s.chrome_fade; }
inline Color faded(Color c, float alpha) noexcept {
    c.alpha *= alpha;
    return c;
}
// The 44 row of the header.
inline UiRect header_row(const UiCallScene& s) noexcept {
    return {s.header.left, s.header.bottom - kUiCallPhoneHeaderRow, s.header.right, s.header.bottom};
}
// The raised drawer covers the header.
inline bool header_covered(const UiCallScene& s) noexcept {
    return !preview(s) && s.bar.top < s.header.bottom;
}
// Your own stream's tile: Discord's phone shows a card saying so (its self stream card, Phoenix 358), never the
// picture, which would mirror the shared screen inside itself.
inline bool own_stream(const UiCallParticipant& p) noexcept {
    return p.self && p.stream != UiCallStream::none;
}
inline bool video_ready(const UiCallParticipant& p) noexcept {
    if (own_stream(p)) return false;
    return p.stream == UiCallStream::none ? p.video_ssrc && p.video_width && p.video_height
                                          : (p.stream == UiCallStream::live || p.stream == UiCallStream::reconnecting) &&
                                                p.video_ssrc && p.video_width && p.video_height;
}
// The card's line, centred 16 inside the tile (Discord's body-sm semibold in overlay white); "Stream Paused" while
// the stream is paused.
constexpr Utf8View kOwnStreamLine = utf8_literal("Your screen is shared"),
                   kOwnStreamPaused = utf8_literal("Stream Paused");
constexpr float kOwnStreamPad = 16;
// The tile's picture: inside the speaking ring and its gap, which grow in with the ring (Discord's speaking spring).
inline float ring(const UiCallParticipant& p) noexcept { return clamp_value(p.ring, 0.f, 1.f); }
inline float inset(const UiCallParticipant& p) noexcept {
    return (kUiCallPhoneRing + kUiCallPhoneRingGap) * ring(p);
}
inline UiRect plate(const UiCallTile& tile, const UiCallParticipant& p) noexcept {
    return ui_rect_shrink(tile.display, inset(p));
}
// A tile's corner radius: the floating tile's 24, a page tile's 12 (between them while the floating tile morphs).
inline float corner(const UiCallScene& s) noexcept {
    return floating(s) ? lerp(kUiCallPhoneFloatingRadius, kUiCallPhoneTileRadius, s.floating_grow)
                       : kUiCallPhoneTileRadius;
}
inline UiRect avatar(const UiCallScene& s, const UiCallTile& tile, const UiCallParticipant& p) noexcept {
    const UiRect r = plate(tile, p);
    const float side = minimum(ui_rect_width(r), ui_rect_height(r));
    const float page = minimum(kUiCallPhoneAvatar, side * .6f);
    const float extent =
        floating(s) ? lerp(ui_rect_width(tile.display) * kUiCallPhoneFloatingAvatar, page, s.floating_grow) : page;
    return ui_rect_centered(r, extent);
}
inline u32 indicators(const UiCallParticipant& p) noexcept {
    return (p.muted ? 1u : 0u) + (p.deafened ? 1u : 0u);
}
// What of the page the tiles show through: above the raised drawer.
inline UiRect tiles_clip(const UiCallScene& s, const UiCallTile& tile) noexcept {
    UiRect clip = tile.clip;
    if (!preview(s) && s.drawer_rise > 0) clip.bottom = minimum(clip.bottom, s.bar.top);
    return clip;
}
// The name pill centred along the picture's bottom; empty while the chrome hides or on a tile too small for it.
UiRect pill(const UiCallScene& s, const UiCallTile& tile, const UiCallParticipant& p) noexcept {
    const UiRect r = plate(tile, p);
    if (!chrome(s) || ui_rect_height(r) < kUiCallPhonePill * 2 || ui_rect_width(r) < 64) return {};
    const float icons = static_cast<float>(indicators(p)) * (kPillIcon + 4);
    const float width = minimum(ui_rect_width(r) - 16, 2 * kPillPad + icons + p.name_width);
    const float middle = (r.left + r.right) * .5f,
                bottom = r.bottom - kUiCallPhonePillBottom - (kUiCallPhoneRing + kUiCallPhoneRingGap) + inset(p);
    return {middle - width * .5f, bottom - kUiCallPhonePill, middle + width * .5f, bottom};
}
// The title's place in the header row: from 73 in, as wide as its text shapes (UiCallScene::title_width) up to the
// first button on its right, its chevron after it. `room`: the whole width to the chevron's place instead, which the
// text draws in (a box of exactly the shaped width can ellipsize the last glyph; the chat header's name does the same).
UiRect title(const UiCallScene& s, bool room = false) noexcept {
    const UiRect row = header_row(s);
    float right = row.right - kUiCallPhoneEdge;
    constexpr UiCallControl kRight[]{UiCallControl::route, UiCallControl::invite, UiCallControl::chat};
    for (const auto c : kRight)
        if (ui_rect_has_area(control(s, c))) right = minimum(right, control(s, c).left);
    // Hidden, the buttons are gone: the title keeps the room it had (it fades with them).
    if (!chrome(s)) right = row.right - 32 - kUiCallPhoneHeaderRow * 2.5f;
    const float left = row.left + 73, space = maximum(0.f, right - kTitleChevron - 8 - left);
    return {left, row.top, left + (room ? space : minimum(s.title_width, space)), row.bottom};
}
// The header's right-hand buttons as laid out while shown (the hidden header fades and slides with these places).
void header_buttons(const UiCallScene& s, UiRect* chat, UiRect* invite, UiRect* route) noexcept {
    const UiRect row = header_row(s);
    const float y = (row.top + row.bottom) * .5f;
    float x = row.right - 32;
    const auto place = [&](UiRect* out, bool shown) noexcept {
        *out = {};
        if (!shown) return;
        *out = centered(x, y, kUiCallPhoneHeaderRow, kUiCallPhoneHeaderRow);
        x -= kUiCallPhoneHeaderRow;
    };
    place(chat, !preview(s) && s.chat_available);
    place(invite, s.invite);
    place(route, !preview(s) && s.route);
}
// The drawer's buttons in their order (four without the soundboard).
u32 drawer_order(const UiCallScene& s, UiCallControl (&order)[5]) noexcept {
    u32 count = 0;
    order[count++] = UiCallControl::camera;
    order[count++] = UiCallControl::mute;
    order[count++] = UiCallControl::screen_share;
    if (s.soundboard_available) order[count++] = UiCallControl::soundboard;
    order[count++] = UiCallControl::disconnect;
    return count;
}
// A drawer button's place: spread across the drawer, 16 inside it, 16 under its top.
UiRect drawer_button(const UiCallScene& s, u32 index, u32 count) noexcept {
    const float top = s.bar.top + kUiCallPhoneDrawerPad, left = s.bar.left + kUiCallPhoneDrawerPad,
                end = s.bar.right - kUiCallPhoneDrawerPad;
    const float l = left + (end - left - kUiCallPhoneButton) / static_cast<float>(count - 1) * static_cast<float>(index);
    return {l, top, l + kUiCallPhoneButton, top + kUiCallPhoneButton};
}
// Discord's "Add people to Voice Chat" row (content.invite_nudge): the lowered drawer's width, centred, over the
// drawer, moving with it; none while the drawer is raised.
constexpr float kNudgeHeight = 56, kNudgeGap = 16, kNudgePad = 12, kNudgeBox = 32, kNudgeArrow = 12, kNudgeArrowGap = 8;
constexpr Utf8View kNudgeTitle = utf8_literal("Add people to the voice chat"),
                   kNudgeDetail = utf8_literal("Invite people to the call");
UiRect nudge(const UiCallScene& s) noexcept {
    if (!s.invite_nudge || s.phone != UiCallPhone::call || s.drawer_rise > 0) return {};
    const UiRect& v = s.viewport;
    const float width = minimum(kUiCallPhoneDrawerWidth, ui_rect_width(v) - 2 * kUiCallPhoneEdge),
                middle = (v.left + v.right) * .5f, bottom = s.bar.top - kNudgeGap;
    return {middle - width * .5f, bottom - kNudgeHeight, middle + width * .5f, bottom};
}

// Discord's hang-up: the handset lying on its back (the call glyph turned three eighths of a turn).
inline constexpr float kHangUpTurn = 2.3561945f;
// Discord's mobile screen share: a phone with an arrow leaving it at its top right.
bool paint_share(UiPaint& p, const UiRect& glyph, const Color& color) noexcept {
    const float x = (glyph.left + glyph.right) * .5f, y = (glyph.top + glyph.bottom) * .5f;
    p.icon(UiIcon::smartphone, centered(x - 2, y, 24, 24), color)
        .use<ui_icon_paint_turned>(UiIcon::arrow_right, centered(x + 5, y - 4, 12, 12), color, -kHangUpTurn / 3);
    return p.ok();
}
// Your camera's zoom pill (UiCallZoom): on your own tile while it shows your camera's picture, centred 8 over its name
// pill (none where the name pill does not show or the pill does not fit), its stops kUiCallZoomStop wide after its pad.
inline bool zoom_shown(const UiCallScene& s, const UiCallParticipant& p) noexcept {
    return s.zoom_count && s.phone == UiCallPhone::call && p.self && p.stream == UiCallStream::none && video_ready(p);
}
UiRect zoom_pill(const UiCallScene& s, const UiCallTile& tile, const UiCallParticipant& p) noexcept {
    const UiRect name = zoom_shown(s, p) ? pill(s, tile, p) : UiRect{};
    if (!ui_rect_has_area(name)) return {};
    const UiRect r = plate(tile, p);
    const float width = 2 * kUiCallZoomPad + static_cast<float>(s.zoom_count) * kUiCallZoomStop,
                middle = (r.left + r.right) * .5f, bottom = name.top - kUiCallZoomGap;
    if (width > ui_rect_width(r) - 16 || bottom - kUiCallZoomPill < r.top + kUiCallZoomGap) return {};
    return {middle - width * .5f, bottom - kUiCallZoomPill, middle + width * .5f, bottom};
}
inline UiRect zoom_stop(const UiRect& pill, u32 index) noexcept {
    const float left = pill.left + kUiCallZoomPad + static_cast<float>(index) * kUiCallZoomStop;
    return {left, pill.top, left + kUiCallZoomStop, pill.bottom};
}
// Your own tile while it shows your camera, or null.
const UiCallTile* zoom_tile(const UiCallScene& s) noexcept {
    for (u32 i = 0; i < s.tile_count; ++i)
        if (zoom_shown(s, *ui_call_tile_participant(s, s.tiles[i]))) return &s.tiles[i];
    return nullptr;
}
} // namespace

float ui_call_phone_preview_height(u32 count, float window) noexcept {
    return count ? window * kUiCallPhonePreviewShare
                 : kUiCallPhonePreviewPad + kUiCallPhoneHeaderRow + kUiCallPhoneEmptyBody + kUiCallPhoneDrawer;
}

void ui_call_phone_drawer_rests(const UiRect& viewport, float* mid, float* top) noexcept {
    const float height = maximum(0.f, ui_rect_height(viewport));
    *top = maximum(0.f, height - kUiCallPhoneDrawer);
    *mid = clamp_value(height * kDrawerMiddle - kUiCallPhoneDrawer, 0.f, *top);
}

u32 ui_call_zoom_stops(float min, float max, float (&stops)[kUiCallZoomStops]) noexcept {
    if (!(min > 0 && max > min)) return 0;
    u32 count = 0;
    if (min < 1 - kUiCallZoomNear) stops[count++] = min;
    if (min <= 1 && max >= 1) stops[count++] = 1;
    if (max >= 2) stops[count++] = 2;
    return count;
}

u32 ui_call_zoom_active(const float* stops, u32 count, float ratio) noexcept {
    u32 active = 0;
    for (u32 i = 0; i < count; ++i)
        if (stops[i] <= ratio + kUiCallZoomNear) active = i;
    return active;
}

Utf8View ui_call_zoom_label(float factor, bool live, char (&buffer)[kUiCallZoomLabelBytes]) noexcept {
    const u32 tenths = static_cast<u32>(clamp_value(factor, 0.f, 99.f) * 10 + .5f);
    u32 length = 0;
    if (tenths >= 100) buffer[length++] = static_cast<char>('0' + tenths / 100);
    if (tenths >= 10 || !live) buffer[length++] = static_cast<char>('0' + tenths / 10 % 10);
    if (tenths % 10) {
        buffer[length++] = '.';
        buffer[length++] = static_cast<char>('0' + tenths % 10);
    }
    buffer[length++] = '\xC3';
    buffer[length++] = '\x97';
    return {buffer, length};
}

float ui_call_zoom_pinch(float ratio, float scale, float min, float max) noexcept {
    return scale > 0 ? clamp_value(ratio * scale, min, max) : ratio;
}

namespace call_phone {

void layout(UiCallScene& s, const UiRect& v) noexcept {
    s.strip = s.group_title = s.rows_clip = {};
    reset_value(&s.search_field);
    for (auto& r : s.controls) reset_value(&r);
    for (auto& r : s.rows) r = {};
    for (auto& r : s.cards) r = {};
    s.drawer_scroll_max = 0;
    if (floating(s)) {
        // The floating tile: no header, drawer or controls; its one tile is the viewport at rest, else on its way
        // between its rest and the page's tile.
        s.header = s.bar = s.handle = {};
        const UiRect rest = ui_rect_has_area(s.floating_tile) ? s.floating_tile : v;
        const UiRect page = ui_rect_has_area(s.floating_from) ? s.floating_from : rest;
        const float t = s.floating_grow;
        s.stage = {lerp(rest.left, page.left, t), lerp(rest.top, page.top, t), lerp(rest.right, page.right, t),
                   lerp(rest.bottom, page.bottom, t)};
        s.raised = 0;
        return;
    }
    const bool before = preview(s);
    const float lift = before ? 0.f : s.header_lift;
    s.header = {v.left, v.top - lift,
                v.right, v.top + (before ? kUiCallPhonePreviewPad : 0.f) + kUiCallPhoneHeaderRow - lift};
    const float width = minimum(kUiCallPhoneDrawerWidth, ui_rect_width(v) - 2 * kUiCallPhoneEdge),
                middle = (v.left + v.right) * .5f;
    const UiRect rest{middle - width * .5f, v.bottom - kUiCallPhoneDrawer, middle + width * .5f, v.bottom};
    // Raised, the drawer widens to the page's edges by its middle rest; it follows its slide down while it hides.
    float mid = 0, top = 0;
    ui_call_phone_drawer_rests(v, &mid, &top);
    const float rise = before ? 0.f : minimum(s.drawer_rise, top), drop = before ? 0.f : s.drawer_drop;
    s.raised = mid > 0 ? minimum(1.f, rise / mid) : 0.f;
    s.bar = {lerp(rest.left, v.left, s.raised), rest.top - rise + drop, lerp(rest.right, v.right, s.raised),
             rest.bottom + drop};
    s.handle = {s.bar.left, s.bar.top, s.bar.right, s.bar.top + kUiCallPhoneDrawerPad};
    // Tiles: under the header and over the drawer (and the invite row) while they show; across the whole page while
    // they hide.
    const float floor = rest.top - (s.invite_nudge && !before ? kNudgeGap + kNudgeHeight : 0.f);
    s.stage = chrome(s) ? UiRect{v.left + kUiCallPhoneEdge,
                                 v.top + (before ? kUiCallPhonePreviewPad : 0.f) + kUiCallPhoneHeaderRow + kUiCallPhoneEdge,
                                 v.right - kUiCallPhoneEdge, floor - kUiCallPhoneEdge}
                        : ui_rect_shrink(v, kUiCallPhoneEdge);
    if (!chrome(s)) return;
    if (!header_covered(s)) {
        const UiRect row = header_row(s);
        control(s, UiCallControl::close) =
            centered(row.left + 32, (row.top + row.bottom) * .5f, kUiCallPhoneHeaderButton, kUiCallPhoneHeaderButton);
        header_buttons(s, &control(s, UiCallControl::chat), &control(s, UiCallControl::invite),
                       &control(s, UiCallControl::route));
        const UiRect name = title(s);
        control(s, UiCallControl::channel) = {name.left, row.top, name.right + 8 + kTitleChevron, row.bottom};
    }
    const float button_top = s.bar.top + kUiCallPhoneDrawerPad, button_bottom = button_top + kUiCallPhoneButton;
    const float left = s.bar.left + kUiCallPhoneDrawerPad, end = s.bar.right - kUiCallPhoneDrawerPad;
    if (before) {
        control(s, UiCallControl::mute) = {left, button_top, left + kUiCallPhoneButton, button_bottom};
        float join_right = end;
        if (s.chat_available) {
            control(s, UiCallControl::chat) = {end - kUiCallPhoneButton, button_top, end, button_bottom};
            join_right = end - kUiCallPhoneButton - kUiCallPhoneDrawerPad;
        }
        control(s, UiCallControl::join) = {left + kUiCallPhoneButton + kUiCallPhoneDrawerPad, button_top, join_right,
                                           button_bottom};
        return;
    }
    control(s, UiCallControl::drawer) = s.handle;
    UiCallControl order[5];
    const u32 count = drawer_order(s, order);
    for (u32 i = 0; i < count; ++i) control(s, order[i]) = drawer_button(s, i, count);
    control(s, UiCallControl::invite_nudge) = nudge(s);
    if (rise <= 0) return;
    // The rows, in cards, 24 under the buttons; seen from 8 under them; scrolled once the drawer reaches the top.
    s.rows_clip = {s.bar.left, s.bar.top + kRowsClip, s.bar.right, v.bottom};
    const float x0 = s.bar.left + kUiTouchCardMargin, x1 = s.bar.right - kUiTouchCardMargin;
    const float origin = s.bar.top + kRowsTop;
    float y = origin;
    i32 card = -1;
    for (u32 i = 0; i < kUiCallDrawerRows; ++i) {
        if (!(s.drawer_rows & (1u << i))) continue;
        if (kRowCard[i] != card) {
            if (card >= 0) y += kUiTouchCardGap;
            card = kRowCard[i];
            if (card == 1) {
                s.group_title = {x0, y, x1, y + kUiTouchLabelLine};
                y += kUiTouchLabelLine + kUiTouchGroupGap;
            }
            s.cards[card] = {x0, y, x1, y};
        }
        const float height = kRows[i].detail.bytes ? kUiTouchRowTallHeight : kUiTouchRowHeight;
        s.rows[i] = {x0, y, x1, y + height};
        y += height;
        s.cards[card].bottom = y;
    }
    s.drawer_scroll_max = rise >= top - .5f ? maximum(0.f, y + kUiTouchSheetPadding - v.bottom) : 0.f;
    const float scroll = minimum(s.drawer_scroll, s.drawer_scroll_max);
    s.drawer_scroll = scroll;
    s.group_title.top -= scroll, s.group_title.bottom -= scroll;
    for (auto& c : s.cards) c.top -= scroll, c.bottom -= scroll;
    for (u32 i = 0; i < kUiCallDrawerRows; ++i) {
        if (!ui_rect_has_area(s.rows[i])) continue;
        s.rows[i].top -= scroll, s.rows[i].bottom -= scroll;
        const UiRect shown = ui_rect_intersection(s.rows[i], s.rows_clip);
        if (ui_rect_has_area(shown)) control(s, row_control(i)) = shown;
    }
}

void place_tiles(UiCallScene& s) noexcept {
    const u32 count = s.participant_count;
    s.tile_count = 0;
    s.content_height = s.strip_content_width = 0;
    const UiRect area = s.stage;
    if (floating(s)) {
        // The floating tile shows one participant: the host's choice (Discord's computePIPParticipantToShow), else
        // the first.
        u32 shown = 0;
        while (shown < count && s.participants[shown].user_id != s.focus_user) ++shown;
        if (shown == count) shown = 0;
        s.focus_user = 0;
        if (count && ui_rect_has_area(area))
            s.tiles[s.tile_count++] = {s.participants[shown].user_id, area, area, area, area, static_cast<u16>(shown),
                                       false, false};
        return;
    }
    s.focus_user = 0;
    if (!count || !ui_rect_has_area(area)) return;
    const float w = ui_rect_width(area), h = ui_rect_height(area), g = kUiCallPhoneTileGap;
    // One: a square; two: stacked; more: two columns of squares (up to four sharing the height), an odd last one across
    // both.
    const u32 columns = count <= 2 ? 1 : 2, rows = (count + columns - 1) / columns;
    const float cell = columns == 1 ? w : (w - g) * .5f;
    const float share = (h - g * static_cast<float>(rows - 1)) / static_cast<float>(rows);
    const float height = count == 1 ? minimum(w, h) : count <= 4 ? minimum(cell, share) : cell;
    const float across = count == 1 ? minimum(w, h) : w;
    const float content = height * static_cast<float>(rows) + g * static_cast<float>(rows - 1);
    const bool scrolls = content > h + .5f;
    s.scroll = scrolls ? clamp_value(s.scroll, 0.f, content - h) : 0;
    s.content_height = content;
    const float top = scrolls ? area.top - s.scroll : area.top + (h - content) * .5f;
    for (u32 i = 0; i < count; ++i) {
        const u32 row = i / columns, column = i % columns;
        const bool wide = columns == 1 || (i + 1 == count && count % 2);
        const float y = top + static_cast<float>(row) * (height + g);
        const float x = wide ? area.left + (w - across) * .5f : area.left + static_cast<float>(column) * (cell + g);
        const UiRect r{x, y, x + (wide ? across : cell), y + height};
        s.tiles[s.tile_count++] = {s.participants[i].user_id, r, r, r, area, static_cast<u16>(i), false, false};
    }
}

UiCallHit hit(const UiCallScene& s, float x, float y) noexcept {
    UiCallHit result{};
    for (u32 i = 1; i < kUiCallControlCount; ++i)
        if (ui_rect_contains(s.controls[i], x, y)) {
            result.control = static_cast<UiCallControl>(i);
            return result;
        }
    if (chrome(s) && ui_rect_contains(s.bar, x, y)) return result;
    // Your camera's zoom stops: the hit's user_id is the stop's index.
    if (const UiCallTile* tile = zoom_tile(s)) {
        const UiRect pill = zoom_pill(s, *tile, *ui_call_tile_participant(s, *tile));
        if (ui_rect_contains(ui_rect_intersection(pill, tiles_clip(s, *tile)), x, y)) {
            const float along = x - pill.left - kUiCallZoomPad;
            result.control = UiCallControl::zoom;
            result.user_id = along > 0 ? minimum<u32>(static_cast<u32>(along / kUiCallZoomStop), s.zoom_count - 1) : 0;
            return result;
        }
    }
    for (u32 i = 0; i < s.tile_count; ++i)
        if (ui_rect_contains(ui_rect_intersection(s.tiles[i].display, tiles_clip(s, s.tiles[i])), x, y)) {
            result.user_id = s.tiles[i].user_id;
            break;
        }
    return result;
}

bool zoom_tile_contains(const UiCallScene& s, float x, float y) noexcept {
    const UiCallTile* tile = zoom_tile(s);
    return tile && !(chrome(s) && ui_rect_contains(s.bar, x, y)) &&
           ui_rect_contains(ui_rect_intersection(tile->display, tiles_clip(s, *tile)), x, y);
}

bool tile_media(const UiCallScene& s, u32 index, UiCallTileMedia* output) noexcept {
    const auto& tile = s.tiles[index];
    const auto* p = ui_call_tile_participant(s, tile);
    const UiRect r = plate(tile, *p), clip = ui_rect_intersection(r, tiles_clip(s, tile));
    if (!ui_rect_has_area(clip)) return false;
    const float radius = corner(s) - inset(*p);
    *output = {tile.user_id, 0, {}, clip, avatar(s, tile, *p), r, radius, {}, false};
    if (video_ready(*p)) {
        output->video_ssrc = p->video_ssrc;
        output->video = ui_call_video_fit(r, p->video_width, p->video_height, p->stream == UiCallStream::none);
    } else if (p->stream != UiCallStream::none && p->stream != UiCallStream::ended && media_asset_key_valid(p->preview)) {
        output->avatar = {};
        output->preview = p->preview;
        output->dim = p->stream != UiCallStream::available;
    }
    return true;
}

bool paint(const UiCallScene& s, const Theme& theme, PaintStream* stream) noexcept {
    UiPaint p{stream, theme};
    const UiRect& v = s.viewport;
    // The panel: black (the voice preview's sheet the touch ground on a gradient theme), its top corners rounded
    // before joining (a rounded plate run past the bottom, clipped), its surface on under the system bars
    // (UiCallScene::bars_top, bars_bottom).
    const UiRect page{v.left, v.top - s.bars_top, v.right, v.bottom + s.bars_bottom};
    p.clip(page);
    if (preview(s) && ui_background_active(theme))
        p.use<ui_touch_ground_paint>(UiRect{v.left, v.top, v.right, page.bottom + kUiCallPhonePreviewRadius}, theme,
                                     kUiCallPhonePreviewRadius);
    else if (preview(s))
        p.rounded({v.left, v.top, v.right, page.bottom + kUiCallPhonePreviewRadius}, theme.base_lowest,
                  kUiCallPhonePreviewRadius);
    else if (!floating(s)) p.fill(page, theme.base_lowest);
    else if (s.floating_shade > 0)
        p.fill(page, faded(theme.base_lowest, s.floating_shade)); // the page's backdrop while the tile morphs
    Color black = theme.tokens.overlay.media;
    black.alpha = 1;
    for (u32 i = 0; p && i < s.tile_count; ++i) {
        const auto& tile = s.tiles[i];
        const auto* who = ui_call_tile_participant(s, tile);
        if (!ui_rect_intersects(tile.display, tile.clip)) continue;
        const UiRect r = plate(tile, *who);
        const float radius = corner(s) - inset(*who);
        p.clip(tiles_clip(s, tile));
        if (video_ready(*who) || who->stream != UiCallStream::none) {
            p.rounded(r, black, radius);
            // Your own stream's card: Discord's is its tile grey at 40% over its black page (#121215); the subtle
            // fill of the dark theme gives #141414 in every theme.
            if (own_stream(*who)) p.rounded(r, kDefaultTheme.tokens.fill.subtle, radius);
        } else {
            // The avatar's dominant colour (Discord's useUserTileBackground), else the theme's tile; under the avatar a
            // black 30% disc, or the identity colour that the initials sit on.
            const Color fill = who->tile_tinted ? color_from_rgb24(who->tile_rgb) : theme.interactive;
            const UiRect a = avatar(s, tile, *who);
            p.rounded(r, fill, radius)
                .rounded(a, who->has_avatar ? Color{0, 0, 0, .3f} : ui_call_identity_color(theme, who->user_id),
                         ui_rect_width(a) * .5f);
        }
        p.unclip();
    }
    return p.end();
}

bool paint_foreground(const UiCallScene& s, const Theme& theme, PaintStream* stream) noexcept {
    UiPaint p{stream, theme};
    p.clip(s.viewport);
    const Color danger = ui_icon_role_color(theme, UiIconRole::danger);
    const Color light = kDefaultTheme.text_primary; // pills sit on a dark scrim
    Color black = theme.tokens.overlay.media;
    black.alpha = 1;
    for (u32 i = 0; p && i < s.tile_count; ++i) {
        const auto& tile = s.tiles[i];
        const auto* who = ui_call_tile_participant(s, tile);
        if (!ui_rect_intersects(tile.display, tile.clip)) continue;
        p.clip(tiles_clip(s, tile));
        // Speaking: a ring at the tile's edge with a black gap inside it, both grown in with the ring.
        const float radius = corner(s);
        if (const float grown = ring(*who); grown > 0) {
            const float width = kUiCallPhoneRing * grown;
            p.rounded_border(tile.display, Color{}, theme.tokens.accent.success, radius, width)
                .rounded_border(ui_rect_shrink(tile.display, width), Color{}, black, radius - width,
                                kUiCallPhoneRingGap * grown);
        }
        // Your own floating tile: a 2 white 30% border inside its edge.
        if (floating(s) && who->self && s.floating_grow < 1)
            p.rounded_border(tile.display, Color{}, Color{1, 1, 1, .3f * (1 - s.floating_grow)}, radius,
                             kUiCallPhoneFloatingBorder);
        const UiRect name = pill(s, tile, *who);
        if (ui_rect_has_area(name)) {
            const float a = chrome_alpha(s);
            p.rounded(name, faded(theme.tokens.overlay.scrim, a), 8);
            float x = name.left + kPillPad;
            const float y = (name.top + name.bottom) * .5f;
            if (who->deafened) {
                p.icon(UiIcon::headphones_off, {x, y - kPillIcon * .5f, x + kPillIcon, y + kPillIcon * .5f},
                       faded(danger, a));
                x += kPillIcon + 4;
            }
            if (who->muted)
                p.icon(UiIcon::mic_off, {x, y - kPillIcon * .5f, x + kPillIcon, y + kPillIcon * .5f}, faded(danger, a));
        }
        // Your camera's zoom pill: black at 35%, its labels are text.
        if (const UiRect zoom = zoom_pill(s, tile, *who); ui_rect_has_area(zoom))
            p.rounded(zoom, Color{0, 0, 0, .35f * chrome_alpha(s)}, kUiCallZoomPill * .5f);
        p.unclip();
    }
    if (!chrome_drawn(s)) return p.end();
    // The header at its opacity (fading out once hidden, as it slides up); Discord's drawer slides away unfaded.
    float alpha = chrome_alpha(s);
    Color ink = faded(theme.text_primary, alpha);
    // Header: the chevron, the title's chevron, then the route (a white square while the speaker plays), invite, chat.
    if (!header_covered(s)) {
        const UiRect name = title(s), row = header_row(s);
        const float row_y = (row.top + row.bottom) * .5f;
        UiRect chat{}, invite{}, route{};
        header_buttons(s, &chat, &invite, &route);
        p.icon(UiIcon::chevron_down, centered(row.left + 32, row_y, 24, 24), ink)
            .icon(UiIcon::chevron_right, centered(name.right + 8 + kTitleChevron * .5f, row_y, kTitleChevron, kTitleChevron),
                  ink);
        if (ui_rect_has_area(route)) {
            const bool speaker = s.route_icon == UiIcon::speaker;
            const UiRect square =
                centered((route.left + route.right) * .5f, row_y, kUiCallPhoneRouteSquare, kUiCallPhoneRouteSquare);
            if (speaker) p.rounded(square, faded(light, alpha), 8);
            p.icon(s.route_icon, ui_rect_shrink(square, 6), speaker ? faded(black, alpha) : ink);
        }
        if (ui_rect_has_area(invite))
            p.icon(UiIcon::user_plus, centered((invite.left + invite.right) * .5f, row_y, 24, 24), ink);
        if (ui_rect_has_area(chat))
            p.icon(UiIcon::message_text, centered((chat.left + chat.right) * .5f, row_y, 24, 24), ink);
    }
    // The drawer: the sheet's colour before joining, the tile colour in a call (going black as it rises), a 1 border,
    // the handle.
    alpha = 1;
    ink = theme.text_primary;
    // The invite row (always in dark colours): no fill of its own (Discord's blur over the black page), its white glyph
    // and a chevron; pressed, the pressed fill.
    if (const UiRect row = nudge(s); ui_rect_has_area(row)) {
        const float cy = (row.top + row.bottom) * .5f;
        if (s.pressed == UiCallControl::invite_nudge) p.rounded(row, kDefaultTheme.tokens.state.pressed, 8);
        p.icon(UiIcon::user_plus, centered(row.left + kNudgePad + kNudgeBox * .5f, cy, 24, 24), light)
            .icon(UiIcon::chevron_right,
                  centered(row.right - kNudgePad - kNudgeArrowGap - kNudgeArrow * .5f, cy, 16, 16),
                  kDefaultTheme.tokens.text.muted);
    }
    const UiRect& bar = s.bar;
    // The preview's drawer is a table card on a gradient theme, which shows the theme through it.
    const Color fill = !preview(s) ? ui_theme_color_mix(theme.interactive, theme.base_lowest, s.raised)
                       : ui_background_active(theme) ? ui_touch_table_colors(theme).card
                                                     : theme.surface;
    p.rounded_border(bar, faded(fill, alpha), faded(theme.tokens.border.subtle, alpha * (1 - s.raised)),
                     lerp(kUiCallPhoneDrawerRadius, kUiTouchSheetRadius, s.raised), 1)
        .rounded(centered((bar.left + bar.right) * .5f, bar.top + 10, kUiCallPhoneHandleWidth, 4),
                 faded(theme.tokens.text.muted, alpha), 2);
    // The raised drawer's rows: cards, dividers, glyphs, switches and chevrons (touch_table.hpp).
    if (ui_rect_has_area(s.rows_clip)) {
        const auto colors = ui_touch_table_colors(theme);
        UiSettingsTokens tokens; // the switches' colours
        ui_settings_fill_tokens(theme, &tokens);
        p.clip(s.rows_clip);
        for (const auto& card : s.cards)
            if (ui_rect_has_area(card)) p.rounded(card, faded(colors.card, alpha), kUiTouchCardRadius);
        for (u32 i = 0; p && i < kUiCallDrawerRows; ++i) {
            const UiRect r = s.rows[i];
            if (!ui_rect_has_area(r)) continue;
            const float h = ui_rect_height(r), cy = (r.top + r.bottom) * .5f;
            if (r.top > s.cards[kRowCard[i]].top + .5f)
                p.fill({r.left + kUiTouchRowLabelInset, r.top, r.right, r.top + kUiTouchRowDivider},
                       faded(colors.divider, alpha));
            if (kRows[i].glyph)
                p.icon(kRows[i].icon,
                       centered(r.left + kUiTouchRowPadding + kUiTouchRowIconBox * .5f, cy, kUiTouchRowIconGlyph,
                                kUiTouchRowIconGlyph),
                       ink);
            const float end = r.right - ui_touch_row_inset(h, kRows[i].toggle ? kUiTouchSwitchHeight : kUiTouchRowIconGlyph);
            if (kRows[i].chevron)
                p.icon(UiIcon::chevron_right, {end - kUiTouchRowIconGlyph, cy - 12, end, cy + 12},
                       faded(colors.muted, alpha));
            if (kRows[i].toggle) {
                const bool on = (s.drawer_on & (1u << i)) != 0;
                const float radius = kUiTouchSwitchHeight * .5f;
                p.use<ui_touch_switch_paint>(tokens, UiRect{end - kUiTouchSwitchWidth, cy - radius, end, cy + radius},
                                             on, ui_touch_switch_elapsed(s.drawer_flip, 1u << i, on),
                                             s.drawer_flip.reduced, alpha, false);
            }
        }
        p.unclip();
    }
    const auto pressed = [&](UiCallControl c) noexcept {
        return s.pressed == c;
    };
    UiCallControl order[5];
    const u32 count = preview(s) ? 0 : drawer_order(s, order);
    UiRect places[kUiCallControlCount]{};
    for (u32 i = 0; i < count; ++i) places[static_cast<u32>(order[i])] = drawer_button(s, i, count);
    constexpr UiCallControl kPreviewDrawn[]{UiCallControl::mute, UiCallControl::join, UiCallControl::chat};
    if (preview(s))
        for (const auto c : kPreviewDrawn)
            places[static_cast<u32>(c)] = control(s, c);
    constexpr UiCallControl kDrawn[]{UiCallControl::camera,     UiCallControl::mute, UiCallControl::screen_share,
                                     UiCallControl::soundboard, UiCallControl::disconnect, UiCallControl::join,
                                     UiCallControl::chat};
    for (const auto c : kDrawn) {
        const UiRect r = places[static_cast<u32>(c)];
        if (!ui_rect_has_area(r)) continue;
        const bool enabled = ui_call_control_enabled(s, c), active = ui_call_control_active(s, c);
        const UiRect glyph = ui_rect_centered(r, 24);
        Color color = enabled ? ink : faded(theme.text_secondary, .45f * alpha);
        UiIcon icon = UiIcon::close;
        switch (c) {
        case UiCallControl::camera:
            icon = active ? UiIcon::video : UiIcon::video_off;
            break;
        case UiCallControl::mute:
            icon = active ? UiIcon::mic_off : UiIcon::mic;
            if (active) {
                // Muted: Discord's red tint, its 1 border and a red glyph.
                const Color tint = faded(theme.tokens.accent.danger, .12f * alpha);
                p.rounded(r, tint, kUiCallPhoneButtonRadius)
                    .rounded_border(r, Color{}, tint, kUiCallPhoneButtonRadius, 1);
                color = faded(danger, alpha);
            }
            break;
        case UiCallControl::screen_share:
            if (pressed(c))
                p.rounded(r, faded(theme.tokens.state.pressed, alpha), kUiCallPhoneButtonRadius);
            if (!paint_share(p, glyph,
                             active ? faded(ui_icon_role_color(theme, UiIconRole::success), alpha) : color))
                return false;
            continue;
        case UiCallControl::soundboard:
            icon = UiIcon::megaphone;
            if (active) color = faded(ui_icon_role_color(theme, UiIconRole::accent), alpha);
            break;
        case UiCallControl::disconnect:
            p.rounded(r, faded(call_stage::shaded(theme.tokens.accent.danger, false, pressed(c)), alpha),
                      kUiCallPhoneButtonRadius)
                .use<ui_icon_paint_turned>(UiIcon::phone, glyph, faded(theme.tokens.text.on_accent, alpha),
                                           kHangUpTurn);
            continue;
        case UiCallControl::join:
            p.rounded(r, call_stage::shaded(theme.tokens.accent.success, false, pressed(c)), kUiCallPhoneButtonRadius);
            continue; // its label is text
        case UiCallControl::chat:
            icon = UiIcon::message_text;
            break;
        default: break;
        }
        if (pressed(c)) p.rounded(r, faded(theme.tokens.state.pressed, alpha), kUiCallPhoneButtonRadius);
        p.icon(icon, glyph, color);
    }
    return p.end();
}

bool text(const UiCallScene& s, const Theme& theme, UiTextOutput* out) noexcept {
    UiTextPen<UiTextClip::label> pen{out, s.widgets, s.viewport};
    const auto owner = s.owner.handle;
    const float alpha = chrome_alpha(s);
    if (chrome_drawn(s)) {
        if (!header_covered(s))
            pen(owner, {s.title, s.title_bytes}, title(s, true), faded(theme.tokens.text.normal, alpha), kTitleStyle);
        if (const UiRect join = control(s, UiCallControl::join); ui_rect_has_area(join))
            pen(owner, s.stage_join ? utf8_literal("Join Stage") : utf8_literal("Join Voice"), join,
                theme.tokens.text.on_accent, kLabelStyle, ui_text_center);
        // The invite row's title over its line (Discord's dark text-strong and text-subtle).
        if (const UiRect row = nudge(s); ui_rect_has_area(row)) {
            const float left = row.left + kNudgePad + kNudgeBox + kNudgePad,
                        right = row.right - kNudgePad - 2 * kNudgeArrowGap - kNudgeArrow,
                        top = (row.top + row.bottom) * .5f - (kUiTouchLabelLine + 16) * .5f;
            pen(owner, kNudgeTitle, {left, top, right, top + kUiTouchLabelLine}, kDefaultTheme.text_primary, kRowStyle)(
                owner, kNudgeDetail, {left, top + kUiTouchLabelLine, right, top + kUiTouchLabelLine + 16},
                kDefaultTheme.tokens.text.muted, kTextStyleSizeCodeXs);
        }
    }
    if (preview(s) && !s.participant_count) {
        const float middle = (s.header.bottom + s.bar.top) * .5f;
        for (u32 i = 0; i < 2; ++i) {
            const float top = middle - kEmptyLine + kEmptyLine * static_cast<float>(i);
            pen(owner, kEmptyLines[i], {s.viewport.left + 16, top, s.viewport.right - 16, top + kEmptyLine},
                theme.tokens.text.normal, kBodyStyle, ui_text_center);
        }
    }
    if (ui_rect_has_area(s.rows_clip)) {
        const auto colors = ui_touch_table_colors(theme);
        if (ui_rect_has_area(s.group_title))
            pen.in(s.rows_clip)(owner, kGroupTitle, s.group_title, faded(colors.muted, alpha), kRowStyle);
        for (u32 i = 0; pen.ok() && i < kUiCallDrawerRows; ++i) {
            const UiRect r = s.rows[i];
            if (!ui_rect_has_area(r)) continue;
            const float left = r.left + (kRows[i].glyph ? kUiTouchRowLabelInset : kUiTouchRowPadding + 4);
            const float right = r.right - (kRows[i].toggle ? kUiTouchSwitchWidth + 2 * kUiTouchRowPadding
                                           : kRows[i].chevron ? kUiTouchRowIconGlyph + 2 * kUiTouchRowPadding
                                                              : kUiTouchRowPadding);
            const float h = ui_rect_height(r);
            if (kRows[i].detail.bytes) {
                const float top = r.top + (h - kUiTouchLabelLine - kUiTouchSubLabelLine) * .5f;
                pen.in(s.rows_clip)(owner, kRows[i].label, {left, top, right, top + kUiTouchLabelLine},
                                    faded(colors.label, alpha), kRowStyle)(
                    owner, kRows[i].detail,
                    {left, top + kUiTouchLabelLine, right, top + kUiTouchLabelLine + kUiTouchSubLabelLine},
                    faded(colors.muted, alpha), kRowDetailStyle);
            } else
                pen.in(s.rows_clip)(owner, kRows[i].label, {left, r.top, right, r.bottom}, faded(colors.label, alpha),
                                    kRowStyle);
        }
    }
    const Color light = kDefaultTheme.text_primary;
    for (u32 i = 0; pen.ok() && i < s.tile_count; ++i) {
        const auto& tile = s.tiles[i];
        const auto* who = ui_call_tile_participant(s, tile);
        const UiRect clip = ui_rect_intersection(tile.display, tiles_clip(s, tile));
        const UiRect name = pill(s, tile, *who);
        if (ui_rect_has_area(name)) {
            const float icons = static_cast<float>(indicators(*who)) * (kPillIcon + 4);
            pen.in(ui_rect_intersection(clip, name))(owner, who->name.bytes ? who->name : utf8_literal("Unknown user"),
                                                     {name.left + kPillPad + icons, name.top, name.right - kPillPad + 2,
                                                      name.bottom},
                                                     faded(light, alpha), kLabelStyle, ui_text_center);
        }
        // The zoom's stops: the one in use yellow (Discord's #FFD60A), the others white.
        if (const UiRect zoom = zoom_pill(s, tile, *who); ui_rect_has_area(zoom))
            for (u32 stop = 0; pen.ok() && stop < s.zoom_count; ++stop)
                pen.in(ui_rect_intersection(clip, zoom))(
                    owner, {s.zoom_labels[stop], s.zoom_label_bytes[stop]}, zoom_stop(zoom, stop),
                    faded(stop == s.zoom_active ? Color{1, .839f, .039f, 1} : Color{1, 1, 1, 1}, alpha),
                    kTextStyleSizeCodeXs | text_style_bold, ui_text_center);
        if (own_stream(*who))
            pen.in(clip)(owner, who->paused ? kOwnStreamPaused : kOwnStreamLine,
                         ui_rect_shrink(plate(tile, *who), kOwnStreamPad), theme.tokens.overlay.text, kLabelStyle,
                         ui_text_wrap | ui_text_middle | ui_text_center);
        if (!video_ready(*who) && who->stream == UiCallStream::none && !who->has_avatar) {
            char storage[16];
            const auto initials =
                ui_admin_initials(who->name.bytes ? who->name : utf8_literal("?"), {storage, sizeof(storage)});
            const UiRect a = avatar(s, tile, *who);
            if (initials.bytes && ui_rect_intersects(a, clip) &&
                !ui_text_output_push_owned(out, {initials, s.owner, a, ui_rect_intersection(clip, a),
                                                 theme.tokens.text.on_accent, text_style_heading_2 | text_style_bold,
                                                 UiTextAlignment::center, UiTextAlignment::center,
                                                 TextWrapping::no_wrap, TextOverflow::clip}))
                pen.fail();
        }
    }
    return pen.ok();
}

Utf8View row_label(u32 row) noexcept { return row < kUiCallDrawerRows ? kRows[row].label : Utf8View{}; }

} // namespace call_phone
} // namespace maicord
#endif
