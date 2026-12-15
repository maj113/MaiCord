#pragma once

#include "maicord/ui/account/profile_scene.hpp"

namespace maicord {

// The `nth` part of a laid-out profile scene with `action`.
inline const ProfilePart* find_part(const ProfileScene& s, ProfileAction action, u32 nth = 0) noexcept {
    for (u32 i = 0; i < s.part_count; ++i)
        if (s.parts[i].action == action && !nth--) return &s.parts[i];
    return nullptr;
}

} // namespace maicord
