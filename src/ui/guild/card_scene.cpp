#include "maicord/ui/guild/card_scene.hpp"
#include "maicord/ui/theme/background_color_math.hpp"
#include "maicord/ui/kit/scene_kit.hpp"
#include "maicord/ui/text/style.hpp"
#include "maicord/core/decimal.hpp"
#include "maicord/core/hash.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/text_bank.hpp"
#include "maicord/core/time.hpp"
#include "maicord/core/utf.hpp"
#include "maicord/media/core/asset.hpp"
#include "maicord/ui/text/measure_cache.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/ui/controls/settings_tokens.hpp"
#endif

namespace maicord {
namespace {
constexpr float kW = kUiGuildCardWidth, kP = kUiGuildCardPadding, kRadius = 16, kSlide = 8;
constexpr float kGame = 26, kGameGap = 4, kGameEdge = 1, kGameRadius = 4, kGameNameGap = 8;
// The picture under "+N" shows through the official 72% black scrim.
constexpr float kGamesMoreShow = .28f;
// A busy game's marker: a 14 DIP disc around a 10 DIP flame.
constexpr float kGameMarker = 14, kGameFlame = 10;
// A trait's emoji: 16 DIPs, 4 before its label.
constexpr float kEmoji = 16, kEmojiGap = 4;
// The icon sits in a 70 DIP ring plate overlapping the banner by 34, as the official card's avatar container.
constexpr float kRing = 3, kIconTop = kUiGuildCardBanner - 34 + kRing;
constexpr float kNameHeight = 20, kLine = 18, kButton = 32;
// The server badge, and the tag chip (the author line's chiplet).
constexpr float kServerBadge = 18, kChip = 16, kChipPadding = 4, kChipBadge = 14, kChipContent = 70;
// Trait chips: 4 DIPs of padding over a 14/18 label, 8 at the sides, a 1 DIP border.
constexpr float kTrait = 28, kTraitInset = 9;
constexpr u32 kDescriptionLines = 5;
// heading-md/semibold name, text-sm details and traits, text-xs/semibold tag.
constexpr u32 kNameStyle = text_style_bold, kInfoStyle = kTextStyleSizeCodeSm,
              kTagStyle = kTextStyleSizeCodeXs | text_style_bold;
constexpr UiHoverCardMotion kEntrance{{kUiGuildCardEntranceMs, UiMotionCurve::spring}, 0x4743'4152'4400'0001ull};
constexpr u64 kMeasureSource = 0x4743415244ull; // "GCARD"

// Measured size of text in a box width wide (wrapping unless single).
UiSize measure(UiTextMeasureCache* cache, const Utf8View& text, u32 style, float width, bool single, u16 item) noexcept {
    const float estimate = static_cast<float>(text.bytes) * (style & text_style_subtext ? 6.5f : 7.5f);
    UiSize size{single ? minimum(width, estimate) : width,
                single ? kLine : kLine * static_cast<float>(static_cast<u32>(estimate / maximum(width, 1.f)) + 1)};
    if (!cache || !text.bytes) return text.bytes ? size : UiSize{};
    UiTextMeasureValue value{};
    const TextStyleSpan span{0, text.bytes, style};
    if (ui_text_measure_cache_measure(
            cache, {{kMeasureSource, hash64_words(kHash64Seed, text.data, text.bytes), 0, static_cast<u16>(style), item},
                    text,
                    {&span, 1},
                    {width, 4096},
                    single},
            &value)
            .ok())
        size = value.size;
    return size;
}
UiRect offset(UiRect r, float dx, float dy) noexcept {
    return ui_rect_has_area(r) ? UiRect{r.left + dx, r.top + dy, r.right + dx, r.bottom + dy} : UiRect{};
}
// "Est. Mar 2021" from the guild snowflake (UTC month).
u32 established(u64 guild_id, char* output) noexcept {
    if (!guild_id) return 0;
    const u64 unix_ms = (guild_id >> 22) + kSnowflakeEpochMilliseconds;
    const CivilDate date = civil_date_from_days(static_cast<i64>(unix_ms / 86'400'000ull));
    const u32 month = date.month;
    const u64 year = static_cast<u64>(date.year);
    static constexpr char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    copy_bytes(output, "Est. ", 5);
    copy_bytes(output + 5, months + (month - 1) * 3, 3);
    output[8] = ' ';
    return 9 + decimal_write(output + 9, year);
}
// Settled card beside the anchor (the tag chip): right of it when it fits,
// else left; top-aligned with it and kept inside the viewport.
UiRect place(UiRect anchor, UiRect viewport, float height) noexcept {
    float left = anchor.right + kUiGuildCardGap;
    if (left + kW > viewport.right - kUiGuildCardGap) left = anchor.left - kUiGuildCardGap - kW;
    left = maximum(viewport.left + kUiGuildCardGap, minimum(left, viewport.right - kUiGuildCardGap - kW));
    float top = anchor.top - 8;
    top = minimum(top, viewport.bottom - kUiGuildCardGap - height);
    top = maximum(viewport.top + kUiGuildCardGap, top);
    return {left, top, left + kW, top + height};
}
float whole(float width) noexcept { return static_cast<float>(static_cast<u32>(width + .999f)); }
bool trait_has_emoji(const UiGuildCardScene& s, u32 i) noexcept {
    return s.trait_emoji_bytes[i] || media_asset_key_valid(s.trait_emoji_keys[i]);
}
// A trait chip's emoji square at the start of its padding, panel-relative.
UiRect trait_emoji_square(const UiGuildCardScene& s, u32 i) noexcept {
    const auto& r = s.traits[i];
    const float cy = (r.top + r.bottom) * .5f;
    return {r.left + kTraitInset, cy - kEmoji * .5f, r.left + kTraitInset + kEmoji, cy + kEmoji * .5f};
}
// The name, then the server badge and the tag chip, centred on one line; the name ellipsizes to leave them room.
float layout_name_line(UiGuildCardScene& s, UiTextMeasureCache* cache, float y) noexcept {
    const float content = kW - 2 * kP, cy = y + kNameHeight * .5f;
    float chip = 0;
    if (s.tag_bytes) {
        const float label = measure(cache, {s.tag, s.tag_bytes}, kTagStyle, kChipContent, true, 1).width;
        chip = minimum(kChipContent, kChipBadge + 2 + whole(label)) + 2 * kChipPadding;
    }
    const bool badge = s.server_badge_kind != UiGuildCardBadge::none;
    const float trailing = (badge ? kServerBadge + 4 : 0) + (chip > 0 ? chip + 4 : 0);
    const float name = whole(measure(cache, {s.name_text, s.name_bytes}, kNameStyle, content, true, 10).width);
    s.name = {kP, y, kP + maximum(0.f, minimum(name, content - trailing)), y + kNameHeight};
    float x = s.name.right + 4;
    if (badge) {
        s.server_badge = {x, cy - kServerBadge * .5f, x + kServerBadge, cy + kServerBadge * .5f};
        x = s.server_badge.right + 4;
    }
    if (chip > 0) {
        s.tag_chip = {x, cy - kChip * .5f, x + chip, cy + kChip * .5f};
        s.tag_badge = {x + kChipPadding, cy - kChipBadge * .5f, x + kChipPadding + kChipBadge, cy + kChipBadge * .5f};
        s.tag_text = {s.tag_badge.right + 2, s.tag_chip.top, s.tag_chip.right - kChipPadding, s.tag_chip.bottom};
    }
    return y + kNameHeight;
}
u32 more_label(char* output, u32 count) noexcept {
    output[0] = '+';
    output[1] = ' ';
    const u32 bytes = 2 + decimal_write(output + 2, count);
    copy_bytes(output + bytes, " more", 5);
    return bytes + 5;
}
// Trait chips wrap at most kUiGuildCardTraitLines lines; the traits that do not fit fold into "+ N more".
float layout_traits(UiGuildCardScene& s, UiTextMeasureCache* cache, float y) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    // The tag sheet's chips wrap in its width (UiGuildTagSheet::width), the popout's in its own.
    const float w = s.tag_sheet.active ? s.tag_sheet.width : kW, content = w - 2 * kP;
#else
    const float w = kW, content = w - 2 * kP;
#endif
    const u32 style = kInfoStyle;
    float widths[kUiGuildCardTraits];
    // A chip holds its emoji (16 DIPs and 4 before the label) and its label.
    for (u32 i = 0; i < s.trait_count; ++i) {
        const float emoji = trait_has_emoji(s, i) ? kEmoji + kEmojiGap : 0;
        widths[i] = minimum(content, whole(measure(cache, {s.trait_text[i], s.trait_bytes[i]}, style,
                                                   content - 2 * kTraitInset - emoji, true, static_cast<u16>(4 + i))
                                               .width) +
                                         emoji + 2 * kTraitInset);
    }
    // The official list reserves room for the widest label it could show ("+ 1N more" for N traits).
    char reserve[16];
    const float reserved =
        whole(measure(cache, {reserve, more_label(reserve, 10 + s.trait_count)}, style, content, true, 11).width) +
        2 * kTraitInset;
    s.visible_traits = ui_guild_card_visible_traits(widths, s.trait_count, reserved, content, kUiGuildCardTraitLines);
    const u32 hidden = s.trait_count - s.visible_traits;
    if (hidden) {
        s.overflow_bytes = more_label(s.overflow_text, hidden);
        // The tooltip's chips: one line per folded trait, a Unicode emoji leading its label.
        for (u32 i = s.visible_traits; i < s.trait_count; ++i) {
            if (s.overflow_hint_bytes) s.overflow_hint[s.overflow_hint_bytes++] = '\n';
            if (s.trait_emoji_bytes[i]) {
                copy_bytes(s.overflow_hint + s.overflow_hint_bytes, s.trait_emoji[i], s.trait_emoji_bytes[i]);
                s.overflow_hint_bytes += s.trait_emoji_bytes[i];
                s.overflow_hint[s.overflow_hint_bytes++] = ' ';
            }
            copy_bytes(s.overflow_hint + s.overflow_hint_bytes, s.trait_text[i], s.trait_bytes[i]);
            s.overflow_hint_bytes += s.trait_bytes[i];
        }
    }
    // The shown chips and the overflow chip wrap like the official flex row.
    float x = kP;
    const auto place_chip = [&](float width) noexcept {
        if (x > kP && x + width > w - kP) {
            x = kP;
            y += kTrait + kUiGuildCardTraitGap;
        }
        const UiRect r{x, y, x + width, y + kTrait};
        x += width + kUiGuildCardTraitGap;
        return r;
    };
    for (u32 i = 0; i < s.visible_traits; ++i) s.traits[i] = place_chip(widths[i]);
    if (hidden)
        s.overflow = place_chip(minimum(
            content, whole(measure(cache, {s.overflow_text, s.overflow_bytes}, style, content, true, 12).width) +
                         2 * kTraitInset));
    return y + kTrait;
}
// The line a refused or failed profile gives (a touch sheet is tapped, a popout clicked).
Utf8View status_message(UiGuildCardPhase phase, bool tap) noexcept {
    return phase == UiGuildCardPhase::private_profile ? utf8_literal("The server limits who can see this profile.")
           : tap ? utf8_literal("Unable to load server profile. Tap to try again.")
                 : utf8_literal("Unable to load server profile. Click to try again.");
}
// Everything panel-relative after the icon starts empty: name to status_text (the traits among them).
void clear_header(UiGuildCardScene& s) noexcept {
    clear_bytes(&s.name, static_cast<u32>(__builtin_offsetof(UiGuildCardScene, status_text) + sizeof(UiRect) -
                                          __builtin_offsetof(UiGuildCardScene, name)));
}
// The header, the games row and what the layout counts.
void clear_content(UiGuildCardScene& s) noexcept {
    clear_header(s);
    clear_bytes(&s.games, static_cast<u32>(__builtin_offsetof(UiGuildCardScene, game_name) + sizeof(UiRect) -
                                           __builtin_offsetof(UiGuildCardScene, games)));
    s.visible_traits = s.overflow_bytes = s.overflow_hint_bytes = s.games_more_bytes = 0;
}
// A profile that is not ready, under the icon's plate at `y`: a loading one holds a spinner's room, a refused or
// failed one a title and its status line. Returns the content's height.
float layout_status(UiGuildCardScene& s, UiTextMeasureCache* cache, float y, float width, bool tap) noexcept {
    if (s.phase == UiGuildCardPhase::loading) {
        s.status_icon = {width * .5f - 14, y + 8, width * .5f + 14, y + 36};
        return y + 52;
    }
    s.status_title = {kP, y, width - kP, y + kNameHeight};
    y += kNameHeight + 2;
    const float height = minimum(
        measure(cache, status_message(s.phase, tap), text_style_subtext, width - 2 * kP - 22, false, 9).height, kLine * 3);
    s.status_icon = {kP, y + 1, kP + 16, y + 17};
    s.status_text = {kP + 22, y, width - kP, y + maximum(kLine, height)};
    return s.status_text.bottom + kP;
}
// Online and member counts on the line at `y`: 8 DIP dots 4 before their labels, the two groups 8 apart.
void layout_counts(UiGuildCardScene& s, UiTextMeasureCache* cache, float y, float width, u32 style,
                   float line) noexcept {
    const float online = whole(measure(cache, {s.online_text, s.online_bytes}, style, width - 2 * kP, true, 2).width);
    // The dots' top and bottom on their line (5 and 13 on the popout's 18 DIP line).
    const float dot_top = (line - 8) * .5f, dot_bottom = (line + 8) * .5f;
    s.online_dot = {kP, y + dot_top, kP + 8, y + dot_bottom};
    s.online = {kP + 12, y, minimum(width - kP, kP + 12 + online), y + line};
    s.members_dot = {s.online.right + 8, y + dot_top, s.online.right + 16, y + dot_bottom};
    s.members = {s.members_dot.right + 4, y, width - kP, y + line};
}
// What differs between the body of the popout and of the tag sheet: the details' text style and line, the games'
// icon and the button's height.
struct BodyMetrics {
    u32 style;
    float line, game, button;
};
// The body from `y`: the description, the games, the traits, then the button; between the blocks 16, or an 8 DIP
// spacer without any. Returns the content's height.
float layout_body(UiGuildCardScene& s, UiTextMeasureCache* cache, float y, float width, const BodyMetrics& m) noexcept {
    if (s.description_bytes) {
        const float height =
            minimum(measure(cache, {s.description_text, s.description_bytes}, m.style, width - 2 * kP, false, 3).height,
                    m.line * kDescriptionLines);
        s.description = {kP, y, width - kP, y + maximum(m.line, height)};
        y = s.description.bottom;
        if (s.game_count || s.trait_count) y += 16;
    }
    if (s.game_count) {
        // The first games' icons; "+N" over the next one's counts the rest; a lone game is named beside its icon.
        float x = kP;
        for (u32 i = 0; i < s.shown_games; ++i, x += m.game + kGameGap)
            s.games[i] = {x, y, x + m.game, y + m.game};
        if (s.game_count > s.shown_games) {
            s.games_more_text[0] = '+';
            s.games_more_bytes = 1 + decimal_write(s.games_more_text + 1, s.game_count - s.shown_games);
            s.games_more = {x, y, x + m.game, y + m.game};
        } else if (s.game_count == 1 && s.game_name_bytes[0]) {
            s.game_name = {s.games[0].right + kGameNameGap, y, width - kP, y + m.game};
        }
        y += m.game;
        if (s.trait_count) y += 16;
    }
    if (s.trait_count) y = layout_traits(s, cache, y);
    y += s.description_bytes || s.game_count || s.trait_count ? 16 : 8;
    if (s.action != UiGuildCardAction::none) {
        s.button = {kP, y, width - kP, y + m.button};
        y += m.button + kP;
    }
    return y;
}
// Panel-relative layout; returns the card height.
float layout_relative(UiGuildCardScene& s, UiTextMeasureCache* cache) noexcept {
    s.banner = {0, 0, kW, kUiGuildCardBanner};
    s.icon_ring = {kP, kIconTop - kRing, kP + kUiGuildCardIcon + 2 * kRing, kIconTop + kUiGuildCardIcon + kRing};
    s.icon = {kP + kRing, kIconTop, kP + kRing + kUiGuildCardIcon, kIconTop + kUiGuildCardIcon};
    clear_content(s);
    // The header starts 8 below the icon's ring plate.
    float y = s.icon_ring.bottom + 8;
    if (s.phase != UiGuildCardPhase::ready) return layout_status(s, cache, y, kW, false);
    y = layout_name_line(s, cache, y);
    layout_counts(s, cache, y, kW, kInfoStyle, kLine);
    y += kLine;
    s.established = {kP, y, kW - kP, y + kLine};
    y += kLine + 8;
    return layout_body(s, cache, y, kW, {kInfoStyle, kLine, kGame, kButton});
}
// Absolute rectangles for paint, text and hits: relative ones moved with the
// panel (which carries the entrance slide).
UiRect at(const UiGuildCardScene& s, UiRect r) noexcept { return offset(r, s.panel.left, s.panel.top); }
void place_panel(UiGuildCardScene& s) noexcept {
    const float side = s.settled.left >= s.anchor.right ? -1.f : 1.f;
    const float dx = side * kSlide * (1 - clamp_unit(s.progress));
    s.panel = {s.settled.left + dx, s.settled.top, s.settled.right + dx, s.settled.bottom};
}
// The server name's initials stand in for a missing icon.
u32 acronym(const UiGuildCardScene& s, char* output) noexcept {
    u32 bytes = 0;
    bool start = true;
    for (u32 i = 0; i < s.name_bytes && bytes < 6; ++i) {
        const char c = s.name_text[i];
        if (c == ' ') {
            start = true;
            continue;
        }
        if (start && (static_cast<u8>(c) & 0x80) == 0) output[bytes++] = c;
        start = false;
    }
    return bytes;
}
// The text of a card before its profile is ready: the server's initials in place of a missing icon, and the title
// and status line of a refused or failed profile (`tap` words it for a touch sheet). False while the profile is not
// ready: nothing more follows. `place` moves a panel-relative rectangle.
bool head_text(const UiGuildCardScene& s, UiTextOutput* out, UiTextPen<UiTextClip::region>& text, const UiRect& clip,
               const Color& strong, const Color& muted, bool tap,
               UiRect (*place)(const UiGuildCardScene&, UiRect)) noexcept {
    const auto owner = s.owner.handle;
    if (s.phase == UiGuildCardPhase::ready) {
        if (!media_asset_key_valid(s.icon_key)) {
            char initials[8];
            const u32 bytes = acronym(s, initials);
            if (bytes && !ui_text_output_push_owned(out, {{initials, bytes}, s.owner, place(s, s.icon), clip, strong,
                                                          text_style_bold, UiTextAlignment::center,
                                                          UiTextAlignment::center, TextWrapping::no_wrap,
                                                          TextOverflow::ellipsis}))
                text.fail();
        }
        return true;
    }
    if (s.phase == UiGuildCardPhase::private_profile || s.phase == UiGuildCardPhase::failed)
        text(owner,
             s.phase == UiGuildCardPhase::private_profile ? utf8_literal("Private Server")
                                                          : utf8_literal("Unknown Server"),
             place(s, s.status_title), strong, text_style_bold)(
            owner, status_message(s.phase, tap), place(s, s.status_text), muted, text_style_subtext, ui_text_wrap);
    return false;
}
Utf8View action_label(UiGuildCardAction action) noexcept {
    switch (action) {
    case UiGuildCardAction::go_to_server: return utf8_literal("Go to Server");
    case UiGuildCardAction::join: return utf8_literal("Join");
    case UiGuildCardAction::joining: return utf8_literal("Joining\xE2\x80\xA6");
#if defined(MAICORD_TOUCH_SHELL)
    case UiGuildCardAction::adopt: return utf8_literal("Adopt Tag");
    case UiGuildCardAction::adopting: return utf8_literal("Adopting\xE2\x80\xA6");
#endif
    default: return {};
    }
}
// "Level 2" (or "No Level"), as the official boost tooltip names a level.
void boost_level(TextBank& bank, u8 tier) noexcept {
    if (tier) {
        bank.add("Level ");
        bank.number(minimum<u8>(tier, 3));
    } else {
        bank.add("No Level");
    }
}
// "14 Boosts" ("1 Boost").
void boost_count(TextBank& bank, u32 boosts) noexcept {
    char digits[32];
    bank.add({digits, decimal_write_grouped(digits, boosts)});
    bank.add(boosts == 1 ? Utf8View{utf8_literal(" Boost")} : Utf8View{utf8_literal(" Boosts")});
}
// The server badge's tooltip card (the official texts): a boost badge's title is its level, its line the boosts;
// the others' title is "Community Server", their lines the verification or partnership, who can join, then the
// level and boosts of a boosted one.
u32 badge_hint(const UiGuildCardServer& server, UiGuildCardBadge kind, char* output) noexcept {
    TextBank bank{output, 192, 0};
    if (kind == UiGuildCardBadge::none) return 0;
    if (kind == UiGuildCardBadge::boost) {
        boost_level(bank, server.premium_tier);
        bank.add("\n");
        boost_count(bank, server.boosts);
        return bank.used;
    }
    bank.add("Community Server");
    if (kind == UiGuildCardBadge::verified)
        bank.add(server.partnered ? Utf8View{utf8_literal("\nVerified & Partnered")}
                                  : Utf8View{utf8_literal("\nVerified")});
    else if (kind == UiGuildCardBadge::partnered) bank.add("\nDiscord Partner");
    const bool open = server.community && server.discoverable;
    bank.add(open                   ? Utf8View{utf8_literal("\nOpen to anyone.")}
             : server.apply_to_join ? Utf8View{utf8_literal("\nNew members apply to join.")}
                                    : Utf8View{utf8_literal("\nInvite link only.")});
    if (server.boosts || server.premium_tier) {
        bank.add("\n");
        boost_level(bank, server.premium_tier);
        bank.add(" \xC2\xB7 ");
        boost_count(bank, server.boosts);
    }
    return bank.used;
}
#if defined(MAICORD_TOUCH_SHELL)
// The server sheet (sheet_scene.hpp): Discord's guild action sheet (PhoenixRE.md §4.2) over capture 03, in DIPs
// relative to the sheet; the content starts 30 below the sheet's top.
using SheetTarget = UiGuildSheetTarget;
constexpr float kSheetIcon = 60, kSheetIconTop = -10, kSheetIconRadius = 14.12f, kSheetNameTop = 66, kSheetNameLine = 24;
constexpr float kSheetBadge = 24, kSheetLine = 20, kSheetSmallLine = 18, kSheetPill = 26, kSheetPillInset = 6;
constexpr float kSheetPillIcon = 16, kSheetPillEnd = 8, kSheetDot = 8, kSheetTileTop = 32, kSheetTileLabelGap = 6;
constexpr float kSheetTileGap = 15, kSheetSwitchRadius = kUiTouchSwitchHeight * .5f;
constexpr float kSheetEmojiInset = (kUiGuildSheetEmojiPitch - kUiGuildSheetEmojiSize) * .5f;
constexpr u32 kSheetName = text_style_heading_2 | text_style_bold, kSheetBody = kTextStyleSizeCodeMd,
              kSheetSmall = kTextStyleSizeCodeSm, kSheetTiny = kTextStyleSizeCodeXs;
constexpr Utf8View kSheetCommunity = utf8_literal("Community Server");

bool sheet_shown(const UiGuildSheet& g, SheetTarget target) noexcept {
    return (g.shown & ui_guild_sheet_bit(target)) != 0;
}
u32 sheet_row(SheetTarget target) noexcept {
    return static_cast<u32>(target) - static_cast<u32>(SheetTarget::mark_read);
}
u32 sheet_tile(SheetTarget target) noexcept {
    return static_cast<u32>(target) - static_cast<u32>(SheetTarget::boosts);
}
Utf8View sheet_label(const UiGuildSheet& g, SheetTarget target) noexcept {
    switch (target) {
    case SheetTarget::boosts: return {g.boosts_text, g.boosts_bytes};
    case SheetTarget::invite: return utf8_literal("Invite");
    case SheetTarget::notifications: return utf8_literal("Notifications");
    case SheetTarget::settings: return utf8_literal("Settings");
    case SheetTarget::mark_read: return utf8_literal("Mark As Read");
    case SheetTarget::channels_roles: return g.browse ? utf8_literal("Browse Channels") : utf8_literal("Channels & Roles");
    case SheetTarget::profile: return utf8_literal("Edit Per-server Profile");
    case SheetTarget::server_tag: return utf8_literal("Server Tag");
    case SheetTarget::show_all: return utf8_literal("Show All Channels");
    case SheetTarget::hide_muted: return utf8_literal("Hide Muted Channels");
    case SheetTarget::allow_dms: return utf8_literal("Allow Direct Messages");
    case SheetTarget::allow_requests: return utf8_literal("Allow Message Requests");
    case SheetTarget::report: return utf8_literal("Report Server");
    case SheetTarget::leave: return utf8_literal("Leave Server");
    case SheetTarget::copy_id: return utf8_literal("Copy Server ID");
    case SheetTarget::copy_icon: return utf8_literal("Copy Server Icon Image Link");
    default: return {};
    }
}
// A row's sub-label: the nickname under Edit Per-server Profile, the tag under Server Tag, and what the two privacy
// switches allow.
Utf8View sheet_sub_label(const UiGuildSheet& g, SheetTarget target) noexcept {
    switch (target) {
    case SheetTarget::profile: return {g.nickname, g.nickname_bytes};
    case SheetTarget::server_tag: return {g.tag, g.tag_bytes};
    case SheetTarget::allow_dms: return utf8_literal("Every server member can message you");
    case SheetTarget::allow_requests: return utf8_literal("Filter messages from people you may not know");
    default: return {};
    }
}
// The content in sight: the card's place, and 10 DIPs above it for the icon.
UiRect sheet_clip(const UiGuildCardScene& s) noexcept {
    return {s.panel.left, s.panel.top + kSheetIconTop, s.panel.right, s.panel.bottom};
}
UiRect sheet_at(const UiGuildCardScene& s, UiRect r) noexcept {
    return offset(r, s.panel.left, s.panel.top - s.sheet.scroll);
}
// A switch at the end of its row, centred in a square as tall as the row (ui_touch_row_inset: 14 from the card's edge
// in a 56 row, 18 in a 64 one).
UiRect sheet_switch(const UiRect& row) noexcept {
    const float cy = (row.top + row.bottom) * .5f;
    const float inset = ui_touch_row_inset(ui_rect_height(row), kUiTouchSwitchHeight);
    return {row.right - inset - kUiTouchSwitchWidth, cy - kSheetSwitchRadius, row.right - inset,
            cy + kSheetSwitchRadius};
}

// The rows of a card from `first` to `last` that are shown, under a title when `title` is given; returns y below the
// card and the gap after it.
float layout_sheet_card(UiGuildSheet& g, u32 card, SheetTarget first, SheetTarget last, UiRect* title, float y,
                        float width) noexcept {
    bool any = false;
    for (u32 t = static_cast<u32>(first); t <= static_cast<u32>(last); ++t)
        any = any || sheet_shown(g, static_cast<SheetTarget>(t));
    if (!any) return y;
    const float left = kUiTouchCardMargin, right = width - kUiTouchCardMargin;
    if (title) {
        *title = {left, y, right, y + kSheetLine};
        y += kSheetLine + kUiTouchGroupGap;
    }
    const float top = y;
    for (u32 t = static_cast<u32>(first); t <= static_cast<u32>(last); ++t) {
        const auto target = static_cast<SheetTarget>(t);
        if (!sheet_shown(g, target)) continue;
        const float height = sheet_sub_label(g, target).bytes ? kUiTouchRowTallHeight : kUiTouchRowHeight;
        g.rows[sheet_row(target)] = {left, y, right, y + height};
        y += height;
    }
    g.cards[card] = {left, top, right, y};
    return y + kUiTouchCardGap;
}

// Lays the sheet out `width` DIPs wide; returns the content's height.
float layout_sheet(UiGuildCardScene& s, UiTextMeasureCache* cache, float width) noexcept {
    auto& g = s.sheet;
    clear_bytes(&g.pill, static_cast<u32>(__builtin_offsetof(UiGuildSheet, emoji_keys) -
                                          __builtin_offsetof(UiGuildSheet, pill)));
    clear_header(s);
    const float m = kUiTouchCardMargin, content = width - 2 * m;
    s.icon = {m, kSheetIconTop, m + kSheetIcon, kSheetIconTop + kSheetIcon};
    float y = kSheetNameTop, x = m;
    if (s.server_badge_kind != UiGuildCardBadge::none) {
        s.server_badge = {m, y, m + kSheetBadge, y + kSheetNameLine};
        x = s.server_badge.right + 8;
    }
    // The name wraps to two lines at most.
    const float name = measure(cache, {s.name_text, s.name_bytes}, kSheetName, width - m - x, false, 10).height;
    s.name = {x, y, width - m, y + (name > kSheetNameLine * 1.5f ? 2 * kSheetNameLine : kSheetNameLine)};
    y = s.name.bottom;
    if (s.description_bytes) {
        const float height =
            minimum(measure(cache, {s.description_text, s.description_bytes}, kSheetSmall, content, false, 3).height,
                    kSheetSmallLine * kDescriptionLines);
        s.description = {m, y + 8, width - m, y + 8 + maximum(kSheetSmallLine, height)};
        y = s.description.bottom;
    }
    // The pill and the counts: their row is kept while the profile loads, so that nothing moves when it arrives.
    y += 16;
    x = m;
    if (g.community) {
        const float label = whole(measure(cache, kSheetCommunity, kSheetSmall, content, true, 20).width);
        g.pill = {m, y, m + kSheetPillInset + kSheetPillIcon + kSheetPillInset + label + kSheetPillEnd, y + kSheetPill};
        const float icon = y + (kSheetPill - kSheetPillIcon) * .5f;
        g.pill_icon = {m + kSheetPillInset, icon, m + kSheetPillInset + kSheetPillIcon, icon + kSheetPillIcon};
        g.pill_text = {g.pill_icon.right + kSheetPillInset, y, g.pill.right - kSheetPillEnd, g.pill.bottom};
        x = g.pill.right + 20;
    }
    if (s.phase == UiGuildCardPhase::ready) {
        const float online = whole(measure(cache, {s.online_text, s.online_bytes}, kSheetSmall, content, true, 2).width);
        const float dot = y + (kSheetPill - kSheetDot) * .5f;
        s.online_dot = {x, dot, x + kSheetDot, dot + kSheetDot};
        s.online = {s.online_dot.right + 4, y, minimum(width - m, s.online_dot.right + 4 + online), y + kSheetPill};
        s.members_dot = {s.online.right + 16, dot, s.online.right + 16 + kSheetDot, dot + kSheetDot};
        s.members = {s.members_dot.right + 4, y, width - m, y + kSheetPill};
    }
    y += kSheetPill + kSheetTileTop;
    // The tiles: the items share the width 15 apart, each tile centred over its label (equal columns).
    SheetTarget tiles[kUiGuildSheetTiles];
    u32 count = 0;
    for (u32 t = static_cast<u32>(SheetTarget::boosts); t <= static_cast<u32>(SheetTarget::settings); ++t)
        if (sheet_shown(g, static_cast<SheetTarget>(t))) tiles[count++] = static_cast<SheetTarget>(t);
    if (count) {
        const float column = (content - kSheetTileGap * static_cast<float>(count - 1)) / static_cast<float>(count);
        x = m;
        for (u32 i = 0; i < count; ++i) {
            const float cx = x + column * .5f;
            const u32 index = sheet_tile(tiles[i]);
            g.tiles[index] = {cx - kUiTouchTile * .5f, y, cx + kUiTouchTile * .5f, y + kUiTouchTile};
            const float label = y + kUiTouchTile + kSheetTileLabelGap;
            g.tile_labels[index] = {x, label, x + column, label + kSheetSmallLine};
            x += column + kSheetTileGap;
        }
        y += kUiTouchTile + kSheetTileLabelGap + kSheetSmallLine + kUiTouchSheetPadding;
    }
    y = layout_sheet_card(g, 0, SheetTarget::mark_read, SheetTarget::channels_roles, nullptr, y, width);
    y = layout_sheet_card(g, 1, SheetTarget::profile, SheetTarget::leave, nullptr, y, width);
    y = layout_sheet_card(g, 2, SheetTarget::copy_id, SheetTarget::copy_icon, &g.developer_title, y, width);
    if (g.emoji_count) {
        // "Server Emoji" over a card of the emoji, up to ten in a row, and "+N" in the next cell for the rest.
        g.emoji_title = {m, y, width - m, y + kSheetLine};
        y += kSheetLine + kUiTouchGroupGap;
        const u32 columns = maximum(1u, minimum(kUiGuildSheetEmojiColumns,
                                                static_cast<u32>((content - 2 * kUiTouchCardMargin) /
                                                                 kUiGuildSheetEmojiPitch)));
        const u32 cells = g.emoji_count + (g.more_bytes ? 1 : 0), lines = (cells + columns - 1) / columns;
        const auto cell = [&](u32 i) noexcept {
            const float left = m + kUiTouchCardMargin + static_cast<float>(i % columns) * kUiGuildSheetEmojiPitch,
                        top = y + kUiTouchCardMargin + static_cast<float>(i / columns) * kUiGuildSheetEmojiPitch;
            return UiRect{left, top, left + kUiGuildSheetEmojiPitch, top + kUiGuildSheetEmojiPitch};
        };
        for (u32 i = 0; i < g.emoji_count; ++i) {
            const UiRect c = cell(i);
            g.emoji[i] = {c.left + kSheetEmojiInset, c.top + kSheetEmojiInset, c.right - kSheetEmojiInset,
                          c.bottom - kSheetEmojiInset};
        }
        if (g.more_bytes) g.emoji_more = cell(g.emoji_count);
        g.cards[3] = {m, y, width - m, y + 2 * kUiTouchCardMargin + static_cast<float>(lines) * kUiGuildSheetEmojiPitch};
        y = g.cards[3].bottom + kUiTouchCardGap;
    }
    return y - kUiTouchCardGap;
}

// A sheet `width` wide and `height` high at the bottom of the viewport, its bottom kUiTouchSheetPadding over the
// viewport's.
void place_sheet(UiGuildCardScene& s, const UiRect& viewport, float width, float height) noexcept {
    const float middle = (viewport.left + viewport.right) * .5f, bottom = viewport.bottom - kUiTouchSheetPadding;
    s.settled = {middle - width * .5f, bottom - height, middle + width * .5f, bottom};
    s.panel = s.settled;
    s.progress = 1;
}
// Places the sheet where the sheet's presentation (touch_popout_sheet) puts the content of a sheet this high: at most
// the content cap of the viewport high with the handle's band and the padding. Returns the content's height in sight.
float settle_sheet(UiGuildCardScene& s, const UiRect& viewport, float width, float content) noexcept {
    const float height =
        maximum(0.f, minimum(content, ui_touch_sheet_cap(viewport) - kUiTouchSheetContentTop - kUiTouchSheetPadding));
    place_sheet(s, viewport, width, height);
    return height;
}

// The sheet's content in from the card's content; its place at the bottom of the viewport as wide as the viewport up
// to the sheet's widest.
void show_sheet(UiGuildCardScene& s, const UiGuildSheetContent& content, const UiRect& viewport, bool fresh,
                UiTextMeasureCache* cache) noexcept {
    auto& g = s.sheet;
    g.active = true;
    g.shown = content.shown;
    // A switch that changed while the sheet shows flips (touch_switch.hpp); a fresh sheet shows its switches at rest.
    constexpr u32 kSwitches = ui_guild_sheet_bit(SheetTarget::report) - ui_guild_sheet_bit(SheetTarget::show_all);
    const u32 changed = fresh ? 0 : (g.on ^ content.on) & kSwitches, bit = changed & (0u - changed);
    if (fresh) g.flip.key = 0;
    else if (bit) ui_touch_switch_flip(&g.flip, bit, (content.on & bit) != 0);
    g.on = content.on;
    g.muted = content.muted;
    g.browse = content.browse;
    g.community = content.community;
    g.nickname_bytes = utf8_copy_truncated(g.nickname, sizeof(g.nickname), content.nickname);
    g.tag_bytes = utf8_copy_truncated(g.tag, sizeof(g.tag), content.tag);
    TextBank boosts{g.boosts_text, sizeof(g.boosts_text), 0};
    boost_count(boosts, content.boosts);
    g.boosts_bytes = boosts.used;
    g.emoji_count = minimum(content.emoji_count, kUiGuildSheetEmoji);
    for (u32 i = 0; i < kUiGuildSheetEmoji; ++i)
        g.emoji_keys[i] = i < g.emoji_count ? content.emoji[i] : MediaAssetKey{};
    g.more_bytes = 0;
    if (content.emoji_total > g.emoji_count) {
        g.more_text[0] = '+';
        g.more_bytes = 1 + decimal_write(g.more_text + 1, content.emoji_total - g.emoji_count);
    }
    const float width = minimum(ui_rect_width(viewport), kUiTouchSheetMaximumWidth);
    g.content = layout_sheet(s, cache, width);
    const float height = settle_sheet(s, viewport, width, g.content);
    g.scroll = fresh ? 0 : clamp_value(g.scroll, 0.f, maximum(0.f, g.content - height));
}

bool paint_sheet(const UiGuildCardScene& s, const Theme& theme, PaintStream* paint) noexcept {
    const auto& g = s.sheet;
    const UiTouchTableColors colors = ui_touch_table_colors(theme);
    UiPaint p{paint, theme};
    p.clip(sheet_clip(s));
    // The icon's plate under the initials of a server without one: the brand colour, as the official sheet's.
    if (!media_asset_key_valid(s.icon_key))
        p.rounded(sheet_at(s, s.icon), theme.tokens.accent.brand, kSheetIconRadius);
    if (ui_rect_has_area(s.server_badge))
        p.use<ui_guild_badge_paint>(sheet_at(s, s.server_badge), s.server_badge_kind, s.boost_tier, s.boosted, theme,
                                    1.f);
    if (ui_rect_has_area(g.pill))
        p.rounded(sheet_at(s, g.pill), colors.card, theme.scale.radius_full)
            .icon(UiIcon::home, sheet_at(s, g.pill_icon), colors.label);
    if (ui_rect_has_area(s.online_dot))
        p.rounded(sheet_at(s, s.online_dot), theme.tokens.status.online, theme.scale.radius_full)
            .rounded(sheet_at(s, s.members_dot), theme.tokens.status.offline, theme.scale.radius_full);
    static constexpr UiIcon kTileIcons[]{UiIcon::boost, UiIcon::user_plus, UiIcon::bell, UiIcon::settings};
    for (u32 i = 0; p && i < kUiGuildSheetTiles; ++i) {
        if (!ui_rect_has_area(g.tiles[i])) continue;
        const UiRect r = sheet_at(s, g.tiles[i]);
        const float cx = (r.left + r.right) * .5f, cy = (r.top + r.bottom) * .5f, half = kUiTouchTileGlyph * .5f;
        p.rounded_border(r, colors.tile, colors.divider, kUiTouchTileRadius, kUiTouchRowDivider)
            .icon(kTileIcons[i], {cx - half, cy - half, cx + half, cy + half},
                  i == 0 ? theme.tokens.accent.boost : colors.label);
    }
    for (u32 i = 0; p && i < 4; ++i)
        if (ui_rect_has_area(g.cards[i]))
            p.rounded(sheet_at(s, g.cards[i]), colors.card, kUiTouchCardRadius);
    // Between two rows of a card a divider from the label's start to the card's edge; a switch at a row's end.
    UiSettingsTokens tokens; // the switches' colours
    ui_settings_fill_tokens(theme, &tokens);
    for (u32 i = 0; p && i < kUiGuildSheetRows; ++i) {
        if (!ui_rect_has_area(g.rows[i])) continue;
        const UiRect r = sheet_at(s, g.rows[i]);
        bool first = false;
        for (u32 c = 0; c < 4; ++c) first = first || g.rows[i].top == g.cards[c].top;
        if (!first)
            p.fill({r.left + kUiTouchRowPadding, r.top, r.right, r.top + kUiTouchRowDivider}, colors.divider);
        const auto target = static_cast<SheetTarget>(i + static_cast<u32>(SheetTarget::mark_read));
        if (!ui_guild_sheet_switch(target)) continue;
        const u32 bit = ui_guild_sheet_bit(target);
        const bool on = (g.on & bit) != 0;
        p.use<ui_touch_switch_paint>(tokens, sheet_switch(r), on, ui_touch_switch_elapsed(g.flip, bit, on),
                                     g.flip.reduced, (g.muted & bit) ? .5f : 1.f, false);
    }
    return p.unclip().end();
}

bool sheet_text(const UiGuildCardScene& s, const Theme& theme, UiTextOutput* out) noexcept {
    const auto& g = s.sheet;
    const UiRect clip = sheet_clip(s);
    UiTextPen<UiTextClip::region> text{out, s.widgets, clip};
    const auto owner = s.owner.handle;
    const UiTouchTableColors colors = ui_touch_table_colors(theme);
    if (!media_asset_key_valid(s.icon_key)) {
        char initials[8];
        text(owner, {initials, acronym(s, initials)}, sheet_at(s, s.icon), theme.tokens.text.on_accent,
             kSheetBody | text_style_bold, ui_text_center);
    }
    text(owner, {s.name_text, s.name_bytes}, sheet_at(s, s.name), colors.label, kSheetName, ui_text_wrap)(
        owner, {s.description_text, s.description_bytes}, sheet_at(s, s.description), colors.label, kSheetSmall,
        ui_text_wrap)(owner, g.pill_text.right > g.pill_text.left ? kSheetCommunity : Utf8View{},
                      sheet_at(s, g.pill_text), colors.label, kSheetSmall)(
        owner, {s.online_text, s.online_bytes}, sheet_at(s, s.online), colors.label, kSheetSmall)(
        owner, {s.members_text, s.members_bytes}, sheet_at(s, s.members), colors.label, kSheetSmall)(
        owner, utf8_literal("Developer Mode"), sheet_at(s, g.developer_title), colors.muted, kSheetBody)(
        owner, utf8_literal("Server Emoji"), sheet_at(s, g.emoji_title), colors.muted, kSheetBody)(
        owner, {g.more_text, g.more_bytes}, sheet_at(s, g.emoji_more), colors.muted, kSheetTiny | text_style_bold,
        ui_text_center);
    for (u32 i = 0; i < kUiGuildSheetTiles; ++i)
        text(owner, sheet_label(g, static_cast<SheetTarget>(i + static_cast<u32>(SheetTarget::boosts))),
             sheet_at(s, g.tile_labels[i]), colors.muted, kSheetTiny, ui_text_center);
    for (u32 i = 0; i < kUiGuildSheetRows; ++i) {
        if (!ui_rect_has_area(g.rows[i])) continue;
        const auto target = static_cast<SheetTarget>(i + static_cast<u32>(SheetTarget::mark_read));
        const UiRect r = sheet_at(s, g.rows[i]);
        const float right = ui_guild_sheet_switch(target) ? sheet_switch(r).left - kUiTouchRowPadding
                                                          : r.right - kUiTouchRowPadding;
        const float left = r.left + kUiTouchRowPadding;
        const Color ink = target == SheetTarget::leave                       ? colors.danger
                          : (g.muted & ui_guild_sheet_bit(target)) != 0     ? colors.muted
                                                                             : colors.label;
        const Utf8View sub = sheet_sub_label(g, target);
        if (!sub.bytes) {
            text(owner, sheet_label(g, target), {left, r.top, right, r.bottom}, ink, kSheetBody);
            continue;
        }
        const float top = r.top + (ui_rect_height(r) - kUiTouchLabelLine - kUiTouchSubLabelLine) * .5f;
        text(owner, sheet_label(g, target), {left, top, right, top + kUiTouchLabelLine}, ink, kSheetBody)(
            owner, sub, {left, top + kUiTouchLabelLine, right, top + kUiTouchLabelLine + kUiTouchSubLabelLine},
            colors.muted, kSheetSmall);
    }
    return text.ok();
}

bool sheet_media(const UiGuildCardScene& s, u32 index, UiGuildCardMedia* output) noexcept {
    const auto& g = s.sheet;
    if (index == 0 && media_asset_key_valid(s.icon_key)) {
        *output = {s.icon_key, sheet_at(s, s.icon), sheet_clip(s), kSheetIconRadius, 1};
        return true;
    }
    const u32 i = index - kUiGuildCardSheetEmojiMedia;
    if (index < kUiGuildCardSheetEmojiMedia || i >= g.emoji_count || !media_asset_key_valid(g.emoji_keys[i]))
        return false;
    *output = {g.emoji_keys[i], sheet_at(s, g.emoji[i]), sheet_clip(s), 0, 1};
    return true;
}

// The adopt sheet (capture 26; DIPs from the content's top): "Server Tag" centred, the prompt under it, the
// preview's three lines (the middle one is the account's, with the tag chip after its name), then the button. The
// sample members' names and lines are dimmed.
constexpr float kAdoptTitle = 28, kAdoptLine = 56, kAdoptAvatar = 40, kAdoptChip = 20, kAdoptChipBadge = 14;
constexpr float kAdoptButton = 48;
constexpr char kAdoptSamples[] = "Mira\0anyone down for a match?\0Juno\0I'm in\0";
constexpr Utf8View kAdoptPrompt =
    utf8_literal("Your profile does not show this tag. Use it?");
constexpr Utf8View kAdoptMessage = utf8_literal("my new server tag");
Utf8View adopt_sample(u32 index) noexcept {
    const char* text = kAdoptSamples;
    for (u32 i = 0; i < index; ++i) text += c_string_length(text) + 1;
    return {text, c_string_length(text)};
}

void show_adopt(UiGuildCardScene& s, const UiGuildCardContent& content, const UiRect& viewport,
                UiTextMeasureCache* cache) noexcept {
    auto& d = s.adopt;
    d.active = true;
    d.name_bytes = utf8_copy_truncated(d.name, sizeof(d.name), content.self_name);
    clear_header(s);
    const float width = minimum(ui_rect_width(viewport), kUiTouchSheetMaximumWidth), m = kUiTouchCardMargin,
                content_width = width - 2 * m;
    d.title = {m, 0, width - m, kAdoptTitle};
    const float prompt = measure(cache, kAdoptPrompt, kSheetBody, content_width, false, 30).height;
    d.prompt = {m, d.title.bottom + 20, width - m, d.title.bottom + 20 + maximum(kSheetLine, prompt)};
    float y = d.prompt.bottom + 12;
    const float text = m + kAdoptAvatar + 12;
    for (u32 i = 0; i < 3; ++i, y += kAdoptLine) {
        const float top = y + (kAdoptLine - kAdoptAvatar) * .5f;
        d.avatars[i] = {m, top, m + kAdoptAvatar, top + kAdoptAvatar};
        d.names[i] = {text, top, width - m, top + kAdoptAvatar * .5f};
        d.messages[i] = {text, top + kAdoptAvatar * .5f, width - m, top + kAdoptAvatar};
    }
    // The account's name ellipsizes to leave the chip its room: the badge, 2 DIPs and the tag (as on author lines).
    const auto& own = d.names[1];
    const float tag = whole(measure(cache, {s.tag, s.tag_bytes}, kTagStyle, kChipContent, true, 31).width);
    const float chip = kChipPadding + kAdoptChipBadge + 2 + tag + kChipPadding;
    const float name = whole(measure(cache, {d.name, d.name_bytes}, kSheetBody | text_style_bold,
                                     content_width - chip - 8, true, 32).width);
    d.names[1].right = own.left + minimum(name, content_width - chip - 8);
    const float cy = (own.top + own.bottom) * .5f, x = d.names[1].right + 6;
    d.chip = {x, cy - kAdoptChip * .5f, x + chip, cy + kAdoptChip * .5f};
    d.chip_badge = {x + kChipPadding, cy - kAdoptChipBadge * .5f, x + kChipPadding + kAdoptChipBadge,
                    cy + kAdoptChipBadge * .5f};
    d.chip_text = {d.chip_badge.right + 2, d.chip.top, d.chip.right - kChipPadding, d.chip.bottom};
    y += 16;
    s.button = {m, y, width - m, y + kAdoptButton};
    place_sheet(s, viewport, width, s.button.bottom);
}

bool paint_adopt(const UiGuildCardScene& s, const Theme& theme, PaintStream* paint) noexcept {
    const auto& d = s.adopt;
    const UiTouchTableColors colors = ui_touch_table_colors(theme);
    UiPaint p{paint, theme};
    p.clip(s.panel);
    // The sample members' avatars are dimmed discs; the account's is the host's picture over a plate.
    for (u32 i = 0; i < 3; ++i)
        p.rounded(at(s, d.avatars[i]), i == 1 ? colors.tile : ui_theme_color_alpha(colors.tile, .5f),
                  kAdoptAvatar * .5f);
    p.rounded(at(s, d.chip), theme.tokens.fill.muted, theme.scale.radius_sm);
    Color button = ui_hover_card_button_color(s, theme);
    if (s.action == UiGuildCardAction::adopting) button.alpha *= .5f;
    return p.rounded(at(s, s.button), button, kUiTouchCardRadius).unclip().end();
}

bool adopt_text(const UiGuildCardScene& s, const Theme& theme, UiTextOutput* out) noexcept {
    const auto& d = s.adopt;
    UiTextPen<UiTextClip::region> text{out, s.widgets, s.panel};
    const auto owner = s.owner.handle;
    const UiTouchTableColors colors = ui_touch_table_colors(theme);
    const Color dim = ui_theme_color_alpha(colors.muted, .7f);
    text(owner, utf8_literal("Server Tag"), at(s, d.title), colors.label, kSheetName, ui_text_center)(
        owner, kAdoptPrompt, at(s, d.prompt), colors.muted, kSheetBody, ui_text_wrap)(
        owner, {d.name, d.name_bytes}, at(s, d.names[1]), colors.label, kSheetBody | text_style_bold)(
        owner, kAdoptMessage, at(s, d.messages[1]), colors.label, kSheetBody)(
        owner, {s.tag, s.tag_bytes}, at(s, d.chip_text), colors.label, kTagStyle);
    for (u32 i = 0; i < 2; ++i) {
        const u32 line = i ? 2 : 0;
        const Utf8View name = adopt_sample(2 * i);
        text(owner, name, at(s, d.names[line]), dim, kSheetBody | text_style_bold)(
            owner, adopt_sample(2 * i + 1), at(s, d.messages[line]), dim, kSheetBody)(
            owner, {name.data, 1}, at(s, d.avatars[line]), dim, kSheetBody | text_style_bold, ui_text_center);
    }
    if (!media_asset_key_valid(s.icon_key) && d.name_bytes)
        text(owner, {d.name, 1}, at(s, d.avatars[1]), colors.label, kSheetBody | text_style_bold, ui_text_center);
    return text(owner, action_label(s.action), at(s, s.button), theme.tokens.emphasis.text, text_style_bold,
                ui_text_center)
        .ok();
}

bool adopt_media(const UiGuildCardScene& s, u32 index, UiGuildCardMedia* output) noexcept {
    const auto& d = s.adopt;
    if (index == 0 && media_asset_key_valid(s.icon_key)) {
        *output = {s.icon_key, at(s, d.avatars[1]), s.panel, kAdoptAvatar * .5f, 1};
        return true;
    }
    if (index == 1 && media_asset_key_valid(s.badge_key)) {
        *output = {s.badge_key, at(s, d.chip_badge), s.panel, 0, 1};
        return true;
    }
    return false;
}

// The server tag sheet (Discord's guild profile sheet, PhoenixRE.md §4.1, capture 25; UiGuildTagSheet), in DIPs
// relative to the content's top, kUiTouchSheetContentTop under the sheet's.
constexpr float kTagBanner = 140 - kUiTouchSheetContentTop, kTagIcon = 86, kTagIconRadius = kTagIcon / 3;
constexpr float kTagPull = 32, kTagName = 32, kTagBadge = 24, kTagLine = 20, kTagGame = 32, kTagButton = 48;
constexpr float kTagMarker = 18, kTagFlame = 12;
constexpr u32 kTagNameStyle = text_style_bold | text_style_heading_1, kTagInfoStyle = kTextStyleSizeCodeMd;

// What the sheet shows of its content: the card's place with the handle's band over it.
UiRect tag_clip(const UiGuildCardScene& s) noexcept {
    return {s.panel.left, s.panel.top - kUiTouchSheetContentTop, s.panel.right, s.panel.bottom};
}
UiRect tag_at(const UiGuildCardScene& s, UiRect r) noexcept {
    return offset(r, s.panel.left, s.panel.top - s.tag_sheet.scroll);
}
// The banner does not scroll: its lower edge goes up as the content moves up under it, so that its top corners stay
// the sheet's.
UiRect tag_banner_clip(const UiGuildCardScene& s) noexcept {
    const UiRect b = at(s, s.banner);
    return {b.left, b.top, b.right, maximum(b.top, b.bottom - s.tag_sheet.scroll)};
}
// Lays the content out `width` DIPs wide (a profile still loading or refused takes the status line of the popout);
// returns its height.
float layout_tag(UiGuildCardScene& s, UiTextMeasureCache* cache, float width) noexcept {
    constexpr float top = kTagBanner - kTagPull;
    s.banner = {0, -kUiTouchSheetContentTop, width, kTagBanner};
    s.icon_ring = {kP - kRing, top - kRing, kP + kTagIcon + kRing, top + kTagIcon + kRing};
    s.icon = {kP, top, kP + kTagIcon, top + kTagIcon};
    clear_content(s);
    float y = s.icon_ring.bottom + 8;
    if (s.phase != UiGuildCardPhase::ready) return layout_status(s, cache, y, width, true);
    // The name ellipsizes to leave the badge its room.
    const float content = width - 2 * kP;
    const bool badge = s.server_badge_kind != UiGuildCardBadge::none;
    const float name = whole(measure(cache, {s.name_text, s.name_bytes}, kTagNameStyle, content, true, 10).width);
    s.name = {kP, y, kP + maximum(0.f, minimum(name, content - (badge ? kTagBadge + 8 : 0))), y + kTagName};
    if (badge) {
        const float cy = y + kTagName * .5f, x = s.name.right + 8;
        s.server_badge = {x, cy - kTagBadge * .5f, x + kTagBadge, cy + kTagBadge * .5f};
    }
    y += kTagName;
    layout_counts(s, cache, y, width, kTagInfoStyle, kTagLine);
    y += kTagLine + 4;
    s.established = {kP, y, width - kP, y + kTagLine};
    y += kTagLine + 12;
    return layout_body(s, cache, y, width, {kTagInfoStyle, kTagLine, kTagGame, kTagButton});
}

// The content in from the card's content; its place at the bottom of the viewport as wide as the viewport up to the
// sheet's widest. A fresh sheet starts at its top.
void show_tag(UiGuildCardScene& s, const UiRect& viewport, bool fresh, UiTextMeasureCache* cache) noexcept {
    auto& t = s.tag_sheet;
    t.active = true;
    t.width = minimum(ui_rect_width(viewport), kUiTouchSheetMaximumWidth);
    t.content = layout_tag(s, cache, t.width);
    const float height = settle_sheet(s, viewport, t.width, t.content);
    t.scroll = fresh ? 0 : clamp_value(t.scroll, 0.f, maximum(0.f, t.content - height));
}

UiGuildCardControl tag_hit(const UiGuildCardScene& s, float x, float y) noexcept {
    if (!ui_rect_contains(tag_clip(s), x, y)) return UiGuildCardControl::none;
    const bool offered = s.action == UiGuildCardAction::adopt || s.action == UiGuildCardAction::go_to_server ||
                         s.action == UiGuildCardAction::join;
    if (offered && ui_rect_contains(tag_at(s, s.button), x, y)) return UiGuildCardControl::action;
    return s.phase == UiGuildCardPhase::failed ? UiGuildCardControl::retry : UiGuildCardControl::none;
}

// The banner's glow in the brand colour (else the icon's, else the theme's) under the sheet's rounded top corners.
bool paint_tag(const UiGuildCardScene& s, const Theme& theme, PaintStream* paint) noexcept {
    const UiRect clip = tag_banner_clip(s);
    if (!ui_rect_has_area(clip)) return true;
    UiPaint p{paint, theme};
    const UiRect banner = at(s, s.banner);
    const Color base = s.has_banner_color ? color_from_rgb24(s.banner_color) : theme.tokens.profile.server_banner;
    return p.clip(clip)
        .use<ui_guild_profile_banner_paint>(
            UiRect{banner.left, banner.top, banner.right, banner.bottom + kUiTouchSheetRadius}, base,
            kUiTouchSheetRadius, ui_rect_height(banner))
        .unclip()
        .end();
}

bool paint_tag_foreground(const UiGuildCardScene& s, const Theme& theme, PaintStream* paint) noexcept {
    UiPaint p{paint, theme};
    p.clip(tag_clip(s));
    // The icon's ring is the sheet's ground, then the plate the host's icon covers.
    p.use<ui_touch_ground_paint>(tag_at(s, s.icon_ring), theme, kTagIconRadius + kRing)
        .rounded(tag_at(s, s.icon), theme.surface_high, kTagIconRadius);
    if (s.phase == UiGuildCardPhase::loading)
        p.spinner(tag_at(s, s.status_icon), theme.tokens.text.normal, s.spinner_phase);
    if (s.phase == UiGuildCardPhase::private_profile || s.phase == UiGuildCardPhase::failed)
        p.icon(s.phase == UiGuildCardPhase::private_profile ? UiIcon::lock : UiIcon::warning,
               tag_at(s, s.status_icon), theme.tokens.text.muted);
    if (ui_rect_has_area(s.server_badge))
        p.use<ui_guild_badge_paint>(tag_at(s, s.server_badge), s.server_badge_kind, s.boost_tier, s.boosted, theme,
                                    1.f);
    if (ui_rect_has_area(s.online_dot))
        p.rounded(tag_at(s, s.online_dot), theme.tokens.status.online, theme.scale.radius_full)
            .rounded(tag_at(s, s.members_dot), theme.tokens.status.offline, theme.scale.radius_full);
    // Trait chips (and "+ N more") are outlined pills; game pictures sit inside a faint 1 DIP edge, "+N" darkens the
    // next one.
    for (u32 i = 0; p && i < s.visible_traits; ++i)
        p.rounded_border(tag_at(s, s.traits[i]), Color{}, theme.tokens.border.outline, theme.scale.radius_full, 1);
    if (ui_rect_has_area(s.overflow))
        p.rounded_border(tag_at(s, s.overflow), Color{}, theme.tokens.border.outline, theme.scale.radius_full, 1);
    for (u32 i = 0; p && i < s.shown_games; ++i)
        p.rounded_border(tag_at(s, s.games[i]), theme.surface_high, theme.tokens.border.muted, kGameRadius, kGameEdge);
    if (ui_rect_has_area(s.games_more))
        p.rounded_border(tag_at(s, s.games_more), theme.tokens.overlay.scrim_strong, theme.tokens.border.muted,
                         kGameRadius, kGameEdge);
    if (ui_rect_has_area(s.button)) {
        // Adopt Tag is green, Join and Go to Server the brand colour; a request under way dims its button.
        const bool adopt = s.action == UiGuildCardAction::adopt || s.action == UiGuildCardAction::adopting;
        Color button = adopt ? theme.tokens.accent.success : ui_hover_card_button_color(s, theme);
        if (s.action == UiGuildCardAction::adopting || s.action == UiGuildCardAction::joining)
            button.alpha *= .5f;
        p.rounded(tag_at(s, s.button), button, kUiTouchCardRadius);
    }
    return p.end();
}

// What draws over the media: a busy game's flame marker on its icon's corner (4 DIPs past it), and the sheet's drag
// handle again over the banner (the sheet drew it under it); the handle does not scroll.
bool paint_tag_overlay(const UiGuildCardScene& s, const Theme& theme, PaintStream* paint) noexcept {
    UiPaint p{paint, theme};
    const UiRect clip = tag_clip(s);
    const float middle = (clip.left + clip.right) * .5f;
    p.clip(clip).rounded({middle - kUiTouchHandleWidth * .5f, clip.top + kUiTouchHandleTop,
                          middle + kUiTouchHandleWidth * .5f, clip.top + kUiTouchHandleTop + kUiTouchHandleHeight},
                         theme.tokens.text.normal, kUiTouchHandleHeight * .5f);
    for (u32 i = 0; p && i < s.shown_games; ++i) {
        if (!s.game_high[i]) continue;
        const auto g = tag_at(s, s.games[i]);
        const UiRect disc{g.right + 4 - kTagMarker, g.top - 4, g.right + 4, g.top - 4 + kTagMarker};
        const float cx = (disc.left + disc.right) * .5f, cy = (disc.top + disc.bottom) * .5f, half = kTagFlame * .5f;
        const Color flame = theme.tokens.accent.game_activity;
        p.rounded(disc, theme.surface_high, theme.scale.radius_full)
            .use<ui_icon_paint_styled>(UiIcon::flame, UiRect{cx - half, cy - half, cx + half, cy + half},
                                       UiIconStyle{flame, flame, 0});
    }
    return p.end();
}

bool tag_text(const UiGuildCardScene& s, const Theme& theme, UiTextOutput* out) noexcept {
    const UiRect clip = tag_clip(s);
    UiTextPen<UiTextClip::region> text{out, s.widgets, clip};
    const auto owner = s.owner.handle;
    const Color strong = theme.tokens.text.normal, muted = theme.tokens.text.muted;
    if (!head_text(s, out, text, clip, strong, muted, true, tag_at)) return text.ok();
    text(owner, {s.name_text, s.name_bytes}, tag_at(s, s.name), strong, kTagNameStyle)(
        owner, {s.online_text, s.online_bytes}, tag_at(s, s.online), muted, kTagInfoStyle)(
        owner, {s.members_text, s.members_bytes}, tag_at(s, s.members), muted, kTagInfoStyle)(
        owner, {s.established_text, s.established_bytes}, tag_at(s, s.established), muted, kTagInfoStyle)(
        owner, {s.description_text, s.description_bytes}, tag_at(s, s.description), muted, kTagInfoStyle,
        ui_text_wrap)(
        owner, {s.game_name_text[0], s.game_name_bytes[0]}, tag_at(s, s.game_name), strong, kInfoStyle)(
        owner, {s.games_more_text, s.games_more_bytes}, tag_at(s, s.games_more), theme.tokens.overlay.text,
        kTextStyleSizeCodeXs, ui_text_center);
    for (u32 i = 0; i < s.visible_traits; ++i) {
        const auto r = tag_at(s, s.traits[i]);
        const float lead = trait_has_emoji(s, i) ? kEmoji + kEmojiGap : 0;
        // A Unicode emoji is text in its square; a custom one is the host's media.
        if (s.trait_emoji_bytes[i])
            text(owner, {s.trait_emoji[i], s.trait_emoji_bytes[i]}, tag_at(s, trait_emoji_square(s, i)), strong,
                 kInfoStyle, ui_text_center);
        text(owner, {s.trait_text[i], s.trait_bytes[i]},
             {r.left + kTraitInset + lead, r.top, r.right - kTraitInset, r.bottom}, strong, kInfoStyle);
    }
    const auto more = tag_at(s, s.overflow);
    text(owner, {s.overflow_text, s.overflow_bytes},
         {more.left + kTraitInset, more.top, more.right - kTraitInset, more.bottom}, strong, kInfoStyle);
    return text(owner, action_label(s.action), tag_at(s, s.button), theme.tokens.text.on_accent, text_style_bold,
                ui_text_center)
        .ok();
}

bool tag_media(const UiGuildCardScene& s, u32 index, UiGuildCardMedia* output) noexcept {
    const UiRect clip = tag_clip(s);
    if (index == 0 && media_asset_key_valid(s.icon_key) && s.phase != UiGuildCardPhase::loading) {
        *output = {s.icon_key, tag_at(s, s.icon), clip, kTagIconRadius, 1};
        return true;
    }
    // Game pictures sit inside their 1 DIP edge; the one under "+N" shows through the official 72% scrim.
    const auto inset = [](UiRect r) noexcept {
        return UiRect{r.left + kGameEdge, r.top + kGameEdge, r.right - kGameEdge, r.bottom - kGameEdge};
    };
    if (index >= kUiGuildCardGameMedia && index - kUiGuildCardGameMedia < s.shown_games &&
        media_asset_key_valid(s.game_keys[index - kUiGuildCardGameMedia])) {
        *output = {s.game_keys[index - kUiGuildCardGameMedia], inset(tag_at(s, s.games[index - kUiGuildCardGameMedia])),
                   clip, kGameRadius - kGameEdge, 1};
        return true;
    }
    if (index == kUiGuildCardGamesMoreMedia && media_asset_key_valid(s.games_more_keys[0]) &&
        ui_rect_has_area(s.games_more)) {
        *output = {s.games_more_keys[0], inset(tag_at(s, s.games_more)), clip, kGameRadius - kGameEdge, kGamesMoreShow};
        return true;
    }
    if (index >= kUiGuildCardTraitEmojiMedia && index - kUiGuildCardTraitEmojiMedia < s.visible_traits &&
        media_asset_key_valid(s.trait_emoji_keys[index - kUiGuildCardTraitEmojiMedia])) {
        const u32 i = index - kUiGuildCardTraitEmojiMedia;
        *output = {s.trait_emoji_keys[i], tag_at(s, trait_emoji_square(s, i)), clip, 0, 1};
        return true;
    }
    if (index == kUiGuildCardBannerMedia && media_asset_key_valid(s.banner_key)) {
        // Centred cover fit under the sheet's rounded top corners.
        const UiRect r = at(s, s.banner);
        *output = {s.banner_key, r, tag_banner_clip(s), 0, 1, {r.left, r.top, r.right, r.bottom + kUiTouchSheetRadius},
                   kUiTouchSheetRadius, true};
        return true;
    }
    return false;
}
#endif
} // namespace

bool ui_guild_card_show(UiGuildCardScene* s, u64 identity, const UiGuildCardContent& content, const UiRect& anchor,
                        const UiRect& viewport, u64 now_ms, bool reduced_motion, UiTextMeasureCache* cache) noexcept {
    if (!identity || !ui_rect_valid(viewport) || !ui_rect_has_area(viewport) ||
        !ui_hover_card_initialize(*s, utf8_literal("Server profile"))) {
        if (s->active) ui_hover_card_close(s);
        return false;
    }
    const bool fresh = !s->active || s->identity != identity;
    s->identity = identity;
    s->anchor = ui_rect_has_area(anchor) ? anchor : UiRect{viewport.left, viewport.top, viewport.left + 1, viewport.top + 1};
    s->viewport = viewport;
    s->phase = content.phase;
    s->action = content.phase == UiGuildCardPhase::ready ? content.action : UiGuildCardAction::none;
    s->name_bytes = utf8_copy_truncated(s->name_text, kUiGuildCardNameBytes, content.name);
    s->description_bytes = utf8_copy_truncated(s->description_text, kUiGuildCardDescriptionBytes, content.description);
    s->tag_bytes = utf8_copy_truncated(s->tag, kUiGuildCardTagBytes, content.tag);
    s->trait_count = minimum(content.trait_count, kUiGuildCardTraits);
    for (u32 i = 0; i < s->trait_count; ++i) {
        s->trait_bytes[i] = utf8_copy_truncated(s->trait_text[i], kUiGuildCardTraitBytes, content.traits[i]);
        s->trait_emoji_bytes[i] = utf8_copy_truncated(s->trait_emoji[i], kUiGuildCardEmojiBytes, content.trait_emoji[i]);
        s->trait_emoji_keys[i] = s->trait_emoji_bytes[i] ? MediaAssetKey{} : content.trait_emoji_media[i];
    }
    u32 bytes = decimal_write_grouped(s->online_text, content.online_count);
    copy_bytes(s->online_text + bytes, " Online", 7);
    s->online_bytes = bytes + 7;
    bytes = decimal_write_grouped(s->members_text, content.member_count);
    const u32 noun = content.member_count == 1 ? 7u : 8u;
    copy_bytes(s->members_text + bytes, " Members", noun);
    s->members_bytes = bytes + noun;
    s->established_bytes = established(content.guild_id, s->established_text);
    s->banner_color = content.banner_color;
    s->has_banner_color = content.has_banner_color;
    s->server_badge_kind = ui_guild_card_badge(content.server);
    s->boost_tier = minimum<u8>(content.server.premium_tier, 3);
    s->boosted = content.server.boosts || content.server.premium_tier;
    s->icon_key = content.icon;
    s->badge_key = content.badge;
    s->banner_key = content.phase == UiGuildCardPhase::ready ? content.banner : MediaAssetKey{};
    s->game_count = content.phase == UiGuildCardPhase::ready ? content.game_count : 0;
    s->shown_games = minimum(s->game_count, kUiGuildCardGames);
    for (u32 i = 0; i < kUiGuildCardGames; ++i) {
        s->game_keys[i] = i < s->shown_games ? content.games[i] : MediaAssetKey{};
        s->game_high[i] = i < s->shown_games && content.game_high[i];
        s->game_name_bytes[i] =
            i < s->shown_games ? utf8_copy_truncated(s->game_name_text[i], kUiGuildCardGameNameBytes, content.game_names[i])
                               : 0;
    }
    for (u32 i = 0; i < kUiGuildCardGamesMore; ++i)
        s->games_more_keys[i] = s->game_count > s->shown_games ? content.games_more_icons[i] : MediaAssetKey{};
    s->games_more_hint_bytes = s->game_count > s->shown_games
                                   ? utf8_copy_truncated(s->games_more_hint, sizeof(s->games_more_hint),
                                                         content.games_more_names)
                                   : 0;
    s->badge_hint_bytes = badge_hint(content.server, s->server_badge_kind, s->badge_hint);
    s->pinned = content.pinned;
#if defined(MAICORD_TOUCH_SHELL)
    const bool was_sheet = s->sheet.active, was_tag = s->tag_sheet.active;
    s->sheet.active = s->adopt.active = s->tag_sheet.active = false;
    if (content.sheet) {
        show_sheet(*s, *content.sheet, viewport, fresh || !was_sheet, cache);
    } else if (content.adopt) {
        show_adopt(*s, content, viewport, cache);
    } else if (content.tag_sheet) {
        show_tag(*s, viewport, fresh || !was_tag, cache);
    } else
#endif
    {
        const float height = layout_relative(*s, cache);
        s->settled = s->pinned ? UiRect{s->anchor.left, s->anchor.top, s->anchor.left + kW, s->anchor.top + height}
                               : place(s->anchor, viewport, height);
        if (fresh && !s->pinned) ui_hover_card_restart(s, kEntrance, now_ms, reduced_motion);
        s->progress = s->pinned ? 1.f : s->entrance.value;
        place_panel(*s);
    }
    if (!ui_widget_manager_layout_rectangle(&s->widgets, viewport).ok()) {
        ui_hover_card_close(s);
        return false;
    }
    u64 hash = hash64_mix(kHash64Seed, identity);
    hash = hash64_words(hash, s->name_text, s->name_bytes);
    hash = hash64_words(hash, s->description_text, s->description_bytes);
    hash = hash64_words(hash, s->tag, s->tag_bytes);
    hash = hash64_words(hash, s->online_text, s->online_bytes);
    hash = hash64_words(hash, s->members_text, s->members_bytes);
    for (u32 i = 0; i < s->trait_count; ++i) hash = hash64_words(hash, s->trait_text[i], s->trait_bytes[i]);
    hash = hash64_words(hash, &s->icon_key, sizeof(s->icon_key));
    hash = hash64_words(hash, &s->badge_key, sizeof(s->badge_key));
    hash = hash64_words(hash, &s->banner_key, sizeof(s->banner_key));
    hash = hash64_words(hash, s->game_keys, sizeof(s->game_keys));
    hash = hash64_words(hash, s->games_more_keys, sizeof(s->games_more_keys));
    hash = hash64_words(hash, s->game_high, sizeof(s->game_high));
    hash = hash64_words(hash, s->trait_emoji_keys, sizeof(s->trait_emoji_keys));
    for (u32 i = 0; i < s->trait_count; ++i)
        hash = hash64_words(hash, s->trait_emoji[i], s->trait_emoji_bytes[i]);
    for (u32 i = 0; i < s->shown_games; ++i)
        hash = hash64_words(hash, s->game_name_text[i], s->game_name_bytes[i]);
    hash = hash64_mix(hash, s->game_count);
    hash = hash64_words(hash, &s->panel, sizeof(s->panel));
    hash = hash64_mix(hash, (u64{s->banner_color} << 16) | (u64{static_cast<u8>(s->phase)} << 8) |
                                (u64{static_cast<u8>(s->action)} << 1) | (s->has_banner_color ? 1u : 0u) |
                                (u64{static_cast<u8>(s->server_badge_kind)} << 48) | (u64{s->boost_tier} << 56) |
                                (u64{s->boosted} << 60));
#if defined(MAICORD_TOUCH_SHELL)
    if (s->sheet.active) hash = hash64_words(hash, &s->sheet, sizeof(s->sheet));
    if (s->adopt.active) hash = hash64_words(hash, &s->adopt, sizeof(s->adopt));
    if (s->tag_sheet.active) hash = hash64_words(hash, &s->tag_sheet, sizeof(s->tag_sheet));
#endif
    ui_hover_card_publish(s, hash);
    return true;
}

bool ui_guild_card_tick(UiGuildCardScene* s, u64 now_ms, bool reduced_motion) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    // The sheet's switch flip (touch_switch.hpp) moves on the frame clock.
    if (s->sheet.active) {
        if (!ui_touch_switch_tick(&s->sheet.flip, now_ms, reduced_motion)) return false;
        ++s->revision;
        return true;
    }
    if (s->adopt.active || s->tag_sheet.active) return false;
#endif
    if (!ui_hover_card_advance(s, kEntrance, now_ms, reduced_motion)) return false;
    place_panel(*s);
    ++s->revision;
    return true;
}

