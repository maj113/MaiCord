#pragma once
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/ui/core/geometry.hpp"

namespace maicord {
struct MemberListView;
struct UiGestureEvent;
}
namespace maicord::app_detail {
// The touch shell's channel details page over the selected channel (channel_details_scene.hpp): on the details page
// it lays the page's header out over `members` (the member slot below the page header), publishes it to the member
// list scene and returns the members' viewport under it; elsewhere it withdraws it and returns `members`.
UiRect application_channel_details_update(UiRect members) noexcept;
// The members' list the member list scene shows: `members`, or no rows while Media, Links or Files shows (their search
// results fill the page's list then: touch_search.hpp).
const MemberListView* application_channel_details_members(const MemberListView* members) noexcept;
// A tap on the details page, which the touch shell's host offers first there: runs the page's own controls (the bell's
// channel menu, Edit Channel, Invite Members, the tabs, the Pins and Threads panels, the results of Media, Links and
// Files) and returns true, setting *chat when the chat should show again (the panels open over it); false for the rest
// of the page.
bool application_channel_details_tap(float x, float y, bool* chat) noexcept;
// The tabs' row when its six labels overrun it (Discord's tab bar scrolls): a horizontal pan that starts on the row
// scrolls it and flings it on release, a touch on the flinging row stops it. True when the row took the event; the
// touch shell offers it while the details page is the settled top page, before its back swipe.
bool application_channel_details_gesture(const UiGestureEvent& event, u64 now_us) noexcept;
// Advances the row's fling to now_us; true while it runs.
bool application_channel_details_frame(u64 now_us) noexcept;
}
#endif
