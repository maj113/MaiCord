#pragma once

#include "maicord/core/json_reader.hpp"
#include "maicord/model/user/activity.hpp"
#include "maicord/model/user/profile.hpp"

// Decoders for a caller that visits a user, member or presence object for its own members. The caller gathers the
// members below in that visit, so no decoder visits the object a second time.
namespace maicord {

// The member names that an appearance reads from a user object or a guild member object, in the order of
// UserAppearanceMembers::value.
#define MAICORD_USER_APPEARANCE_MEMBERS \
    "bot", "public_flags", "display_name_styles", "avatar_decoration_data", "collectibles", "primary_guild", "avatar", \
        "system"
inline constexpr u32 kUserAppearanceMemberCount = 8;
inline constexpr u32 kUserAppearanceAvatarMember = 6;

struct UserAppearanceMembers {
    // A value without source text: the object does not hold the member.
    JsonValue value[kUserAppearanceMemberCount];
    // The object holds one of the names two times. The decode refuses it.
    bool repeated;

    void take(u32 index, const JsonValue& member) noexcept {
        if (value[index].source.data) repeated = true;
        else value[index] = member;
    }
};

bool user_appearance_decode(const JsonIndexedDocument& doc, const UserAppearanceMembers& members, u64 user_id,
                            u64 guild_id, UserAppearance* output) noexcept;
// The member names of an activity object that the rich-presence decode reads, in the order user_activity_decode
// takes them.
#define MAICORD_USER_ACTIVITY_MEMBERS                                                                              \
    "type", "name", "details", "state", "url", "application_id", "timestamps", "created_at", "party", "assets",     \
        "buttons", "flags", "session_id", "platform", "status_display_type", "sync_id"
inline constexpr u32 kUserActivityMemberCount = 16;
// One activity object into the rich-presence set: `members` holds the first member of each name above (no source
// text when absent), `type` the activity's decoded type. A custom status, an unknown type, an activity without a
// name or a full set adds nothing. False when a nested member (assets, buttons, timestamps, party) is malformed.
bool user_activity_decode(const JsonIndexedDocument& doc, const JsonValue* members, u64 type,
                          UserActivitySet* output) noexcept;
// The `activities` member of a presence (a value without source text: the presence does not hold it), in one visit
// of each activity: the status line and custom status into *appearance, which holds no activity text or status
// emoji yet, and with `rich` the rich-presence set of appearance->user_id (the items past its count keep their
// bytes). False when the status line refuses the list (a malformed activity, or a repeated type, name, details,
// state or emoji): the caller drops the activities. On success *rich_decoded (with `rich`) tells whether the set
// decoded too.
bool presence_activities_decode(const JsonIndexedDocument& doc, const JsonValue& activities,
                                UserAppearance* appearance, UserActivitySet* rich, bool* rich_decoded) noexcept;

} // namespace maicord