u64 ui_guild_card_next_wake(const UiGuildCardScene& s, bool reduced_motion) noexcept {
    return ui_hover_card_next_wake(s, kEntrance, reduced_motion);
}

UiGuildCardControl ui_guild_card_hit(const UiGuildCardScene& s, float x, float y) noexcept {
    if (!s.active) return UiGuildCardControl::none;
#if defined(MAICORD_TOUCH_SHELL)
    if (s.sheet.active) return UiGuildCardControl::none;
    if (s.tag_sheet.active) return tag_hit(s, x, y);
    if (s.adopt.active && s.action == UiGuildCardAction::adopt && ui_rect_contains(at(s, s.button), x, y))
        return UiGuildCardControl::action;
#endif
    if (s.action == UiGuildCardAction::go_to_server || s.action == UiGuildCardAction::join)
        if (ui_rect_contains(at(s, s.button), x, y)) return UiGuildCardControl::action;
    if (s.phase == UiGuildCardPhase::failed && ui_rect_contains(s.panel, x, y))
        return UiGuildCardControl::retry;
    return UiGuildCardControl::none;
}

#if defined(MAICORD_TOUCH_SHELL)
UiGuildSheetTarget ui_guild_card_sheet_hit(const UiGuildCardScene& s, float x, float y) noexcept {
    const auto& g = s.sheet;
    if (!s.active || !g.active || !ui_rect_contains(sheet_clip(s), x, y)) return UiGuildSheetTarget::none;
    for (u32 i = 0; i < kUiGuildSheetTiles; ++i)
        if (ui_rect_has_area(g.tiles[i]) && ui_rect_contains(sheet_at(s, g.tiles[i]), x, y))
            return static_cast<UiGuildSheetTarget>(i + static_cast<u32>(UiGuildSheetTarget::boosts));
    for (u32 i = 0; i < kUiGuildSheetRows; ++i)
        if (ui_rect_has_area(g.rows[i]) && ui_rect_contains(sheet_at(s, g.rows[i]), x, y))
            return static_cast<UiGuildSheetTarget>(i + static_cast<u32>(UiGuildSheetTarget::mark_read));
    return UiGuildSheetTarget::none;
}

