#pragma once
#include "maicord/app/net/rest_client.hpp"
#include "maicord/app/gateway/stream_control.hpp"
#include "maicord/media/core/asset_key.hpp"
#include "maicord/ui/core/geometry.hpp"
#include "maicord/ui/voice/call_scene.hpp"

#include "maicord/platform/window/event.hpp"

namespace maicord {
struct UiStreamCardScene;
}

namespace maicord::app_detail {
// Go Live watching on the client: the single watched stream (one at a time, as
// in the official client; picking another switches without asking), its call-view projection,
// stream volume, preview thumbnails (REST + media, cached 120 s with backoff)
// and the preview card shown when hovering a live user under a voice channel.

// What the call view shows for the stream the user asked to watch, from the account module's stream snapshot: none,
// connecting (also a request the worker has not picked up yet, and the previous stream's lingering snapshot), live,
// reconnecting or ended (with its notice).
struct StreamWatchView {
    GatewayStreamKey key;
    UiCallStream state;
    UiCallStreamNotice notice;
    u32 viewers;
    u32 video_ssrc; // Tagged SSRC for voice_video_frame; zero until announced.
    u16 volume_percent;
    bool paused;
};

// Watches key: inside its voice channel at once, otherwise joins the channel
// first and watches once the call is there. Opens the call view on the stream
// (its tile ID is gateway_stream_video_user of the owner, never a user ID).
void application_stream_watch(const GatewayStreamKey& key) noexcept;
// Stops watching (also clears an ended stream's tile).
void application_stream_stop() noexcept;
// Valid until the next stream pump or stop.
const StreamWatchView& application_stream_view() noexcept;
// Marks key's preview as shown now (fetching it when due) and returns its
// image key once a URL is known; {} otherwise. loading reports a first fetch.
MediaAssetKey application_stream_preview(const GatewayStreamKey& key, bool* loading = nullptr) noexcept;

// Stream tile menu: volume slider (0-200 %), full screen, stop watching.
bool application_stream_menu_open(u64 tile_id, const UiRect& anchor, bool fullscreen) noexcept;
bool application_stream_menu_action(u32 action) noexcept;
bool application_stream_menu_activate(u32 action) noexcept;
bool application_stream_menu_pointer(float x, float y, bool press) noexcept;

void application_stream_pump() noexcept;
u64 application_stream_next_wake() noexcept;
// Voice channel rows: hover card, LIVE badge clicks. True when consumed.
bool application_stream_window_event(const WindowEvent& event) noexcept;
// Paint-only spinner phase for the card (host frame clock); null when hidden.
UiStreamCardScene* application_stream_card_spinner_scene() noexcept;

// Preview REST lane (details) and media.
bool application_stream_preview_pending(u64 now_ms) noexcept;
bool application_stream_preview_submit(u64 request_id, u64 now_ms) noexcept;
bool application_stream_preview_response(const RestClientResponse& response, Utf8View body) noexcept;
u64 application_stream_preview_next_wake() noexcept;
bool application_stream_preview_key_current(const MediaAssetKey& key) noexcept;
struct StreamPreviewMedia {
    Utf8View url; // Borrowed until the next stream call; never log it.
    MediaAssetKey key;
};
// Previews shown now whose images should be resident.
u32 application_stream_preview_media(StreamPreviewMedia* output, u32 capacity) noexcept;

void application_stream_release() noexcept;
}
