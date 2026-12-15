#pragma once
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/protocol/messages/search.hpp"
#include "maicord/ui/layout/scroll_host.hpp"

namespace maicord::app_detail {
// The touch shell's search page: the message search as a page of its own, pushed
// over the page it opens from, with back, the field and Filters in its header and the tabs Messages, Media, Pins,
// Links and Files under it. Opens it for `scope`: a server or a channel or DM by `id`, or every DM (private_channels,
// id 0), its field focused for the keyboard and its suggestions open (with `channel`, the field holds that channel of
// the server as its chip); the stack pushes the page. It takes the search from the details page's results. False
// without an account, with no id for a server or channel, or while it is open.
bool application_touch_search_open(MessageSearchScope scope, u64 id, u64 now_us, u64 channel = 0) noexcept;
// The page over a channel (the chat's search, the details page's): a server's channel searches its server in the
// channel (the field's chip), as the desktop's shortcut does with in:; a DM searches itself.
bool application_touch_search_open_channel(u64 channel_id, u64 now_us) noexcept;
// Whether the page is open (from its push until the stack leaves it).
bool application_touch_search_active() noexcept;
// The stack left the page (back, a swipe): ends its search.
void application_touch_search_close() noexcept;
// The channel details page's Media, Links or Files (channel_details_scene.hpp): the channel's search on that tab
// (MessageSearchTab: has image or video, a file, a link; Userdoccers, Search Guild Messages:
// https://docs.discord.food/resources/message#search-guild-messages), newest first, its results alone filling `body`
// (the details page's list). A server's channel searches its server in: the channel; a DM searches itself. The page
// states its wish as it lays out (MessageSearchTab::messages, or an empty body: none); the search's turn
// (application_search_tick) opens the results for a new wish (a request only then, so a tab loads when it first opens)
// and ends them when the wish goes. While the search page is open the wish waits; its results come back when it closes.
void application_touch_search_details_want(u64 channel, MessageSearchTab tab, const UiRect& body) noexcept;
// A tap on the selected tab again: ends its results, which the search's turn opens anew (a failed search retries).
void application_touch_search_details_reload() noexcept;
// A tap at a DIP point in the details page's results: the search scene's target there (a tile opens the media viewer,
// a file saves or opens, a link opens). False outside them.
bool application_touch_search_details_tap(float x, float y) noexcept;
// The list a finger scrolls at a DIP point: the search page's results or the details page's; none elsewhere.
UiScrollBinding application_touch_search_scroll_list(float x, float y) noexcept;
}
#endif
