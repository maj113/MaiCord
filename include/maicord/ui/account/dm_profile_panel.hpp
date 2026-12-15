#pragma once
#include "maicord/core/slice.hpp"

namespace maicord {
// The side slot beside a conversation: a server channel or group DM shows the
// member list there, a one-to-one DM the recipient's profile (the official
// client's user profile sidebar: a 300 DIP card inset 8 DIPs, only in windows
// at least 1132 DIPs wide). The header toggle and Ctrl+U switch whichever
// applies; each choice is remembered on its own.
inline constexpr float kUiDmProfilePanelWidth = 316.f;
inline constexpr float kUiDmProfilePanelMinimumWindowWidth = 1132.f;
enum class UiSidePanel : u8 { none, members, profile };
inline constexpr u8 kUiSidePanelNoChannel = 0;
struct UiSidePanelInput {
    // The selected channel's type (1 DM, 3 group DM, else a server channel);
    // kUiSidePanelNoChannel when nothing is selected.
    u8 channel_type;
    bool home, friends, members_visible, profile_visible;
    // The member pane width (the host gives the theme's width for a pane never resized) and the window's width.
    float member_width, window_width;
#if defined(MAICORD_TOUCH_SHELL)
    // The touch shell's details page holds the slot as a page of its own: a DM shows the profile and any other channel
    // its members, whatever the window's width and the desktop pane toggles.
    bool page;
#endif
};
struct UiSidePanelPlan {
    // Slot width; nonzero exactly when the header offers the toggle.
    float width;
    // The slot's content (the shell still drops a slot that would leave the
    // chat narrower than kUiShellMinimumMessageWidthDips).
    UiSidePanel panel;
    // The profile cannot show at this window width: the toggle is disabled.
    bool unavailable;
};
UiSidePanelPlan ui_side_panel_plan(const UiSidePanelInput&) noexcept;
// The header toggle's tooltip: for the DM profile or the member list, which
// is shown now.
Utf8View ui_side_panel_toggle_label(bool profile, bool unavailable, bool shown) noexcept;
// Profile fetches (the official client's policy): due when never fetched, or
// a minute after the last one ended, whether it loaded or failed (a 404 or a
// 429 waits the same minute). Times are monotonic milliseconds, zero: never.
inline constexpr u64 kUiProfileFreshMs = 60'000;
bool ui_profile_fetch_due(u64 loaded_at, u64 failed_at, u64 now) noexcept;
} // namespace maicord