UiRect ui_guild_card_sheet_tile(const UiGuildCardScene& s, float x, float y) noexcept {
    const UiGuildSheetTarget target = ui_guild_card_sheet_hit(s, x, y);
    const u32 i = static_cast<u32>(target) - static_cast<u32>(UiGuildSheetTarget::boosts);
    if (target == UiGuildSheetTarget::none || i >= kUiGuildSheetTiles) return {};
    const UiRect tile = sheet_at(s, s.sheet.tiles[i]), label = sheet_at(s, s.sheet.tile_labels[i]);
    return {minimum(tile.left, label.left), tile.top, maximum(tile.right, label.right), label.bottom};
}

bool ui_guild_card_sheet_range(const UiGuildCardScene& s, float* scroll, float* content) noexcept {
    if (!s.active || !(s.sheet.active || s.tag_sheet.active)) return false;
    *scroll = s.sheet.active ? s.sheet.scroll : s.tag_sheet.scroll;
    *content = s.sheet.active ? s.sheet.content : s.tag_sheet.content;
    return true;
}

UiRect ui_guild_card_sheet_view(const UiGuildCardScene& s) noexcept {
    return s.sheet.active ? sheet_clip(s) : tag_clip(s);
}

bool ui_guild_card_sheet_scroll(UiGuildCardScene* s, float offset) noexcept {
    float scrolled = 0, content = 0;
    if (!ui_guild_card_sheet_range(*s, &scrolled, &content)) return false;
    const float scroll = clamp_value(offset, 0.f, maximum(0.f, content - ui_rect_height(s->settled)));
    if (scroll == scrolled) return false;
    (s->sheet.active ? s->sheet.scroll : s->tag_sheet.scroll) = scroll;
    ++s->revision;
    return true;
}
#endif

