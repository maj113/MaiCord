#pragma once

#include "maicord/ui/chat/pinned_messages_scene.hpp"
#include "maicord/ui/media/avatar_media.hpp"

namespace maicord {

// Borrow only the exact accepted page's visible author identity. The scene
// validates its revision/authority and culls the avatar before admitting media.
inline bool pinned_messages_avatar_media_resolve(const UiPinnedMessagesScene& scene, u32 slot,
                                                 AvatarMedia* out) noexcept {
    UiRect rectangle{}, clip{};
    return ui_pinned_messages_scene_avatar(scene, slot, &rectangle, &clip) &&
           avatar_media_place(scene.visible[slot].author_id, scene.visible[slot].avatar_hash, rectangle, clip, out);
}

inline bool pinned_messages_avatar_media_current(const UiPinnedMessagesScene& scene,
                                                 MediaAssetKey key) noexcept {
    const u32 end = minimum<u32>(scene.count, kUiPinnedMessagesVisibleRows);
    return avatar_media_current(0, end, key, [&](u32 slot, AvatarMedia* media) noexcept {
        return pinned_messages_avatar_media_resolve(scene, slot, media);
    });
}

} // namespace maicord
