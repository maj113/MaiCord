#pragma once
#include "maicord/ui/media/image_viewer.hpp"
#include "maicord/ui/core/transition.hpp"
#include "maicord/media/core/asset_key.hpp"
#include "../chat/search/source_ticket.hpp"
#include "maicord/ui/chat/messages/scene.hpp"
#include "maicord/platform/window/event.hpp"
#include "media_page.hpp"
namespace maicord::app_detail {
// One previewable message item. Video keys are bound when the item becomes
// current, because the playback session owns their decode identity.
struct ApplicationMediaViewerItem {
    MediaAssetKey key, fallback;
    UiSize pixels;
    u64 attachment_id;
    MessageSceneRichItemKind kind;
    MediaEmbedResource resource;
    u8 index;
    bool video;
};
inline constexpr u32 kApplicationMediaViewerItems = 20;
struct ApplicationImageViewer {
    UiImageViewer scene;
    MediaAssetKey key, fallback;
    u64 message_id, channel_id, attachment_id, account_scope, profile_id, self_user_id;
    bool attachment_snapshot;
    u32 message_revision;
    u32 source_slot, source_generation;
    u32 held_key;
    ApplicationSearchSourceTicket search_source;
    bool search_result, pointer_tail;
    ApplicationMediaViewerItem items[kApplicationMediaViewerItems];
    u8 item_count, item_index, origin_item;
    bool closing;
    // The viewer put the window into full screen and restores it on close.
    bool fullscreen;
    UiRect origin;
    UiMotionTransition reveal;
    u64 reveal_generation, copied_until_ms;
    // The current item's request failed; cleared when the item changes.
    MediaAssetKey failed_key;
};
// Probe reports whether a click would open a preview without opening it.
bool application_image_viewer_open_at(float x, float y, bool probe = false) noexcept;
bool application_image_viewer_open_search(const ApplicationSearchSourceTicket&, MessageSceneRichItemKind,
                                          u32 index, bool snapshot, const UiRect& painted_preview,
                                          MediaEmbedResource resource = MediaEmbedResource::none) noexcept;
// Expands an inline video: the viewer opens on that message's gallery with
// the playing session as its current item.
bool application_image_viewer_open_video(u64 message_id, u32 revision, bool embed, u8 index, bool snapshot,
                                         const ApplicationSearchSourceTicket* search, const MediaAssetKey& key,
                                         const UiRect& origin) noexcept;
// Current viewer rectangle for the expanded video session, if it is shown.
bool application_image_viewer_video_geometry(const MediaAssetKey& key, UiRect* preview, UiRect* clip) noexcept;
// Current item first, then bounded neighbour images for prefetch.
u32 application_image_viewer_request_keys(MediaAssetKey* keys, u32 capacity) noexcept;
bool application_image_viewer_key_current(const MediaAssetKey& key) noexcept;
// Scoped borrowed content for the foreground high-resolution request owner.
bool application_image_viewer_source(ApplicationSearchSourceView*) noexcept;
void application_image_viewer_close() noexcept;
// A request for the current viewer key failed for good (not a refresh).
void application_image_viewer_request_failed(const MediaAssetKey& key) noexcept;
// User dismissal: animates back toward the inline preview, then closes.
void application_image_viewer_dismiss() noexcept;
bool application_image_viewer_synchronize() noexcept;
bool application_image_viewer_event(const WindowEvent& event) noexcept;
// The current item as a media page (the title bar's "+"): false unless an open viewer, not closing, shows an
// item a page can show. A null `out` only answers; filled views stay valid until the next call or the viewer
// closes.
bool application_image_viewer_page_source(MediaPageSource* out) noexcept;
// An item of a message in the active channel as a media page (the received-attachment and embed menus' "Open in new
// tab"): the attachment with this ID, or with `embed` the embed at this index. False when the message or item is gone
// or is not an image, video or audio a page shows (a null `out` only answers). Reads no gate: callers pass the
// spoiler and explicit policy first. Filled views stay valid until the next call.
bool application_image_viewer_item_page_source(u64 message_id, u32 revision, bool snapshot, bool embed, u64 item,
                                               MediaPageSource* out) noexcept;
// A viewer or page picture shows: its large tier or the inline tier it opened from (the preview atlas), or presented
// animation frames (the primary atlas).
bool application_media_picture_resident(const MediaAssetKey& key, const MediaAssetKey& fallback) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// The touch viewer's host (src/app/android/touch_viewer.cpp): a button's action as a click on it does it, and the
// current item's original URL (Share), borrowed from the rich store.
void application_image_viewer_activate(u32 button) noexcept;
Utf8View application_image_viewer_url() noexcept;
#endif
}
