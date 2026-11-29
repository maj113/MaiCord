#pragma once
#include "../chat/composer/commands.hpp"
#include "maicord/model/user/profile.hpp"
#include "maicord/ui/account/profile_scene.hpp"

namespace maicord::app_detail {
// A bot's popular commands for one profile surface (the DM panel, the popout
// and the full profile), copied because the command index may change under
// its views, and what they were resolved from.
struct ProfileCommandSet {
    ProfileCommand commands[kProfileCommandMaximum];
    ProfileString<132> names[kProfileCommandMaximum];
    ProfileString<404> descriptions[kProfileCommandMaximum];
    u64 user, loaded_at, channel, application;
    u32 count, revision;
    // The index answered for this channel: an inactive channel (a selection
    // still settling) or an index on its way is asked again next time.
    bool settled;
};
// Resolves the Commands section of scene (scene->commands views set): the profile's popular command IDs, in that
// order, among the app's root commands loaded for the selected channel (the conversation or server channel),
// without NSFW commands or commands with subcommands. Asking starts loading a missing index; its landing changes the
// catalog revision. Until the index answers (it is loading, or the selected channel is not yet the active channel
// the command index binds to) every call asks again. True when the list changed (the surface lays out again).
// loaded_at is when the profile arrived (zero: not yet). One body for the popout and the DM panel (profile_card.cpp).
bool profile_commands_resolve(ProfileCommandSet* set, ProfileScene* scene, const UserProfile& profile,
                              u64 loaded_at) noexcept;
// A command chip's click: the command (source: its index, which both callers check) goes to the composer.
inline bool profile_commands_insert(const ProfileCommandSet& set, u16 index) noexcept {
    return application_commands_insert(set.application, set.commands[index].id, set.commands[index].name);
}
} // namespace maicord::app_detail
