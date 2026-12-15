#pragma once
#include "maicord/app/media/account_media.hpp"
#include "maicord/app/net/rest_client.hpp"
#include "maicord/ui/core/geometry.hpp"
#include "maicord/ui/guild/card_scene.hpp"
#include "maicord/ui/layout/scroll_host.hpp"

#include "maicord/platform/window/event.hpp"

namespace maicord::app_detail {
// Server tag popout: a server tag chip (message author line, profile card)
// opens the server profile popout beside it, filled from
// GET /guilds/{id}/profile: icon, name with the server badge (verified,
// partnered, community or boost level) and tag chip, online and member counts,
// founding month, description and traits, and Go to Server (member) or Join
// (an invite seen in chat, or a discoverable server). Without a brand colour
// the banner takes the icon's dominant colour once the icon is resident. A
// limited profile (50001) shows "Private Server"; other failures retry on click.
// guild_id is not zero (each caller checks).
bool application_guild_card_open(u64 guild_id, UiRect anchor) noexcept;
void application_guild_card_close() noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// Where the touch sheets are on (popup_scene.sheets), the same tap opens the server tag sheet (sheet_scene.hpp,
// Discord Android's guild profile sheet) instead: the profile as the content of a bottom sheet, the banner under the
// handle, scrolling when the screen is not high enough, Adopt Tag for a member who does not wear the tag; a tap on a
// failed read retries it. The touch sheets' presentation slides it in and drags it.
// The tag sheet of a profile's tag (the profile closed to give the sheet the screen): dismissing the sheet (back, a
// drag down, a tap off it) opens that profile again (application_profile_restore).
bool application_guild_card_open_from_profile(u64 guild_id) noexcept;
// The server sheet of a phone (ui/guild/sheet_scene.hpp, Discord Android's server sheet): the card laid out as the
// content of a bottom sheet, with the server's actions (application_guild_menu_sheet_content). Opened by a tap on the
// server's name over the channel list (application_guild_menu_toggle), or by the touch shell's header; the touch
// sheets' presentation slides it in, drags it and closes it (Escape). It reads the profile as the popout does, for the
// description, the counts and the boosts, and shows the server's own name and icon until then. A tap on a switch flips
// it and the sheet stays; any other tile or row closes the sheet and opens what it names.
bool application_guild_card_open_sheet(u64 guild_id) noexcept;
// The sheet's content (the server sheet's or the tag sheet's) is scrolled away from its top: a downward drag scrolls
// it back before it moves the sheet.
bool application_guild_card_sheet_scrolled() noexcept;
// The sheet's content under a DIP point, as a list the touch shell scrolls by finger; none elsewhere.
UiScrollBinding application_guild_card_scroll_list(float x, float y) noexcept;
// The server sheet's tile (with its label) under a DIP point of the card, for its press feedback; empty elsewhere.
UiRect application_guild_card_sheet_tile(float x, float y) noexcept;
#endif
// The community lane's answer for the card: its profile, or its join.
void application_guild_card_response(u64 guild_id, bool join, const RestClientResponse& response,
                                     Utf8View body) noexcept;
// Pointer, wheel and Escape while open; true when consumed.
bool application_guild_card_window_event(const WindowEvent& event) noexcept;
// Per frame: entrance, spinner phase, membership (a finished join navigates).
void application_guild_card_synchronize(u64 now_ms) noexcept;
// The popout's Join, which outlives the popout: the official client's lurking join
// (PUT /guilds/{id}/members/@me?lurker=true&session_id=...), then the
// server's GUILD_CREATE opens it. A CAPTCHA answer opens the challenge in the
// browser and its solved token arms one retry. Polled per frame (the server's
// arrival and the return from the browser repaint) and from the community lane.
void application_guild_card_join_poll(u64 now_ms) noexcept;
// True once for the join retry the solved CAPTCHA must arm.
bool application_guild_card_join_take_captcha(u64 guild_id) noexcept;
// Paint-only spinner phase while loading; null otherwise.
UiGuildCardScene* application_guild_card_spinner_scene() noexcept;
// The icon, tag badge, banner and game pictures (CDN URLs) while shown.
inline constexpr u32 kGuildCardMediaCapacity = 3 + kUiGuildCardGames + kUiGuildCardGamesMore;
struct GuildCardMedia {
    Utf8View url; // Borrowed until the next guild card call.
    MediaAssetKey key;
};
u32 application_guild_card_media(GuildCardMedia (&output)[kGuildCardMediaCapacity]) noexcept;
// The shown traits' custom emoji, and on a touch screen the server sheet's, by key.
#if defined(MAICORD_TOUCH_SHELL)
inline constexpr u32 kGuildCardEmojiCapacity = kUiGuildCardTraits + kUiGuildSheetEmoji;
#else
inline constexpr u32 kGuildCardEmojiCapacity = kUiGuildCardTraits;
#endif
u32 application_guild_card_emoji_media(MediaAssetKey (&output)[kGuildCardEmojiCapacity]) noexcept;
bool application_guild_card_key_current(MediaAssetKey key) noexcept;
// A refused or failed fetch of the icon, badge or banner: logged once per
// opening with its state and codec/HTTP errors (the banner is a JPEG).
void application_guild_card_media_failed(MediaAssetKey key, const AccountMediaRequestResult& result) noexcept;
void application_guild_card_release() noexcept;
}