bool ui_guild_card_hint(const UiGuildCardScene& s, float x, float y, UiGuildCardHint* output) noexcept {
    if (!s.active || s.phase != UiGuildCardPhase::ready) return false;
#if defined(MAICORD_TOUCH_SHELL)
    if (s.sheet.active || s.adopt.active || s.tag_sheet.active) return false;
#endif
    const auto over = [&](const UiRect& r, UiGuildCardHintKind kind, Utf8View text, u32 index) noexcept {
        const auto anchor = ui_rect_has_area(r) ? ui_rect_intersection(at(s, r), s.panel) : UiRect{};
        if (!text.bytes || !ui_rect_has_area(anchor) || !ui_rect_contains(anchor, x, y)) return false;
        *output = {kind, index, anchor, text, {}};
        return true;
    };
    if (over(s.server_badge, UiGuildCardHintKind::server_badge, {s.badge_hint, s.badge_hint_bytes}, 0) ||
        over(s.overflow, UiGuildCardHintKind::traits, {s.overflow_hint, s.overflow_hint_bytes}, 0))
        return true;
    if (over(s.games_more, UiGuildCardHintKind::games, {s.games_more_hint, s.games_more_hint_bytes}, 0)) {
        output->media = {s.games_more_keys, kUiGuildCardGamesMore};
        return true;
    }
    // A lone game's name stands beside it: its icon offers none.
    for (u32 i = 0; i < s.shown_games && !ui_rect_has_area(s.game_name); ++i)
        if (over(s.games[i], UiGuildCardHintKind::game, {s.game_name_text[i], s.game_name_bytes[i]}, i))
            return true;
    return false;
}

