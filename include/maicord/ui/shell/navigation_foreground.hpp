#pragma once

#include "maicord/ui/theme/background_presentation.hpp"
#include "maicord/ui/shell/navigation_view.hpp"

namespace maicord {

// Navigation remains readable for admitted destinations, including read-only
// threads and thread browser parents. Sending authority does not affect location.
// A muted row stays dimmed while it is unread (its mention badge still shows), as in the official client.
inline Color ui_navigation_foreground(const Theme& theme, const ChannelViewRow& row,
                                      bool selected) noexcept {
    if (selected) return theme.text_primary;
    if (row.muted) {
        auto dimmed = ui_background_muted_text_color(theme);
        dimmed.alpha *= .6f;
        return dimmed;
    }
    if (row.unread) return theme.text_primary;
    if (row.selectable && (row.actions & channel_action_view)) return theme.text_secondary;
    return ui_background_muted_text_color(theme);
}

} // namespace maicord
