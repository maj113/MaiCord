#pragma once
// Test storage for UI scenes: the member list's media cache and the row limit of a test message scene.
#include "maicord/ui/chat/messages/scene.hpp"
#include "maicord/ui/account/member_media_cache.hpp"
#include "maicord/ui/guild/member_list_scene.hpp"

namespace maicord {
// The member list scene's media cache: the client gives every scene with a source one.
inline MemberMediaCache* test_member_media_cache() noexcept {
    static MemberMediaCache cache{};
    return &cache;
}
// The most rows a test message scene may grow to (message_scene_initialize_owned's maximum_rows).
inline constexpr u32 kMessageSceneTestRows = 512;
} // namespace maicord
