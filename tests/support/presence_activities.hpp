#pragma once

#include "maicord/core/json_scan.hpp"
#include "maicord/model/user/activity.hpp"
#include "maicord/model/user/profile.hpp"

namespace maicord {

// The activities of a presence object (`{"activities":[...]}`) for `user`.
inline bool presence_activities(Utf8View presence, u64 user, UserActivitySet* set) noexcept {
    u32 structurals[4096];
    UserAppearance appearance{};
    appearance.user_id = user;
    bool rich = false;
    const auto scan = json_scan_structurals_avx1(presence, {structurals, 4096});
    return scan.ok() &&
           activity_decode({presence, {structurals, scan.count}}, {presence, 0, JsonValueKind::object}, &appearance,
                           set, &rich) &&
           rich && (appearance.fields & appearance_activity);
}

} // namespace maicord
