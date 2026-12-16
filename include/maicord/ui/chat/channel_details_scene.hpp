#pragma once
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/ui/core/widget_manager.hpp"
#include "maicord/ui/theme/touch_table.hpp"
#include "maicord/ui/widgets/icon.hpp"

namespace maicord {
struct ChatStateStore;
struct UiChannelTopicText;
struct MemberListScene;
struct UiTextMeasureCache;
struct UiTextOutput;
struct UserStore;

// The touch shell's channel details page over the chat (DiscordMobileRef.md §2.3): the header's back button and, at
// its end, Search (the touch search page over the channel), the bell (mute and notification settings) and the gear
// (Edit Channel); the channel's identity tile (glyph, name, kind); then the tabs Members, Media, Pins, Threads, Links
// and Files. Members shows the member list's MemberListScene::details as cards, led by an Invite Members card where
// the server takes invites; Media, Links and Files show the channel's search results on that tab (touch_search.hpp:
// the search scene's touch_details). Pins and Threads open their panels over the chat. A channel with a topic shows it
// under its identity, wrapped in its markdown styles, at most kUiChannelDetailsTopicLines lines (then an ellipsis).
enum class UiChannelDetailsTarget : u8 { none, search, notifications, settings, members, media, pins, threads, links,
                                         files, invite };
enum class UiChannelDetailsTab : u8 { members, media, pins, threads, links, files, count };
// The Invite Members card and the gap above it, which lead the members.
inline constexpr float kUiChannelDetailsInviteLead = kUiTouchCardGap + kUiTouchRowHeight;
inline constexpr u32 kUiChannelDetailsTopicLines = 5;
struct UiChannelDetails {
    UiRect search, notifications, settings; // the header's buttons; settings is empty without Manage Channel
    UiRect tile, name, kind;
    // The topic under the identity (empty without one) and the text it shows (borrowed from the input).
    UiRect topic;
    const UiChannelTopicText* topic_text;
    // The tabs on screen, the row scrolled by tabs_scroll; a tab the channel lacks is empty. The row (tab_row, the
    // page's width from the tabs' top to the hairline's bottom) clips the labels and the accent's line.
    UiRect tabs[static_cast<u32>(UiChannelDetailsTab::count)];
    UiRect tab_row;
    UiRect underline, hairline;
    UiRect list; // the members' viewport, or the selected tab's results
    // DIPs the tabs are scrolled left, up to tabs_scroll_maximum: 0 while the six fit the row (Discord's tab bar is a
    // horizontal scroll view that scrolls only when its labels overflow).
    float tabs_scroll, tabs_scroll_maximum;
    u64 channel_id;
    Utf8View kind_label;
    UiIcon glyph;
    UiChannelDetailsTab selected;
    bool invite; // Invite Members leads the members (under Members only)
    u16 name_bytes;
    char name_text[128];
};
struct UiChannelDetailsInput {
    UiRect header, body; // the page header and the page below it
    u64 channel_id;
    // What the channel offers: search also offers Media, Links and Files (the channel's search on those tabs).
    bool search, settings, pins, threads, invite;
    UiChannelDetailsTab selected; // Members, Media, Links or Files; a tab not offered selects Members
    const UiChannelTopicText* topic; // the selected channel's topic, or null
};
// Lays the page out for the channel (its name copied); false when the channel is unknown. The tabs keep 24 DIPs between
// them, closer down to 16 when the six need it; when they do not fit at 16 the row scrolls (tabs_scroll). The row keeps
// its scroll from the previous layout; a newly selected tab scrolls just into view, a new channel starts at the start.
bool ui_channel_details_update(UiChannelDetails*, const UiChannelDetailsInput&, const ChatStateStore&,
                               const UserStore*, UiTextMeasureCache*) noexcept;
// Scrolls the tabs' row to `offset` DIPs, held within 0 and tabs_scroll_maximum; true when the tabs moved.
bool ui_channel_details_scroll_tabs(UiChannelDetails*, float offset) noexcept;
// The box tab `tab`'s label draws in (its measured width and 8 DIPs to spare, which the next tab's gap holds); empty for
// a tab the channel lacks. The row clips it.
UiRect ui_channel_details_label(const UiChannelDetails&, u32 tab) noexcept;
// DIPs of the page that scroll above the first member row: the Invite Members card and its gap, and a card's gap
// when the first row is a member (a group's title row brings its own).
constexpr float ui_channel_details_lead(const UiChannelDetails& details, bool first_member) noexcept {
    return (details.invite ? kUiChannelDetailsInviteLead : 0.f) + (first_member ? kUiTouchCardGap : 0.f);
}
// The Invite Members card with the list scrolled by `scroll` DIPs; empty without it.
UiRect ui_channel_details_invite(const UiChannelDetails&, float scroll) noexcept;
UiChannelDetailsTarget ui_channel_details_hit_test(const UiChannelDetails&, float scroll, float x, float y) noexcept;
// The header's buttons, the tile, the tabs' line and the hairline, and the Invite Members card in the list's clip.
bool ui_channel_details_paint(const UiChannelDetails&, float scroll, const Theme&, PaintStream*) noexcept;
// A member row's piece of its group's card (ui_channel_details_paint_row): its rounded rectangle, which runs a card
// radius past a row that the card continues above or below, so that only the card's first and last rows round. The
// row's nameplate fills the card's width over the row and draws clipped to it (Discord's).
UiRect ui_channel_details_row_card(const MemberListScene&, u32 index, const UiRect& row) noexcept;
// A member row's piece of its group's card: rounded at the top after a title (or the list's start) and at the bottom
// before the next title (or the list's end), a divider from the label inset above every member after the first.
bool ui_channel_details_paint_row(const MemberListScene&, u32 index, const UiRect& row, const Theme&,
                                  PaintStream*) noexcept;
// The name, the kind, the tabs' labels and Invite Members, owned by `owner` of `manager` (the member list's root).
bool ui_channel_details_text_output(const UiChannelDetails&, float scroll, const UiWidgetManager& manager,
                                    UiWidgetHandle owner, const Theme&, UiTextOutput*) noexcept;
} // namespace maicord
#endif