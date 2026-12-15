#pragma once

#include "maicord/core/slice.hpp"
#include "maicord/media/core/asset_key.hpp"

namespace maicord { struct AccountMediaFrame; }

namespace maicord::app_detail {

struct Application;

// A successful local GPU upload retains its decoder until an actual Present.
void application_media_poster_uploaded(Application&, const AccountMediaFrame&) noexcept;
void application_media_posters_presented(Application&, bool succeeded, u64 before, u64 after) noexcept;

struct ApplicationMediaPumpResult {
    bool repaint;
    bool text_changed;
    bool history_requested;
    bool ok;
};

// may_reuse_scan: the turn has no scroll, video wake or effect (frame_reuses_media_scan). A pump whose inputs equal
// those of the last complete scan then serves the animations alone.
ApplicationMediaPumpResult application_pump_visible_media(Application* application, bool may_reuse_scan) noexcept;
// Forum previews remain live over a browser whose chat/read projections are blocked.
ApplicationMediaPumpResult application_pump_forum_preview_media(Application* application) noexcept;
// The thread browser covers only the chat column. Guild rail, channel list,
// footer and voice avatars stay on screen, so their animations keep playing:
// a visibility-only pass (chat counts as hidden and pauses with its remaining
// frame time) plus due animation advances and their codec completions. No new
// asset admission, chat text, geometry, history or read work.
ApplicationMediaPumpResult application_pump_covered_media(Application* application) noexcept;
// Desktop toast avatar: the author's atlas-resident avatar written once per
// user and avatar hash under the cache directory's notification-avatars.
// Returns its file:/// URI in storage, or empty when the avatar is not resident.
Utf8View application_notification_avatar_uri(u64 user_id, Utf8View avatar_hash, Slice<char> storage) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// The same for any still picture `key` (an avatar, a server's or a group's icon), filed by its owner (key.id) and
// variant beside the avatars: snowflakes never repeat across users, servers and channels.
Utf8View application_notification_picture_uri(MediaAssetKey key, Slice<char> storage) noexcept;
#endif
// That avatar's file in path (MAX_PATH characters); with `create`, for a new
// file, its directory is made first and the user's other avatar files go, and
// so does the oldest file when the folder holds 64 others. Its length, or 0.
u32 application_notification_avatar_path(u64 user_id, u32 variant, wchar_t* path, bool create) noexcept;

}
