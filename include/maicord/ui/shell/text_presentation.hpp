#pragma once

#include "maicord/ui/shell/navigation_view.hpp"
#include "maicord/ui/core/scene.hpp"
#include "maicord/ui/text/presentation.hpp"

namespace maicord {
struct GuildMemberStore;
struct GuildRailScene;
struct MemberListScene;
struct MessageComposerScene;
struct ShellNavigationScene;
struct UserStore;
struct UiTextMeasureCache;

// A server's acronym as its rail item shows it without an icon: the first
// character of each word ("MaiCord Lab" -> "ML"), at most six; characters
// receives their count (longer acronyms take a smaller face).
Utf8View ui_guild_acronym(const Utf8View& name, const Slice<char>& storage, u32* characters) noexcept;

// A nonzero visual selection projects its channel name and sidebar emphasis;
// the navigation model and selected chat remain unchanged. members names voice
// channel users by their server nickname and role colour.
bool shell_text_presentation_build_output(const UiScene& scene, const ChatStateStore& state,
                                   const NavigationView& navigation, const Theme& theme,
                                   const ShellNavigationScene& channel_scene,
                                   const MessageComposerScene* composer_scene,
                                   const GuildMemberStore* members, UiTextOutput* stream,
                                   const UserStore* users, const GuildRailScene* guild_scene,
                                   u64 visual_selected_channel_id = 0,
                                   // Places the composer option bar's detail after its name.
                                   UiTextMeasureCache* measure = nullptr) noexcept;
// The member list rows alone. Appends without resetting the output.
bool shell_text_presentation_member_output(const MemberListScene& member_scene, const Theme& theme,
                                           UiTextOutput* stream) noexcept;
// The composer's draft or placeholder (or its recording bar), at `composer_text_rectangle` when it has an area, and
// Follow's label on Send. The client projects it after the member list rows, last in the shell, so typing changes no
// other shell text. Appends without resetting the output.
bool shell_text_presentation_composer_output(const MessageComposerScene& composer_scene, const Theme& theme,
                                             const UiRect* composer_text_rectangle, UiTextOutput* stream) noexcept;
} // namespace maicord
