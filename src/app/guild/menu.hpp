#pragma once
#include "maicord/ui/shell/popup_scene.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/ui/guild/sheet_scene.hpp"
#endif

namespace maicord::app_detail {
// Server menus: the header popout under the server name above the channel
// list (the official client's server header popout) and the server rows the server
// icon's context menu adds. Rows reach existing features: invites, Server
// Settings (and its pages), channel and category creation, events,
// notification settings, privacy settings, the per-server nickname, Hide
// muted channels, Leave server and Copy server ID. Both menus are ordinary
// context popups owned by PopupOwnerKind::guild with the guild id as owner.

// Popup action range owned by this module (outside every other range).
inline constexpr u32 kGuildMenuActionFirst = 0x474D0000u;
inline constexpr u32 kGuildMenuActionLast = 0x474D00FFu;
constexpr bool application_guild_menu_action(u32 action) noexcept {
    return action >= kGuildMenuActionFirst && action <= kGuildMenuActionLast;
}
// Width of the official client's fixed menu variant.
inline constexpr float kGuildHeaderMenuWidth = 220.0f;
// The official client's popout spacing below the header.
inline constexpr float kGuildHeaderMenuSpacing = 4.0f;

// Opens the popout for the selected server below the header (centred, 4 DIP
// below it), or closes it when it is open. A keyboard request selects the
// first row. False only on failure; nothing to open is not a failure. On a phone (the popup scene's sheets) a tap
// opens the server sheet instead (application_guild_card_open_sheet).
bool application_guild_menu_toggle(bool keyboard) noexcept;
// The header popout for the selected server is the current popup.
bool application_guild_menu_header_open() noexcept;
// Frame time: publishes the open state to the shell header (chevron or X).
void application_guild_menu_synchronize() noexcept;
// Handles an action of this module; the caller has not dismissed the popup.
// Stale or foreign activations are consumed without side effects.
bool application_guild_menu_activate(u32 action) noexcept;

enum class GuildMenuContextGroup : u8 {
    channel_list, // Hide muted channels
    server,       // Server settings (submenu of its pages), Privacy settings, Edit per-server profile
    create,       // Create category (follows Create channel)
};
inline constexpr u32 kGuildMenuContextMaximumRows = 3;
u32 application_guild_menu_context_items(u64 guild_id, GuildMenuContextGroup group, Slice<PopupItem> output) noexcept;

#if defined(MAICORD_TOUCH_SHELL)
// The server sheet's rows and their state for a live guild (sheet_scene.hpp), everything but the boost count; false
// for any other guild. The tiles: Boosts (opening Boost Perks with that settings page's permission), Invite (with a
// channel to invite to), Notifications, Settings (with a permitted page). The rows: Mark As Read (muted while nothing is
// unread), Channels & Roles on a community server (Browse Channels without onboarding questions), Edit Per-server
// Profile (who may change their nickname; the nickname under it), Show All Channels (community channel opt-in, on while
// opt-in is off), Hide Muted Channels, Allow Direct Messages and Allow Message Requests (privacy.*_guild_ids; muted
// until the synced settings load, requests muted while DMs are off), Report Server, Leave Server (not for the owner);
// with Developer Mode Copy Server ID and Copy Server Icon Image Link (with an icon); the server's emoji.
bool application_guild_menu_sheet_content(u64 guild_id, UiGuildSheetContent* content) noexcept;
// A tap on a tile or row of the server sheet; a switch flips at once and the sheet stays, anything else is run after
// the caller closed the sheet. Stale targets (a row the guild no longer offers) change nothing.
void application_guild_menu_sheet_activate(u64 guild_id, UiGuildSheetTarget target) noexcept;
// The server rail's popout: a card beside the server's tile under (x, y) with the server's
// name over Mark As Read (muted while nothing is unread), Notifications and More Options (the server sheet). False
// when it does not open.
bool application_guild_menu_card_open(u64 guild_id, float x, float y) noexcept;
// A tap at (x, y) while the card shows: on a row it runs the row. True when the card goes (a row ran, or the tap fell
// outside it); a tap on its header or a muted row changes nothing.
bool application_guild_menu_card_tap(float x, float y) noexcept;
#endif
}