u32 ui_guild_card_visible_traits(const float* widths, u32 count, float overflow_width, float width, u32 lines) noexcept {
    if (!widths || !count || !lines) return 0;
    // Math.round of the non-negative sums the official list compares.
    const auto rounded = [](float value) noexcept { return static_cast<float>(static_cast<u32>(value + .5f)); };
    u32 line = 0, last = 0;
    float x = 0;
    for (u32 i = 0; i < count; ++i) {
        const float w = widths[i];
        if (!(w >= 0 && w <= width)) continue;
        const bool last_line = line == lines - 1;
        const float reserve = last_line && i + 1 < count ? overflow_width + kUiGuildCardTraitGap : 0;
        if (!(rounded(x + w + reserve) < rounded(width))) {
            if (last_line) break;
            ++line;
            x = 0;
        }
        last = i;
        x += w + kUiGuildCardTraitGap;
    }
    return last + 1;
}

UiGuildCardBadge ui_guild_card_badge(const UiGuildCardServer& server) noexcept {
    if (server.verified) return UiGuildCardBadge::verified;
    if (server.partnered) return UiGuildCardBadge::partnered;
    if (server.community)
        return server.discoverable ? UiGuildCardBadge::discoverable : UiGuildCardBadge::community;
    return server.boosts || server.premium_tier ? UiGuildCardBadge::boost : UiGuildCardBadge::none;
}

