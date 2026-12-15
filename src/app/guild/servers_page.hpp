#pragma once
#include "maicord/core/base.hpp"

namespace maicord::app_detail {
#if defined(MAICORD_TOUCH_SHELL)
// The phone's Servers page, opened by the server rail's "+": "Create a place for you and your friends"
// over cards of kinds of server (a hangout, gaming, friends, creators), then "Create a server" and "I have an invite
// link". A card and Create a server open the create dialog (MaiCord has no server templates); the invite link opens
// the join dialog. A content page (application_content_page) in the chat's column. Discord's "Join communities" needs
// server discovery, which MaiCord does not have, so the page leaves it out.
bool application_guild_servers_open() noexcept;
#endif
}
