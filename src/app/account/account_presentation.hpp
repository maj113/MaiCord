#pragma once
#include "maicord/core/base.hpp"

namespace maicord {

struct UiRect;
struct Utf8View;

namespace app_detail {

UiRect application_viewport_dips() noexcept;
Utf8View application_account_notice() noexcept;
bool synchronize_navigation_view() noexcept;
// When the channel list next changes by itself (a joined thread's activity ends), as a monotonic deadline; 0: never.
u64 application_navigation_next_wake() noexcept;
bool synchronize_shell_widget_scenes() noexcept;
bool synchronize_shell_layout() noexcept;
// The shell header's control flags (pins, threads, DM actions) the selected channel allows now.
u16 shell_header_flags(bool friends) noexcept;
bool rebuild_account_text_cache(bool scroll_refresh = false, bool scroll_moving = false) noexcept;
bool refresh_account_text(bool force = false) noexcept;
bool refresh_account_scroll(bool scroll_moving = false) noexcept;
// A scroll step that moved the member list alone.
bool refresh_account_member_scroll() noexcept;
bool refresh_account_frame() noexcept;

}
}