bool ui_guild_card_set_hover(UiGuildCardScene* s, float x, float y) noexcept {
    return ui_hover_card_set_hovered(s, ui_guild_card_hit(*s, x, y) == UiGuildCardControl::action);
}

bool ui_guild_card_spinner_visible(const UiGuildCardScene& s) noexcept {
    return s.active && s.phase == UiGuildCardPhase::loading
#if defined(MAICORD_TOUCH_SHELL)
           && !s.sheet.active && !s.adopt.active
#endif
        ;
}

bool ui_guild_card_media(const UiGuildCardScene& s, u32 index, UiGuildCardMedia* output) noexcept {
    if (!s.active) return false;
#if defined(MAICORD_TOUCH_SHELL)
    if (s.sheet.active) return sheet_media(s, index, output);
    if (s.adopt.active) return adopt_media(s, index, output);
    if (s.tag_sheet.active) return tag_media(s, index, output);
#endif
    if (index == 0 && media_asset_key_valid(s.icon_key) && s.phase != UiGuildCardPhase::loading) {
        const auto r = at(s, s.icon);
        *output = {s.icon_key, r, s.panel, 18, clamp_unit(s.progress)};
        return true;
    }
    if (index == 1 && media_asset_key_valid(s.badge_key) && ui_rect_has_area(s.tag_badge)) {
        const auto r = at(s, s.tag_badge);
        *output = {s.badge_key, r, s.panel, 0, clamp_unit(s.progress)};
        return true;
    }
    // Game pictures sit inside their 1 DIP edge; the one under "+N" shows through the official 72% scrim.
    const auto inset = [](UiRect r) noexcept {
        return UiRect{r.left + kGameEdge, r.top + kGameEdge, r.right - kGameEdge, r.bottom - kGameEdge};
    };
    if (index >= kUiGuildCardGameMedia && index - kUiGuildCardGameMedia < s.shown_games &&
        media_asset_key_valid(s.game_keys[index - kUiGuildCardGameMedia])) {
        const auto r = inset(at(s, s.games[index - kUiGuildCardGameMedia]));
        *output = {s.game_keys[index - kUiGuildCardGameMedia], r, s.panel, kGameRadius - kGameEdge,
                   clamp_unit(s.progress)};
        return true;
    }
    if (index == kUiGuildCardGamesMoreMedia && media_asset_key_valid(s.games_more_keys[0]) &&
        ui_rect_has_area(s.games_more)) {
        *output = {s.games_more_keys[0], inset(at(s, s.games_more)), s.panel, kGameRadius - kGameEdge,
                   clamp_unit(s.progress) * kGamesMoreShow};
        return true;
    }
    if (index >= kUiGuildCardTraitEmojiMedia && index - kUiGuildCardTraitEmojiMedia < s.visible_traits &&
        media_asset_key_valid(s.trait_emoji_keys[index - kUiGuildCardTraitEmojiMedia])) {
        const u32 i = index - kUiGuildCardTraitEmojiMedia;
        *output = {s.trait_emoji_keys[i], at(s, trait_emoji_square(s, i)), s.panel, 0, clamp_unit(s.progress)};
        return true;
    }
    if (index == kUiGuildCardBannerMedia && media_asset_key_valid(s.banner_key)) {
        // Centred cover fit; the card rounds its top corners.
        const auto r = at(s, s.banner);
        *output = {s.banner_key, r, ui_rect_intersection(r, s.panel), 0, clamp_unit(s.progress),
                   {r.left, r.top, r.right, r.bottom + kRadius}, kRadius, true};
        return true;
    }
    return false;
}

