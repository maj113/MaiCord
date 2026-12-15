#include "maicord/ui/account/dm_profile_panel.hpp"

namespace maicord {
namespace {
bool one_to_one(const UiSidePanelInput& in) noexcept { return in.home && in.channel_type == 1; }
} // namespace
UiSidePanelPlan ui_side_panel_plan(const UiSidePanelInput& in) noexcept {
    if (in.friends || (in.home && in.channel_type != 1 && in.channel_type != 3)) return {};
#if defined(MAICORD_TOUCH_SHELL)
    if (in.page)
        return one_to_one(in) ? UiSidePanelPlan{kUiDmProfilePanelWidth, UiSidePanel::profile, false}
                              : UiSidePanelPlan{in.member_width, UiSidePanel::members, false};
#endif
    if (one_to_one(in)) {
        const bool unavailable = in.window_width < kUiDmProfilePanelMinimumWindowWidth;
        return {kUiDmProfilePanelWidth, in.profile_visible && !unavailable ? UiSidePanel::profile : UiSidePanel::none,
                unavailable};
    }
    return {in.member_width, in.members_visible ? UiSidePanel::members : UiSidePanel::none, false};
}
Utf8View ui_side_panel_toggle_label(bool profile, bool unavailable, bool shown) noexcept {
    if (profile)
        return unavailable ? utf8_literal("Show User Profile (Unavailable)")
               : shown     ? utf8_literal("Hide User Profile")
                           : utf8_literal("Show User Profile");
    return shown ? utf8_literal("Hide member list") : utf8_literal("Show member list");
}
bool ui_profile_fetch_due(u64 loaded_at, u64 failed_at, u64 now) noexcept {
    const u64 at = loaded_at > failed_at ? loaded_at : failed_at;
    return !at || now < at || now - at >= kUiProfileFreshMs;
}
} // namespace maicord
