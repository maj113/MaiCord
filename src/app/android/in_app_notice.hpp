#pragma once

#include "maicord/core/base.hpp"

namespace maicord {
struct DesktopNotificationPayload;
struct UiGestureEvent;
}

namespace maicord::app_detail {

// Discord's in-app notification on a phone (ui/widgets/in_app_notice.hpp): a message that notifies while MaiCord is in
// front on another conversation (application_notifications_drain) shows as a card at the top of the window instead of
// the system's notification. A tap opens the message; its chat opening drops its card.
void application_in_app_notice_show(const DesktopNotificationPayload& payload, u64 author_id) noexcept;
#if defined(__ANDROID__)
// Each frame, before the interaction text: moves the card, lays it out and binds it to the renderer.
void application_in_app_notice_synchronize(u64 now_ms) noexcept;
// When the card next moves; zero without one.
u64 application_in_app_notice_next_wake() noexcept;
// A gesture that started on the card is the card's (start_x, start_y: where the first finger went down, DIPs): a tap
// opens its message, an upward drag throws it off. True when the card took it.
bool application_in_app_notice_gesture(const UiGestureEvent& gesture, float start_x, float start_y,
                                       u64 now_us) noexcept;
#endif

}
