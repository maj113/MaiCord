#pragma once
#include "maicord/ui/chat/search/scene.hpp"
#include "maicord/ui/media/avatar_media.hpp"

namespace maicord {
// Result rows take the first slots; the from:/mentions: people suggestions of
// the open chooser follow them.
inline constexpr u32 kSearchAvatarMediaSlots = kUiSearchVisibleRows + kUiSearchFilterChoiceMaximum;
inline bool search_choice_avatar_media_resolve(const UiSearchScene& scene, u32 index,
                                               AvatarMedia* out) noexcept {
    const auto* source = scene.choice_source;
    if (!source || index >= source->rows.count)
        return false;
    const auto& row = source->rows[index];
    return avatar_media_place(row.id, row.avatar_hash, {}, {}, out) &&
           ui_search_scene_filter_choice_avatar(scene, index, &out->rectangle, &out->clip);
}
inline bool search_avatar_media_resolve(const UiSearchScene& scene, u32 slot,
                                        AvatarMedia* out) noexcept {
    if (slot >= kUiSearchVisibleRows)
        return search_choice_avatar_media_resolve(scene, slot - kUiSearchVisibleRows, out);
    UiRect rectangle{}, clip{};
    return ui_search_scene_avatar(scene, slot, &rectangle, &clip) &&
           avatar_media_place(scene.visible[slot].author_id, scene.visible[slot].avatar_hash, rectangle, clip, out);
}
inline bool search_avatar_media_current(const UiSearchScene& scene, MediaAssetKey key) noexcept {
    return avatar_media_current(0, kSearchAvatarMediaSlots, key, [&](u32 slot, AvatarMedia* media) noexcept {
        return search_avatar_media_resolve(scene, slot, media);
    });
}
} // namespace maicord