Color ui_guild_card_banner_highlight(Color base) noexcept {
    // chroma.brighten(1.75): CIELAB L* + 31.5, about +0.27 Oklab lightness.
    auto lab = background_color_oklab(base);
    lab.lightness = lab.lightness + .27 < 1 ? lab.lightness + .27 : 1.;
    return background_color_from_oklab(lab, base.alpha);
}

u32 ui_guild_card_desaturate(u32 rgb, float saturation) noexcept {
    if (!(saturation < 1)) return rgb;
    auto hsl = background_color_hsl(color_from_rgb24(rgb));
    hsl.saturation *= saturation > 0 ? saturation : 0;
    const Color c = background_color_from_hsl(hsl);
    // tinycolor's hex: each channel rounded to a byte.
    const auto byte = [](float v) noexcept {
        return static_cast<u32>((v < 0 ? 0 : v > 1 ? 1 : v) * 255 + .5f);
    };
    return byte(c.red) << 16 | byte(c.green) << 8 | byte(c.blue);
}

bool ui_guild_profile_banner_paint(PaintStream* paint, const UiRect& rectangle, Color base, float radius,
                                   float gradient_height) noexcept {
    return paint_stream_push_banner_glow(paint, rectangle, base, ui_guild_card_banner_highlight(base), radius,
                                         gradient_height > 0 ? gradient_height : ui_rect_height(rectangle));
}

