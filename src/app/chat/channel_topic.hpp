#pragma once
#include "maicord/core/base.hpp"

namespace maicord {
struct MediaAssetKey;
struct NavigationView;
struct UiChannelTopicText;
}

namespace maicord::app_detail {
// The selected channel's topic, parsed once per change of the topic, the channel or the names its mentions show, onto
// the navigation view (and the renderer). Called with each navigation synchronization.
void application_channel_topic_navigation(NavigationView* view) noexcept;
// The desktop header's topic under a DIP point: its link opens through the link rules (the "Leaving MaiCord" warning),
// a user mention opens the profile and a channel mention the channel, as in messages; anywhere else on the topic opens
// the dialog with the whole topic. False when the point is not on the topic.
bool application_channel_topic_click(float x, float y) noexcept;
bool application_channel_topic_hit(float x, float y) noexcept;
// A link or mention of the topic's text on the touch details page under a DIP point, acted on as in the header; false
// for anywhere else.
bool application_channel_topic_tap(float x, float y) noexcept;
// The dialog with the whole topic: the channel's name over the topic in its styles.
bool application_channel_topic_dialog() noexcept;
// The custom emoji the shown topic draws (static frames), at most `capacity`.
u32 application_channel_topic_emoji_media(MediaAssetKey* keys, u32 capacity) noexcept;
// Frees the parsed topic (the account's stores go).
void application_channel_topic_release() noexcept;
}
