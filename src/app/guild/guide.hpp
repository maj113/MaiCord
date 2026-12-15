#pragma once
#include "maicord/core/base.hpp"

namespace maicord {
struct NavigationView;
}

namespace maicord::app_detail {
// The Server Guide (the official clients' new member welcome; Server Guide FAQ,
// https://support.discord.com/hc/en-us/articles/13497665141655): a content page (application_content_page) in place
// of the chat column, opened from the Server Guide row at the top of the channel list. It shows the welcome message
// under its author, "Get Started" with the new-member actions (each in its channel, checked once done) and a progress
// card, then the resource channels; once every action is done, a line says so. A tap on an action or a resource opens
// its channel; a viewing action is done as it opens (POST /guilds/{g}/new-member-action/{c}).
// A server with onboarding is asked for its guide once a session when it is chosen (GET
// /guilds/{g}/new-member-welcome); the row shows while the guide is enabled. Each opening of the page reads the
// account's progress (GET /guilds/{g}/new-member-actions). Requests use the community lane.

void application_guild_guide_navigation(NavigationView*) noexcept;
bool application_guild_guide_open(u64 guild_id) noexcept;
}