bool ui_guild_badge_paint(PaintStream* paint, const UiRect& badge, UiGuildCardBadge kind, u8 boost_tier,
                          bool boosted, const Theme& theme, float alpha) noexcept {
    // A filled scalloped badge with its mark: the boost gem by level, a check, a star, or the community house (a
    // public server's compass), in the boosting pink while the server has boosts.
    const Color on = theme.tokens.text.on_accent;
    const bool lit = boosted && (kind == UiGuildCardBadge::community || kind == UiGuildCardBadge::discoverable);
    Color shape = theme.tokens.accent.boost_badge, mark = on;
    UiIcon glyph = UiIcon::boost;
    float glyph_size = 14;
    switch (kind) {
    case UiGuildCardBadge::boost:
        mark = boost_tier == 3 ? theme.tokens.accent.boost : on;
        if (!boost_tier) mark.alpha *= .2f;
        break;
    case UiGuildCardBadge::verified:
        shape = theme.tokens.accent.success;
        glyph = UiIcon::check;
        break;
    case UiGuildCardBadge::partnered:
        shape = theme.tokens.accent.app_badge;
        glyph = UiIcon::favorite;
        break;
    default:
        shape = lit ? theme.tokens.accent.boost : theme.tokens.text.normal;
        mark = lit ? on : theme.tokens.background.floating;
        glyph = kind == UiGuildCardBadge::discoverable ? UiIcon::compass : UiIcon::home;
        glyph_size = 12;
        break;
    }
    shape = ui_theme_color_alpha(shape, alpha);
    // The outline spans 18.2 of its 24 unit box: a 22 DIP box draws an 18 DIP badge with its stroke.
    const float scale = ui_rect_width(badge) / kServerBadge, box = 11 * scale, half = glyph_size * scale * .5f;
    const float cx = (badge.left + badge.right) * .5f, cy = (badge.top + badge.bottom) * .5f;
    return ui_icon_paint_styled(paint, UiIcon::badge_check, UiRect{cx - box, cy - box, cx + box, cy + box},
                                UiIconStyle{shape, shape, 0}) &&
           ui_icon_paint(paint, glyph, {cx - half, cy - half, cx + half, cy + half}, ui_theme_color_alpha(mark, alpha));
}

bool ui_guild_card_paint(const UiGuildCardScene& s, const Theme& theme, PaintStream* paint) noexcept {
    if (!s.active) return true;
#if defined(MAICORD_TOUCH_SHELL)
    if (s.sheet.active) return paint_sheet(s, theme, paint);
    if (s.adopt.active) return paint_adopt(s, theme, paint);
    if (s.tag_sheet.active) return paint_tag(s, theme, paint);
#endif
    UiPaint p{paint, theme};
    const float a = clamp_unit(s.progress);
    p.use<ui_hover_card_paint_surface>(s, theme, kRadius).clip(s.panel);
    // Banner: the glow of the brand (else icon) colour, else of the theme's
    // server banner colour, its top corners rounded with the card and its
    // bottom edge square. A custom banner picture (media) covers it.
    const auto banner = at(s, s.banner);
    const Color base = s.has_banner_color ? color_from_rgb24(s.banner_color, a)
                                          : ui_theme_color_alpha(theme.tokens.profile.server_banner, a);
    const UiRect cover{banner.left, banner.top, banner.right, banner.bottom + kRadius};
    return p.clip(banner).use<ui_guild_profile_banner_paint>(cover, base, kRadius, kUiGuildCardBanner).unclip().end();
}

bool ui_guild_card_paint_foreground(const UiGuildCardScene& s, const Theme& theme, PaintStream* paint) noexcept {
    if (!s.active) return true;
#if defined(MAICORD_TOUCH_SHELL)
    if (s.sheet.active || s.adopt.active) return true;
    if (s.tag_sheet.active) return paint_tag_foreground(s, theme, paint);
#endif
    UiPaint p{paint, theme};
    const float a = clamp_unit(s.progress);
    const Color fill = ui_theme_color_alpha(theme.tokens.background.floating, a);
    p.clip(s.panel);
    // Icon: a ring in the card colour, then the plate the host's icon covers.
    p.rounded(at(s, s.icon_ring), fill, theme.scale.radius_xl + kRing)
        .rounded(at(s, s.icon), ui_theme_color_alpha(theme.surface_high, a), theme.scale.radius_xl);
    if (s.phase == UiGuildCardPhase::loading)
        p.spinner(at(s, s.status_icon), ui_theme_color_alpha(theme.tokens.text.normal, a), s.spinner_phase);
    if (s.phase == UiGuildCardPhase::private_profile || s.phase == UiGuildCardPhase::failed)
        p.icon(s.phase == UiGuildCardPhase::private_profile ? UiIcon::lock : UiIcon::warning, at(s, s.status_icon),
               ui_theme_color_alpha(theme.tokens.text.muted, a));
    if (ui_rect_has_area(s.server_badge))
        p.use<ui_guild_badge_paint>(at(s, s.server_badge), s.server_badge_kind, s.boost_tier, s.boosted, theme, a);
    // The tag chip as beside an author's name: the muted fill, no border.
    if (ui_rect_has_area(s.tag_chip))
        p.rounded(at(s, s.tag_chip), ui_theme_color_alpha(theme.tokens.fill.muted, a), theme.scale.radius_sm);
    if (ui_rect_has_area(s.online_dot))
        p.rounded(at(s, s.online_dot), ui_theme_color_alpha(theme.tokens.status.online, a), theme.scale.radius_full)
            .rounded(at(s, s.members_dot), ui_theme_color_alpha(theme.tokens.status.offline, a),
                     theme.scale.radius_full);
    const Color outline = ui_theme_color_alpha(theme.tokens.border.outline, a);
    for (u32 i = 0; p && i < s.visible_traits; ++i)
        p.rounded_border(at(s, s.traits[i]), Color{}, outline, theme.scale.radius_full, 1);
    if (ui_rect_has_area(s.overflow))
        p.rounded_border(at(s, s.overflow), Color{}, outline, theme.scale.radius_full, 1);
    // Game pictures (the host's media) sit inside a faint 1 DIP edge; "+N" darkens the next one.
    const Color edge = ui_theme_color_alpha(theme.tokens.border.muted, a);
    for (u32 i = 0; p && i < s.shown_games; ++i)
        p.rounded_border(at(s, s.games[i]), ui_theme_color_alpha(theme.surface_high, a), edge, kGameRadius,
                         kGameEdge);
    if (ui_rect_has_area(s.games_more))
        p.rounded_border(at(s, s.games_more), ui_theme_color_alpha(theme.tokens.overlay.scrim_strong, a), edge,
                         kGameRadius, kGameEdge);
    if (ui_rect_has_area(s.button))
        p.rounded(at(s, s.button),
                  ui_theme_color_alpha(ui_hover_card_button_color(s, theme),
                                       s.action == UiGuildCardAction::joining ? a * .5f : a),
                  theme.scale.radius_md);
    return p.end();
}

bool ui_guild_card_paint_overlay(const UiGuildCardScene& s, const Theme& theme, PaintStream* paint) noexcept {
    if (!s.active) return true;
#if defined(MAICORD_TOUCH_SHELL)
    if (s.sheet.active || s.adopt.active) return true;
    if (s.tag_sheet.active) return paint_tag_overlay(s, theme, paint);
#endif
    UiPaint p{paint, theme};
    const float a = clamp_unit(s.progress);
    p.clip(s.panel);
    // A busy game's marker over its picture's top right corner (4 DIPs past it): a 14 DIP disc in the highest
    // surface around a filled 10 DIP flame.
    for (u32 i = 0; p && i < s.shown_games; ++i) {
        if (!s.game_high[i]) continue;
        const auto g = at(s, s.games[i]);
        const UiRect disc{g.right + 4 - kGameMarker, g.top - 4, g.right + 4, g.top - 4 + kGameMarker};
        const float cx = (disc.left + disc.right) * .5f, cy = (disc.top + disc.bottom) * .5f, half = kGameFlame * .5f;
        const Color flame = ui_theme_color_alpha(theme.tokens.accent.game_activity, a);
        p.rounded(disc, ui_theme_color_alpha(theme.surface_high, a), theme.scale.radius_full)
            .use<ui_icon_paint_styled>(UiIcon::flame, UiRect{cx - half, cy - half, cx + half, cy + half},
                                       UiIconStyle{flame, flame, 0});
    }
    return p.end();
}

// The ready card's plain lines: where each one's text, byte count and panel-relative rectangle sit in the scene,
// its colour (strong, muted, the "+N" overlay's), its sideways inset, text style and text mode.
struct TextLine {
    u16 text, bytes, rect;
    u8 color, inset;
    u32 style, mode;
};
enum : u8 { line_strong, line_muted, line_overlay };
#define MAICORD_CARD_AT(member) narrow_constant<u16, __builtin_offsetof(UiGuildCardScene, member)>()
#define MAICORD_CARD_LINE(text, bytes, rect, color, inset, style, mode) \
    {MAICORD_CARD_AT(text), MAICORD_CARD_AT(bytes), MAICORD_CARD_AT(rect), color, inset, style, mode}
// Before the trait chips (the first six) and after them.
constexpr TextLine kTextLines[]{
    MAICORD_CARD_LINE(name_text, name_bytes, name, line_strong, 0, kNameStyle, 0),
    MAICORD_CARD_LINE(tag, tag_bytes, tag_text, line_strong, 0, kTagStyle, 0),
    MAICORD_CARD_LINE(online_text, online_bytes, online, line_muted, 0, kInfoStyle, 0),
    MAICORD_CARD_LINE(members_text, members_bytes, members, line_muted, 0, kInfoStyle, 0),
    MAICORD_CARD_LINE(established_text, established_bytes, established, line_muted, 0, kInfoStyle, 0),
    MAICORD_CARD_LINE(description_text, description_bytes, description, line_muted, 0, kInfoStyle, ui_text_wrap),
    MAICORD_CARD_LINE(game_name_text, game_name_bytes, game_name, line_strong, 0, kInfoStyle, 0),
    MAICORD_CARD_LINE(games_more_text, games_more_bytes, games_more, line_overlay, 0, kTextStyleSizeCodeXs,
                      ui_text_center),
    MAICORD_CARD_LINE(overflow_text, overflow_bytes, overflow, line_strong, static_cast<u8>(kTraitInset), kInfoStyle, 0),
};
#undef MAICORD_CARD_LINE
#undef MAICORD_CARD_AT
constexpr u32 kLinesBeforeTraits = 6;

bool ui_guild_card_text_output(const UiGuildCardScene& s, const Theme& theme, UiTextOutput* out) noexcept {
    if (!s.active) return true;
#if defined(MAICORD_TOUCH_SHELL)
    if (s.sheet.active) return sheet_text(s, theme, out);
    if (s.adopt.active) return adopt_text(s, theme, out);
    if (s.tag_sheet.active) return tag_text(s, theme, out);
#endif
    // A pinned preview scrolls with its page: its text stays inside the page's visible area.
    const UiRect clip = s.pinned ? ui_rect_intersection(s.panel, s.viewport) : s.panel;
    UiTextPen<UiTextClip::region> text{out, s.widgets, clip};
    const auto owner = s.owner.handle;
    const float a = clamp_unit(s.progress);
    const Color strong = ui_theme_color_alpha(theme.tokens.text.normal, a), muted = ui_theme_color_alpha(theme.tokens.text.muted, a);
    if (!head_text(s, out, text, clip, strong, muted, false, at)) return text.ok();
    const Color colors[]{strong, muted, ui_theme_color_alpha(theme.tokens.overlay.text, a)};
    const auto* base = reinterpret_cast<const u8*>(&s);
    const auto line = [&](const TextLine& row) noexcept {
        const UiRect r = at(s, *reinterpret_cast<const UiRect*>(base + row.rect));
        text(owner, {reinterpret_cast<const char*>(base + row.text), *reinterpret_cast<const u32*>(base + row.bytes)},
             {r.left + row.inset, r.top, r.right - row.inset, r.bottom}, colors[row.color], row.style, row.mode);
    };
    for (u32 i = 0; i < kLinesBeforeTraits; ++i) line(kTextLines[i]);
    for (u32 i = 0; i < s.visible_traits; ++i) {
        const auto r = at(s, s.traits[i]);
        const float lead = trait_has_emoji(s, i) ? kEmoji + kEmojiGap : 0;
        // A Unicode emoji is text in its square; a custom one is the host's media.
        if (s.trait_emoji_bytes[i])
            text(owner, {s.trait_emoji[i], s.trait_emoji_bytes[i]}, at(s, trait_emoji_square(s, i)), strong,
                 kInfoStyle, ui_text_center);
        text(owner, {s.trait_text[i], s.trait_bytes[i]},
             {r.left + kTraitInset + lead, r.top, r.right - kTraitInset, r.bottom}, strong, kInfoStyle);
    }
    for (u32 i = kLinesBeforeTraits; i < sizeof(kTextLines) / sizeof(kTextLines[0]); ++i)
        line(kTextLines[i]);
    return text(owner, action_label(s.action), at(s, s.button), ui_theme_color_alpha(theme.tokens.text.on_accent, a),
                text_style_bold, ui_text_center)
        .ok();
}
} // namespace maicord
