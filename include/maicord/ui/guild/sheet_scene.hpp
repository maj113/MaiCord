#pragma once
#include "maicord/media/core/asset_key.hpp"
#include "maicord/ui/core/geometry.hpp"
#include "maicord/ui/controls/touch_switch.hpp"
#include "maicord/ui/theme/touch_table.hpp"

namespace maicord {

// The server sheet of the touch shell (MAICORD_TOUCH_SHELL; Discord Android's server sheet, DiscordMobileRef.md §2.8
// and capture 03): the server card (UiGuildCardScene) laid out as a bottom sheet's content, as wide as the sheet, its
// top kUiTouchSheetContentTop under the sheet's top and scrolling inside the sheet's height. From the top: the icon,
// badge and name, the description, the Community pill beside the counts; a row of tiles (Boosts, Invite,
// Notifications, Settings); table-row cards (Mark As Read, Channels & Roles | Edit Per-server Profile, Server Tag
// while the account does not wear it, the switches, Report Server, Leave Server); the titled "Developer Mode" and
// "Server Emoji" cards (the last emoji cell is "+N" for the rest). The touch_table.hpp metrics; DIPs.

// What a tap can reach: the tiles, then the rows, in their order on the sheet.
enum class UiGuildSheetTarget : u8 {
    none,
    boosts,
    invite,
    notifications,
    settings,
    mark_read,
    channels_roles,
    profile,
    server_tag,
    show_all,
    hide_muted,
    allow_dms,
    allow_requests,
    report,
    leave,
    copy_id,
    copy_icon,
    count
};
inline constexpr u32 kUiGuildSheetTiles = 4, kUiGuildSheetRows = 12;
constexpr u32 ui_guild_sheet_bit(UiGuildSheetTarget target) noexcept {
    return 1u << static_cast<u32>(target);
}
// A switch row: its state is the content's `on` bit.
constexpr bool ui_guild_sheet_switch(UiGuildSheetTarget target) noexcept {
    return target >= UiGuildSheetTarget::show_all && target <= UiGuildSheetTarget::allow_requests;
}
// The emoji grid: 24 DIP emoji with 4 DIPs of padding (32 apart), up to ten in a row, at most this many shown (capture
// 03: two rows and one emoji, then "+27" in the next cell).
inline constexpr u32 kUiGuildSheetEmoji = 21, kUiGuildSheetEmojiColumns = 10;
inline constexpr float kUiGuildSheetEmojiSize = 24, kUiGuildSheetEmojiPitch = 32;

// The sheet's part of the card's content; the card's own fields give the name, description, counts, badge and icon.
struct UiGuildSheetContent {
    u32 shown; // ui_guild_sheet_bit of each target shown
    u32 on;    // switch rows that are on
    u32 muted; // rows drawn muted: nothing to mark as read, a switch that cannot change now
    Utf8View nickname;
    Utf8View tag; // the server's tag (the Server Tag row's sub-label)
    u32 boosts;  // the server's boosts: the first tile's label ("2 Boosts")
    bool browse; // the row reads "Browse Channels" (a server without onboarding questions)
    bool community;
    MediaAssetKey emoji[kUiGuildSheetEmoji];
    u32 emoji_count; // shown
    u32 emoji_total; // the server's emoji
};

// The laid-out sheet inside UiGuildCardScene (panel-relative rectangles, moved up by `scroll` when drawn).
struct UiGuildSheet {
    UiRect pill, pill_icon, pill_text, tiles[kUiGuildSheetTiles], tile_labels[kUiGuildSheetTiles];
    UiRect rows[kUiGuildSheetRows], cards[4], developer_title, emoji_title, emoji[kUiGuildSheetEmoji], emoji_more;
    MediaAssetKey emoji_keys[kUiGuildSheetEmoji];
    char nickname[64], boosts_text[24], more_text[16], tag[32];
    u32 nickname_bytes, boosts_bytes, more_bytes, emoji_count, tag_bytes;
    u32 shown, on, muted;
#if defined(MAICORD_TOUCH_SHELL)
    UiTouchSwitchMotion flip; // the switch rows' latest flip, keyed by ui_guild_sheet_bit
#endif
    float scroll, content; // DIPs scrolled; the content's height
    bool active, browse, community;
};

// The adopt sheet (capture 26), from the server sheet's Server Tag row: "Server Tag" centred over the prompt, a chat
// preview of three lines (two dimmed sample members around the account's own name wearing the tag chip, "check out my
// tag!") and Adopt Tag across the sheet. The card's icon is the account's avatar, its badge the tag's badge, its
// button the adoption.
struct UiGuildAdopt {
    UiRect title, prompt, avatars[3], names[3], messages[3], chip, chip_badge, chip_text;
    char name[64];
    u32 name_bytes;
    bool active;
};

// The server tag sheet (capture 25; Discord's guild profile sheet), from a tap on a server tag: the card's own fields
// (icon, name, counts, description, game, traits, button) laid out as a sheet's content as wide as the sheet (`width`
// DIPs), under the banner that reaches up under the handle's band. Taller than the screen allows, it scrolls inside the
// sheet (the banner stays and shrinks as the content moves up under it): DIPs scrolled and the content's height.
struct UiGuildTagSheet {
    float scroll, content, width;
    bool active;
};

} // namespace maicord
