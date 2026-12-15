#pragma once
#include "maicord/ui/account/profile_scene.hpp"
#include "maicord/media/core/asset_key.hpp"
#include "maicord/ui/account/member_media_cache.hpp"
#include "maicord/ui/media/avatar_media.hpp"
namespace maicord {
struct MemberListScene;
struct ProfileMedia {
    u64 playback_epoch;
    MediaAssetKey key;
    ProfileString<384> url;
    UiRect rectangle, clip;
    bool circular;
    // Local images (a picked avatar or banner before upload) live in the
    // preview atlas (domain 1) and are never fetched by URL. A mask with area
    // rounds the drawn image to that rectangle (mask_radius; half its width
    // makes a circle) instead of the quad itself: a cropped image shows only
    // its visible part. Zero opacity draws fully opaque.
    u8 domain;
    float opacity;
    UiRect mask;
    float mask_radius;
    // Clockwise turn of the image inside its rectangle (0, 90, 180, 270).
    u16 rotation;
};
// On success, initializes every output field (the URL up to its length). Callers may reuse uncleared storage.
// The functions of this header build their media in the output itself, so a failure may leave it partly written: a
// caller reads it only on success.
bool profile_media_resolve(const ProfileScene& scene, u32 index, ProfileMedia* output) noexcept;
// A still picture of the card's saved avatar (the member's in a server, else the user's, else the default one),
// `dips` wide on the card's display: an animated one's first frame, never a picked, unsaved one. Not drawn: the
// host reads its colours (ProfileScene::avatar_color, avatar_theme). Only url and key are set.
bool profile_avatar_still_media(const ProfileScene& scene, float dips, ProfileMedia* output) noexcept;
bool user_guild_badge_media(const UserAppearance&, const UiRect& rectangle, const UiRect& clip, ProfileMedia*) noexcept;
bool user_guild_badge_media(const UserAppearanceRecord&, const UiRect& rectangle, const UiRect& clip,
                            ProfileMedia*) noexcept;
// The nameplate behind a conversation row (collectibles-shop /animated or /static: the member list's identity).
bool user_nameplate_media(const UserAppearanceRecord&, bool animated, const UiRect& rectangle, const UiRect& clip,
                          ProfileMedia*) noexcept;
// One-way switch of an animated banner to its GIF representation after a WebP
// failure; false when already switched. Only the media URL changes, so retained
// text and widget handles stay valid.
bool profile_media_use_compatibility_banner(ProfileScene* scene) noexcept;
enum class MemberMedia : u8 {
    nameplate,
    avatar,
    decoration,
    guild_badge,
    status_emoji,
    // The static nameplate/decoration under a hovered row's animated one (see member_media_resolve).
    nameplate_still,
    decoration_still
};
// MemberMedia::avatar resolves only a per-guild avatar (its own URL identity).
// Rows outside the viewport resolve nothing.
bool member_media_resolve(const MemberListScene& scene, u32 index, MemberMedia layer, ProfileMedia* output) noexcept;
// A visible member row without a guild avatar draws the shared user-avatar
// identity, requested and cached like message authors.
bool member_plain_avatar_resolve(const MemberListScene& scene, u32 index, AvatarMedia* output) noexcept;
bool member_plain_avatar_current(const MemberListScene& scene, MediaAssetKey key) noexcept;
// A rectangle moved by (dx, dy). Cache entries hold row-relative rectangles.
inline UiRect member_media_offset(UiRect r, float dx, float dy) noexcept {
    return {r.left + dx, r.top + dy, r.right + dx, r.bottom + dy};
}
// A cache entry's layers and plain avatar: member_media_resolve of every layer (rows outside the viewport too), then
// member_plain_avatar_resolve without a server avatar, from one look-up of the row and its appearance. Rectangles
// move by (dx, dy). `badge` is the row's member_list_badge_resolve.
void member_media_cache_fill(const MemberListScene& scene, u32 index, const UiBadgeWidget& badge, float dx, float dy,
                             MemberMediaCacheEntry* entry) noexcept;

struct MemberMediaPlacement {
    MediaAssetKey key;
    UiRect rectangle, clip;
    bool circular;
};
// Every member_media_resolve layer without URLs, from one cache look-up: bit l of the result is output[l]. `stamp`
// is member_media_scene_stamp of the scene.
u32 member_media_place(const MemberListScene& scene, u64 stamp, u32 index,
                       MemberMediaPlacement (&output)[kMemberMediaLayerCount]) noexcept;
// member_plain_avatar_resolve without the hash, through the scene cache.
bool member_plain_avatar_place(const MemberListScene& scene, u64 stamp, u32 index,
                               MemberMediaPlacement* output) noexcept;
bool profile_effect_media_resolve(const ProfileScene& scene, u32 index, u64 now_ms,
                                  ProfileMedia* output) noexcept;
} // namespace maicord
