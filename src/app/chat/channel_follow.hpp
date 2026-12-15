#pragma once
#include "maicord/app/net/rest_client.hpp"
#include "maicord/ui/chat/composer/message_composer_scene.hpp"

namespace maicord::app_detail {
// Follow, for an announcement channel the account cannot post in, as Discord offers it. The composer
// shows the notice and a Follow button. The button opens a picker of the text channels where the account
// may manage webhooks, by server in the rail's order. A pick sends POST /channels/{id}/followers on the
// DETAILS lane.
inline constexpr Utf8View kChannelFollowNotice =
    utf8_literal("Send this channel's updates to a channel in your server.");
MessageComposerFollow application_channel_follow_mode() noexcept;
bool application_channel_follow_open(const UiRect& anchor) noexcept;
bool application_channel_follow_menu_action(u32 action) noexcept;
bool application_channel_follow_menu_activate(u32 action) noexcept;
// The popup left the picker: its rows' pages go back.
void application_channel_follow_closed() noexcept;
bool application_channel_follow_pending(u64 now_ms) noexcept;
bool application_channel_follow_submit(u64 request_id, u64 now_ms) noexcept;
bool application_channel_follow_response(const RestClientResponse& response, Utf8View body) noexcept;
}
