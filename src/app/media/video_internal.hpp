#pragma once
// Shared by video.cpp and its parts (video_*.cpp); private to them.
#include "downloads.hpp"
#include "media_page.hpp"
#include "video.hpp"
#include "../shell/overlay_input.hpp"
#include "../shell/state.hpp"
#include "../chat/channel_authority.hpp"
#include "../chat/search/search.hpp"
#include "maicord/media/video/gpu_video_frame.hpp"
#include "maicord/core/log.hpp"
#include "maicord/media/core/presentation_policy.hpp"
#include "maicord/render/d3d11/renderer.hpp"

#include "maicord/app/media/account_video_playback.hpp"
#include "maicord/ui/voice/audio_controls.hpp"
#include "maicord/ui/voice/video_controls.hpp"
#include "maicord/ui/voice/video_scene.hpp"

namespace maicord::app_detail {
namespace video_detail {}
using namespace video_detail;

// Where the session's player shows: a card in the messages (or search results), the media viewer, or a media page.
// A page's session plays from the page's own copy of its media, not from the message.
enum class VideoHost : u8 { card, viewer, page };
// No default member initializers: `InlineMediaSource source{}` is one zero fill.
struct InlineMediaSource {
    MediaAssetKey key;
    UiRect preview;
    UiRect clip;
    u64 message_id;
    u64 channel_id;
    u32 revision;
    u8 index;
    bool embed;
    bool snapshot;
    ApplicationSearchSourceTicket search_source;
    UiWidgetReference owner;
    bool audio;
    bool provider;
    u32 start_seconds;
    bool audio_preview;
    VideoHost host;
    u8 page_id;
};
// The [media] video_pacing line: what became of the session's pictures, from the decoder to the window, written every
// 10 s while pictures come (at the first picture 10 s after the line before) and when the session closes. Fields:
// seconds the line covers; pictures the decoder handed out (`pictures`), of which the UI converted `shown` (the others
// came while the player was hidden), `presented` reached the window and `replaced` were converted over before any
// present; `expired`: pictures the decoder dropped because the clock had passed them; the longest decoder time of a
// picture (every call up to it, `decode_max_us`), the wait from hand-out to
// conversion (`take_max_us`) and from conversion to the present (`present_max_us`); `cadence_mean_us` and
// `cadence_max_us`: how far the time between two presented pictures differed from the time between their presentation
// times; `interval_us`: the mean time between presentation times (1000000 / frame rate); `clock_timeouts`: frame clock
// watchdog fallbacks; on Linux also `callbacks` (the compositor's frame callbacks) and `refresh_mhz` (the outputs'
// refresh rate, 0 unknown). Times in microseconds.
struct VideoPacing {
    u64 since_ms;      // the start of the line's span; 0 before its first picture
    u64 converted_us;  // when the picture waiting for its present was converted; 0 when none waits
    i64 converted_pts_us;
    u64 presented_us;  // the present of the last presented picture, and its presentation time
    i64 presented_pts_us;
    i64 first_pts_us, last_pts_us;
    u64 cadence_sum_us;
    u32 cadence_count;
    u32 pictures, shown, presented, replaced;
    u32 expired_base, timeouts_base, callbacks_base;
    u32 decode_max_us, take_max_us, present_max_us, cadence_max_us;
};
struct InlineAudioSceneSelection {};
struct InlineVideoSceneSelection {};
union InlinePlaybackSceneStorage {
    UiVideoScene video;
    UiAudioScene audio;
    explicit InlinePlaybackSceneStorage(InlineAudioSceneSelection) noexcept : audio{} {
    }
    explicit InlinePlaybackSceneStorage(InlineVideoSceneSelection) noexcept : video{} {
    }
    ~InlinePlaybackSceneStorage() noexcept {
    }
};
struct ApplicationVideo {
    InlinePlaybackSceneStorage ui;
    char audio_title[512]{};
    u8 audio_waveform[kUiAudioWaveformMaximum]{};
    u32 audio_title_bytes{}, audio_waveform_bytes{}, audio_declared_duration_ms{};
    bool audio_duration_known{}, audio_voice{};
    InlineMediaSource source{};
    AccountVideoPlaybackStatus status{};
    AccountVideoIdentity retiring_identity{};
    u64 account_serial{};
    u64 session_epoch{};
    u64 command_serial{};
    u64 presentation_wake_ms{};
    bool selecting{};
    bool selected{};
    bool requested_play{};
    bool requested_seek{};
    bool provider_frame_ready{};
    u32 display_width{}, display_height{};
    bool hidden_pause{};
    bool input_focus{};
    bool presentation_failed{};
    VideoPacing pacing{};
    // The media lane reported an expired signed URL; the next source request forces a refresh.
    bool source_refresh{};
    // A hidden page's video plays on as sound only: the session decodes no picture until the page shows again.
    bool picture_off{};
    bool live_started{}, live_restart{}, restore_gain{}, restore_muted{};
    u8 live_restarts{};
    float restore_volume{1};
    u16 collection_count{}, collection_track{};
    bool collection_more{};
    bool collection_continue{true};
    UiVideoControl collection_focus{};
    // application_video_art: the key, the track's video, and whether the 1280 x 720 picture failed.
    MediaAssetKey art{};
    char art_video[11]{};
    bool art_small{};
#if defined(MAICORD_TOUCH_SHELL)
    // The viewer's player is full screen (application_video_viewer_fullscreen).
    bool touch_fullscreen{};
#endif
    UiPoint pointer{-kMaximumUiCoordinate, -kMaximumUiCoordinate};
    static void* operator new(decltype(sizeof(0)), void* storage) noexcept { return storage; }
    static void operator delete(void*, void*) noexcept {
    }
    explicit ApplicationVideo(InlineAudioSceneSelection selected_scene) noexcept : ui(selected_scene) {
        source.audio = true;
    }
    explicit ApplicationVideo(InlineVideoSceneSelection selected_scene) noexcept : ui(selected_scene) {
    }
    ~ApplicationVideo() noexcept {
        if (source.audio) ui.audio.~UiAudioScene();
        else ui.video.~UiVideoScene();
    }
};

namespace video_detail {

AccountPlaybackKind audio_playback_kind(MediaAttachmentFormat format) noexcept;
bool content_surface_covers_video() noexcept;

template <typename Result> void apply_scene_result(const Result& event) noexcept {
    if (event.request_capture) window_capture_pointer(g_app.window);
    if (event.release_capture) application_release_capture();
    if (event.handled) application_request_frame();
}
// One pointer event into the session's audio card or video player; a changed look asks for a frame.
UiAudioSceneResult audio_pointer_step(ApplicationVideo& video, UiAudioPointerEvent event, UiPoint point) noexcept;
UiVideoSceneResult video_pointer_step(ApplicationVideo& video, UiVideoPointerEvent event, UiPoint point) noexcept;

bool unbind_playback_scenes() noexcept;
bool video_session_available() noexcept;
bool video_surface_available() noexcept;
UiPoint video_pointer_position() noexcept;
void note_video_pointer(ApplicationVideo& video, VideoPointer kind, UiPoint point) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// The shell is laid out for touch (Android's): a message's video plays in the media viewer, as Discord's mobile
// client plays it, and its controls follow taps, not a hover.
inline bool video_touch() noexcept { return (g_app.shell_scene.layout_flags & ui_shell_layout_touch) != 0; }
#endif
bool video_input_focus_current(const ApplicationVideo& video) noexcept;
void acquire_video_focus(ApplicationVideo& video) noexcept;
bool resolve_search_video_source(const ApplicationSearchSourceTicket& ticket, bool embed, u8 item,
                                 bool snapshot, InlineMediaSource* out) noexcept;
bool resolve_visible_video_source(u64 message_id, u32 revision, bool embed, u8 item, InlineMediaSource* out,
                                  bool snapshot = false,
                                  const ApplicationSearchSourceTicket* search_source = nullptr) noexcept;
bool resolve_message_video_url(const InlineMediaSource& source, Utf8View* url, u32* width, u32* height) noexcept;
// The message of a player's or the viewer's item and its rich record (the forwarded snapshot's with `snapshot`): a
// search result's through its ticket, else the timeline's. False when either is gone; revisions are the caller's.
bool resolve_item_message(const ApplicationSearchSourceTicket* search, u64 message_id, bool snapshot,
                          ApplicationSearchSourceView* out) noexcept;
// The message scene whose reveal and spoiler state rules a search result's or a timeline message's media (null while
// search shows no results scene).
MessageScene* media_policy_scene(bool searched) noexcept;
// The tier a video's poster is requested at: the inline card's. The viewer and a page then show the cached first
// frame until decoded frames replace it under the same key.
inline MediaResolutionTier video_poster_tier(u32 source_width, u32 source_height) noexcept {
    float width = 400, height = 225;
    if (source_width && source_height) {
        const float scale = minimum(1.0f, minimum(550.0f / source_width, 350.0f / source_height));
        width = source_width * scale;
        height = source_height * scale;
    }
    return media_presentation_request(source_width, source_height, width, height, g_app.renderer.dpi,
                                      media_preview_extent_cap(MediaAttachmentFormat::mp4))
        .resolution;
}
bool request_video_source(const InlineMediaSource& source, bool* refresh, ApplicationVideo* playback) noexcept;
bool send_video_command(ApplicationVideo& video, AccountVideoCommand kind, i64 seek = 0, float volume = 1,
                        bool muted = false) noexcept;
bool set_video_expanded(ApplicationVideo& video, bool expanded) noexcept;
ApplicationVideo* page_video(u8 page) noexcept;

enum class InlineMediaPolicyUse : u8 { activate, cursor, retain };

void dispatch_video_event(ApplicationVideo& video, const UiVideoSceneResult& event) noexcept;
bool start_video_session(const InlineMediaSource& source) noexcept;
bool switch_collection_track(ApplicationVideo&, u16 track, UiVideoControl focus) noexcept;
void restart_live_session(ApplicationVideo& video) noexcept;
bool inline_media_activation_consumed(const InlineMediaSource& source,
                                      InlineMediaPolicyUse use = InlineMediaPolicyUse::activate) noexcept;
bool activate_inline_source(const InlineMediaSource& source) noexcept;
void dispatch_audio_event(ApplicationVideo& video, const UiAudioSceneResult& event) noexcept;
bool search_video_still_current(const ApplicationVideo& video) noexcept;
bool visible_source_at(UiPoint point, InlineMediaSource* source, const MessageRichRecord** rich_out,
                       u32* item_out) noexcept;
bool video_scene_pointer_event(ApplicationVideo& video, VideoPointer pointer, UiPoint point) noexcept;
void close_video_session(AccountVideoIdentity* retired_identity) noexcept;
// Writes the [media] video_pacing line of the pictures since the last one (none without pictures) and starts the next.
void log_video_pacing(ApplicationVideo& video) noexcept;
bool position_video_scene(ApplicationVideo* video, InlineMediaSource& positioned) noexcept;
bool update_video_extent(ApplicationVideo& video, const GpuVideoFrame& frame) noexcept;
bool project_video_scene(ApplicationVideo* video, const InlineMediaSource& positioned, bool visible, bool* repaint) noexcept;

}
}
