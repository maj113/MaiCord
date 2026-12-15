#include "call.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "maicord/core/deadline.hpp"
#include "maicord/core/time.hpp"
#include "../shell/overlay_input.hpp"
#include "../shell/window_state.hpp"
#include "../shell/content_input.hpp"
#include "../account/account_presentation.hpp"
#include "../shell/cursor.hpp"
#include "../account/friends.hpp"
#include "../chat/messages/pinned_messages.hpp"
#include "../chat/search/search.hpp"
#include "../settings/settings.hpp"
#include "../shell/input.hpp"
#include "../shell/window_events.hpp"
#include "../shell/shortcuts.hpp"
#include "stage.hpp"
#include "soundboard.hpp"
#include "../shell/state.hpp"
#include "stream.hpp"
#include "../chat/private_header.hpp"
#include "go_live.hpp"
#include "../chat/threads/browser.hpp"
#include "../shell/content_page.hpp"
#include "voice.hpp"
#include "../shell/window.hpp"
#include "maicord/app/voice/video_stream_decoders.hpp"
#include "maicord/app/voice/log.hpp"
#include "maicord/app/gateway/stream_session.hpp"
#include "maicord/core/log.hpp"
#include "maicord/ui/voice/call_scene.hpp"
#include "maicord/ui/core/cursor.hpp"
#include "maicord/ui/chat/private_channel_title.hpp"
#include "../account/account_ui_runtime.hpp"

#include "maicord/platform/window/key.hpp"
#include "maicord/media/core/asset.hpp"
#include "maicord/ui/account/profile_scene.hpp"
#if defined(__ANDROID__)
#include "../account/profile.hpp"
#include "../android/call.hpp"
#include "../android/permissions.hpp"
#include "../guild/lifecycle.hpp"
#include "../shell/touch_shell.hpp"
#include "maicord/app/voice/call_phone.hpp"
#include "maicord/render/d3d11/renderer.hpp"
#include "maicord/ui/chat/messages/touch.hpp"
#include "maicord/ui/media/avatar_media.hpp"
#include "maicord/ui/shell/popup_scene.hpp"
#include "maicord/ui/shell/presentation.hpp"
#include "maicord/ui/widgets/icon.hpp"
#include "../chat/composer/composer.hpp"
#include "../chat/messages/interaction.hpp"
#include "../guild/channel_overview.hpp"
#include "maicord/core/decimal.hpp"
#include "maicord/core/utf.hpp"
#include "../shell/toast.hpp"
#endif

namespace maicord::app_detail {
namespace {
// A requested join gets this long to show up in the voice session.
constexpr u64 kJoinGraceMs = 15'000;
// The call's pictures: a remote camera is wanted only while its tile is visible (op 15 quality 0 otherwise), sent
// once per change; visible streams are polled, and a picture is presented only when its sequence (or the tile's
// reduction extent) changed, so presentation never outpaces decoding. Every texture reference a frame read returns is
// released in the same pump.
constexpr u32 kVideoStreams = 16;
// Longest presented side: 1440p streams stay native, 4K is reduced on the GPU.
constexpr u32 kVideoMaximumExtent = 2560;
// The next stream poll: a module that signals new pictures is polled on its signal, with a slow fallback for wants
// and pictures it cannot signal; otherwise visible streams are sampled at display rate. A want that could not be sent
// retries on its own interval.
constexpr u64 kVideoPollMs = 15, kVideoSignaledPollMs = 250, kVideoWantRetryMs = 250;
// One camera or stream this pump: its tile's visibility and longest side in pixels.
struct VideoTarget {
    u64 user_id;
    u32 ssrc, tile_pixels;
    bool visible;
};
enum class VideoWant : u8 { unknown, unwanted, wanted };
struct VideoStream {
    u64 user_id;
    u32 ssrc, sequence, extent;
    u16 display_width, display_height; // Zero until a picture was presented.
    VideoWant want;
    bool ready;
    // No picture, and the frame source cannot play the stream (VideoStreamFrame::undecodable).
    bool undecodable;
};
struct VideoPumpResult {
    bool presented;    // A new picture went to the renderer.
    bool changed;      // Stream readiness, undecodable state or extents changed (relayout tiles).
    bool visible;      // Some visible stream exists: keep polling.
    bool want_pending; // A want could not be sent; retry on the next pump.
};
struct CallView {
    UiCallScene scene;
    UiCallParticipant participants[kUiCallMaximumTiles];
    VideoStream videos[kVideoStreams];
    u32 video_count;
    GatewayClientVoiceVideoSnapshot snapshot;
    char title[kUiCallTitleBytes];
    u64 channel_id, focus_user, opened_ms, next_poll_ms, video_generation, pressed_user;
    u32 intent_revision, title_bytes;
    UiCallControl pressed;
    bool open, fullscreen, window_fullscreen, snapshot_valid, captured;
    // Navigation in the handler that opened the view (accepting a DM call
    // navigates to the DM) is absorbed by the first synchronize.
    bool intent_pending;
    // Text in voice: the channel chat shares the content column; split_width
    // is the call's share the shell layout reserved for it (zero: no split).
    bool chat_open;
    float split_width;
    // The channel search field this frame's search pass placed in the header.
    float search_width;
    // The call was seen joined since the view opened: its end closes the view at once, as the official client returns
    // to the text channel. Before that a join still in flight keeps the view for kJoinGraceMs.
    bool joined;
#if defined(__ANDROID__)
    // A phone's voice panel (call_phone.hpp): `preview` is the pre-join sheet of channel_id (no join asked), `sheet`
    // its slide and drag (started once `sheet_shown`), `sheet_rect` its place at rest; `chrome` the call page's header
    // and drawer; `tints` the avatars' dominant colours read so far (a GPU read each: kept).
    bool preview, sheet_shown, scrolling; // scrolling: a vertical pan moves the call page's tiles
    UiTouchSheet sheet;
    UiRect sheet_rect;
    u32 preview_count;
    CallPhoneChrome chrome;
    struct Tint {
        u64 user_id;
        u32 rgb;
    } tints[kUiCallMaximumTiles];
    u32 tint_count;
    // The sheets' choices: only participants with video, and your own camera's picture hidden (your avatar instead);
    // the details sheet's "N Members" line.
    bool videos_only, hide_own_camera;
    char members_label[24], people_label[192];
    u32 members_bytes, people_bytes;
    // The call page's motion (call_phone.hpp): the header's and drawer's slides as they hide, the fade from
    // `fade_from` to `fade_to` since fade_us, `hiding` the hidden state they head for; the drawer's rise toward
    // `rise_target` (held: a drag moves it, `rows_scrolling` its rows instead) and its rows' scroll; each
    // participant's speaking ring.
    UiSpring header_lift, drawer_drop, drawer_rise;
    float fade_from, fade_to, rise_target, drawer_scroll;
    u64 fade_us;
    bool hiding, drawer_held, rows_scrolling;
    struct Ring {
        u64 user_id;
        UiSpring spring;
    } rings[kUiCallMaximumTiles];
    u32 ring_count;
    // The collapsed call's floating tile (call_phone.hpp): `floating` while the call shows as the tile, its page closed;
    // the tile's place on the region's border (`pip`), its springs (DIPs, its top left) and its drag; the participant
    // it showed last.
    bool floating, pip_held;
    CallPhonePip pip;
    UiSpring pip_x, pip_y;
    float pip_grab_x, pip_grab_y; // where the drag holds the tile (its top left)
    u64 pip_user;
    // The tile's morph to and from the call page: its growth toward the page's tile (`grow_from`, at 1) and the page's
    // backdrop (`shade`); `expanding` while a tap grows it into the page. page_tile: the call page's tile of whoever the
    // floating tile would show, where a collapse starts.
    UiSpring grow, shade;
    UiRect grow_from, page_tile;
    bool expanding;
#if defined(MAICORD_CAMERA_SEND)
    // A pinch on your own tile zooms your camera (`zooming`) from `zoom_ratio`, the factor it last asked for.
    bool zooming;
    float zoom_ratio;
#endif
#endif
};
// Committed when the view first opens or a call first runs, then kept for the process. Zero pages: a morph is
// reset with its scope before it can tick, so its stored style is never read before that.
CallView* view;
bool ensure_view() noexcept { return view || (view = commit_pages<CallView>()) != nullptr; }

inline bool modal_open() noexcept {
    return g_app.login.visible || g_app.popup_scene.active || g_app.text_form || g_app.reaction_viewer.active ||
           g_app.image_viewer.scene.active ||
           (g_app.renderer.profile_scene && g_app.renderer.profile_scene->active) ||
           application_friends_requests_active() || application_settings_active();
}
bool scene_visible() noexcept {
    return view && view->open && view->scene.active && g_app.renderer.call_scene == &view->scene &&
           !g_app.login.visible && !application_settings_active();
}
void set_window_fullscreen(bool on) noexcept {
    if (on != view->window_fullscreen && application_window_set_fullscreen(on))
        view->window_fullscreen = on;
}
void set_fullscreen(bool on) noexcept {
    if (view->fullscreen == on) return;
    view->fullscreen = on;
    set_window_fullscreen(on);
    application_repaint();
}
void release_pointer() noexcept {
    view->pressed = UiCallControl::none;
    view->pressed_user = 0;
    ui_call_scene_set_pressed(&view->scene, UiCallControl::none);
    if (view->captured) {
        view->captured = false;
        application_release_capture();
    }
}
inline Utf8View call_title(u64 channel_id) noexcept {
    auto& ui = *g_app.account_ui;
    const auto* channel = chat_state_store_find_channel(ui.chat_state, channel_id);
    if (!channel) return utf8_literal("Voice call");
    if (channel_is_private(channel->type)) {
        const Utf8View title = private_channel_title(ui.chat_state, &ui.user_store, *channel, {view->title, sizeof(view->title)});
        return title.bytes ? title : utf8_literal("Call");
    }
    return chat_state_store_channel_name(ui.chat_state, *channel);
}
inline const GatewayVoiceVideoUser* video_user(u64 user_id) noexcept {
    for (u32 i = 0; view->snapshot_valid && i < view->snapshot.count; ++i)
        if (view->snapshot.users[i].user_id == user_id && view->snapshot.users[i].ssrc)
            return &view->snapshot.users[i];
    return nullptr;
}
#if defined(MAICORD_CAMERA_SEND)
// Your camera's self-view is call video under this SSRC (no stream announces it): a local picture, never a receive
// want.
inline constexpr u32 kCameraPreviewSsrc = 0x7fff'fff2u;
inline bool own_camera_on() noexcept {
    return g_app.account.instance && (account_module_camera_state(g_app.account.instance) & kAccountCameraOn);
}
#endif
VideoStream* video_stream(u64 user_id) noexcept {
    for (u32 i = 0; i < view->video_count; ++i)
        if (view->videos[i].user_id == user_id) return &view->videos[i];
    return nullptr;
}
// The decoded picture size of a tile whose stream still carries `ssrc`, or that its video cannot be decoded here.
void attach_picture(UiCallParticipant& p, u32 ssrc) noexcept {
    const auto* picture = video_stream(p.user_id);
    if (!picture || picture->ssrc != ssrc) return;
    if (picture->ready) {
        p.video_width = picture->display_width;
        p.video_height = picture->display_height;
    }
    p.video_failed = picture->undecodable;
}
void add_participant(u32* count, u64 user_id, u32 flags, bool self) noexcept {
    if (*count >= kUiCallMaximumTiles || !user_id) return;
    auto& ui = *g_app.account_ui;
    const auto* user = user_store_find(ui.user_store, user_id);
    // A server call names members by their nickname, as the sidebar does.
    const auto* channel = chat_state_store_find_channel(ui.chat_state, view->channel_id);
    const auto* member =
        channel && channel->guild_id ? guild_member_store_find(ui.guild_member_store, channel->guild_id, user_id)
                                     : nullptr;
    const Utf8View nickname = member ? guild_member_store_nickname(*member) : Utf8View{};
    UiCallParticipant p{};
    p.user_id = user_id;
    p.name = nickname.bytes ? nickname : user ? user_store_name(ui.user_store, *user) : Utf8View{};
    // The renderer draws custom avatars over the placeholder; others show initials.
    p.has_avatar = user && user->avatar_hash_bytes && user_avatar_variant(user_store_avatar_hash(*user)) != 0;
    p.speaking = (flags & voice_speaking) != 0;
    p.muted = (flags & (voice_mute | voice_self_mute)) != 0;
    p.deafened = (flags & (voice_deaf | voice_self_deaf)) != 0;
    p.live = voice_state_live(VoiceState{0, 0, user_id, flags});
    p.self = self;
    p.effect = application_soundboard_effect(user_id);
#if defined(MAICORD_CAMERA_SEND)
#if defined(__ANDROID__)
    if (self && own_camera_on() && !view->hide_own_camera) {
#else
    if (self && own_camera_on()) {
#endif
        p.video_ssrc = kCameraPreviewSsrc;
        attach_picture(p, kCameraPreviewSsrc);
    } else
#endif
    if (const auto* video = video_user(user_id)) {
        p.video_ssrc = video->ssrc;
        attach_picture(p, video->ssrc);
    }
    view->participants[(*count)++] = p;
}
Utf8View user_name(u64 user_id) noexcept {
    auto& ui = *g_app.account_ui;
    const auto* user = user_store_find(ui.user_store, user_id);
    return user ? user_store_name(ui.user_store, *user) : Utf8View{};
}
// Go Live tiles lead the grid: the watched stream (with its state), then
// every other live user's stream offering "Watch stream" over its preview.
u32 project_streams(u64 channel_id) noexcept {
    auto& ui = *g_app.account_ui;
    const u64 self = ui.chat_state.self_user_id;
    u32 count = 0;
    // Your own stream leads, with its self-preview, while it starts or runs. A phone's page shows Discord's card for
    // it instead (call_phone.cpp), never its picture: it asks for none.
    if (UiCallParticipant own{}; application_go_live_tile(channel_id, &own)) {
        if (!kUiTouchShell && (own.stream == UiCallStream::live || own.stream == UiCallStream::reconnecting)) {
            own.video_ssrc = kGoLivePreviewSsrc;
            attach_picture(own, kGoLivePreviewSsrc);
        }
        view->participants[count++] = own;
    }
    const auto& watched = application_stream_view();
    u64 watched_owner = 0;
    // A stream whose owner the channel's known voice states no longer list
    // live (left, moved, stopped) has no tile, even before STREAM_DELETE.
    const auto* owner = voice_state_store_find(ui.voice_states, watched.key.guild_id, watched.key.owner_id);
    const ConstSlice<VoiceState> states = voice_state_store_channel(ui.voice_states, channel_id);
    const bool owner_live = !states.count ||
                            (owner && owner->channel_id == channel_id && voice_state_live(*owner));
    if (watched.state != UiCallStream::none && watched.key.channel_id == channel_id &&
        (owner_live || watched.state == UiCallStream::ended)) {
        watched_owner = watched.key.owner_id;
        UiCallParticipant p{};
        p.user_id = gateway_stream_video_user(watched_owner);
        p.name = user_name(watched_owner);
        p.stream = watched.state;
        p.notice = watched.notice;
        p.paused = watched.paused;
        p.viewers = watched.viewers;
        if (p.stream == UiCallStream::live || p.stream == UiCallStream::reconnecting) {
            p.video_ssrc = watched.video_ssrc;
            attach_picture(p, watched.video_ssrc);
        }
        if (p.stream != UiCallStream::ended && !(p.video_width && p.video_height))
            p.preview = application_stream_preview(watched.key);
        view->participants[count++] = p;
    }
    for (u32 i = 0; i < states.count && count < kUiCallMaximumTiles / 2; ++i) {
        const auto* state = &states[i];
        if (!voice_state_live(*state) || state->user_id == self || state->user_id == watched_owner)
            continue;
        UiCallParticipant p{};
        p.user_id = gateway_stream_video_user(state->user_id);
        p.name = user_name(state->user_id);
        p.stream = UiCallStream::available;
        p.preview = application_stream_preview(gateway_stream_key_for(state->guild_id, channel_id, state->user_id));
        view->participants[count++] = p;
    }
    return count;
}
inline u32 project_participants(u64 channel_id) noexcept {
    auto& ui = *g_app.account_ui;
    const u64 self = ui.chat_state.self_user_id;
    const auto* s = application_voice_call();
    const bool joined = s && s->channel_id == channel_id;
    const u32 streams = project_streams(channel_id);
    u32 count = streams;
    bool self_seen = false;
    // A stage's tiles are its speakers; the audience is the stage band.
    const bool stage = application_stage_channel(channel_id);
    const ConstSlice<VoiceState> states = voice_state_store_channel(ui.voice_states, channel_id);
    for (u32 i = 0; i < states.count; ++i) {
        const auto* state = &states[i];
        self_seen = self_seen || state->user_id == self;
        if (!stage || application_stage_speaker(state->flags))
            add_participant(&count, state->user_id, state->flags, state->user_id == self);
    }
#if defined(__ANDROID__)
    if (view->preview) return count;
#endif
    if (!self_seen && self && !stage) {
        const auto& preferences = application_voice_preferences();
        u32 flags = (preferences.self_mute ? voice_self_mute : 0u) | (preferences.self_deaf ? voice_self_deaf : 0u);
        if (joined && (s->flags & gateway_voice_mute)) flags |= voice_mute;
        if (joined && (s->flags & gateway_voice_deaf)) flags |= voice_deaf;
        if (joined && s->transmitting) flags |= voice_speaking;
        if (count == kUiCallMaximumTiles) --count;
        for (u32 i = count; i > streams; --i) view->participants[i] = view->participants[i - 1];
        u32 at = streams;
        add_participant(&at, self, flags, true);
        ++count;
    }
    return count;
}
#if defined(__ANDROID__)
bool tile_morphing() noexcept { return view->grow.value > .001f || view->shade.value > .004f; }
#endif
UiRect call_viewport() noexcept {
    const UiRect window = application_viewport_dips();
    if (view->fullscreen) return window;
    const UiRect content = ui_scene_content_rectangle(g_app.shell_scene, UiSemantic::content);
#if defined(__ANDROID__)
    // Touch: the call page is the chat page inside the system bars (the column it laid out, wherever the stack has
    // it), or the whole small window in picture-in-picture.
    if (application_android_call_picture_in_picture()) return window;
    const UiInsets safe = application_touch_shell_safe_area();
    if (view->floating) {
        if (tile_morphing())
            return {window.left + safe.left, window.top + safe.top, window.right - safe.right,
                    window.bottom - safe.bottom};
        return {view->pip_x.value, view->pip_y.value, view->pip_x.value + kCallPhonePipSize,
                view->pip_y.value + kCallPhonePipSize};
    }
    if (view->preview) {
        // The preview: a sheet along the bottom inside the system bars, as tall as its content (at most the room under
        // the status bar), lowered by its slide; out of sight before its first step.
        const float bottom = window.bottom - safe.bottom, room = bottom - window.top - safe.top;
        const float height = minimum(ui_call_phone_preview_height(view->preview_count, ui_rect_height(window)), room);
        view->sheet_rect = {window.left + safe.left, bottom - height, window.right - safe.right, bottom};
        const float shift = view->sheet_shown ? view->sheet.offset.value : height;
        return {view->sheet_rect.left, view->sheet_rect.top + shift, view->sheet_rect.right, bottom + shift};
    }
    if (ui_rect_has_area(content))
        return {content.left, window.top + safe.top, content.right, window.bottom - safe.bottom};
#endif
    if (view->split_width > 0 && ui_rect_has_area(content))
        return {content.left - view->split_width, window.top, content.left, window.bottom};
    return {ui_rect_has_area(content) ? content.left : window.left, window.top, window.right, window.bottom};
}
// The channel's text chat can sit beside the call: a guild voice or stage
// channel whose messages this account may read.
bool chat_available(u64 channel_id) noexcept {
    const auto* channel = g_app.account_ui ? chat_state_store_find_channel(g_app.account_ui->chat_state, channel_id)
                                           : nullptr;
    constexpr u32 read = channel_action_view | channel_action_read_history;
    return channel && channel->guild_id && channel_is_voice_chat(channel->type) && channel->permissions_resolved &&
           (channel->actions & read) == read && !(channel->flags & kChannelObfuscatedFlag);
}
bool chat_showing() noexcept {
    return view->chat_open && g_app.account_ui && g_app.account_ui->active_channel_id == view->channel_id &&
           g_app.account_ui->chat_state.selected_channel_id == view->channel_id;
}
void relayout() noexcept {
    synchronize_shell_layout();
    application_repaint();
}
void set_chat(bool open) noexcept {
    if (open) {
        if (!chat_available(view->channel_id)) return;
        view->intent_pending = true;
        if (!application_navigate_known_message(view->channel_id, 0)) return;
        view->intent_pending = true;
    }
    if (view->chat_open == open) return;
    view->chat_open = open;
    relayout();
}
// A 1440p stream (or a 2560-wide source) is presented at its own size: its picture fits a preview atlas page.
static_assert(kVideoMaximumExtent + 2u * kMediaAtlasPadding <= kPreviewMediaAtlasExtent &&
              1440u + 2u * kMediaAtlasPadding <= kPreviewMediaAtlasPageRows);
// The extent for a picture shown in a tile_pixels tile: the largest integer GPU reduction whose result still covers
// the tile, capped at kVideoMaximumExtent. Zero keeps the native picture.
u32 reduction_extent(u32 width, u32 height, u32 tile_pixels) noexcept {
    const u32 longest = width > height ? width : height;
    if (!longest) return 0;
    u32 step = tile_pixels ? longest / tile_pixels : 1;
    const u32 cap = (longest + kVideoMaximumExtent - 1) / kVideoMaximumExtent;
    step = step < cap ? cap : step;
    step = step < 1 ? 1 : step > kGpuVideoReductionMaximum ? kGpuVideoReductionMaximum : step;
    return step == 1 ? 0 : (longest + step - 1) / step;
}
// The latest picture of a stream: true with one texture reference; false may set output->undecodable.
bool video_frame(u32 ssrc, VideoStreamFrame* output) noexcept {
    if (!kUiTouchShell && ssrc == kGoLivePreviewSsrc) return application_go_live_preview(output);
#if defined(MAICORD_CAMERA_SEND)
    if (ssrc == kCameraPreviewSsrc) return account_module_camera_preview(g_app.account.instance, output);
#endif
    return account_module_voice_video_frame(g_app.account.instance, ssrc, output);
}
// Copies the picture for user/ssrc, reduced so its longer side fits extent (0: native).
bool present_video(u64 user_id, u32 ssrc, const VideoStreamFrame& frame, u32 extent) noexcept {
    const auto result =
        renderer_present_video_frame(&g_app.renderer, media_asset_call_video(user_id, ssrc), frame.gpu, extent);
    // Per-frame failures: one line with the error and the count since the previous line, at most every few seconds.
    static VoiceLogLimiter limiter{};
    if (u64 suppressed = 0; !result.ok() && voice_log_limit(&limiter, clock_monotonic_milliseconds(), &suppressed)) {
        log_u64(LogLevel::warning, "voice", "call_video_present_failed", static_cast<u64>(result.error));
        if (suppressed) log_u64(LogLevel::warning, "voice", "call_video_present_failed_suppressed", suppressed);
    }
    return result.ok();
}
// Your stream's and your camera's self-views are local pictures: they need no want.
bool want_video(u64 user_id, bool wanted) noexcept {
    const u64 self = g_app.account_ui->chat_state.self_user_id;
    if (user_id == gateway_stream_video_user(self)) return true;
#if defined(MAICORD_CAMERA_SEND)
    if (user_id == self && own_camera_on()) return true;
#endif
    return account_module_voice_video_wanted(g_app.account.instance, user_id, wanted);
}
const VideoTarget* target_for(ConstSlice<VideoTarget> targets, u64 user_id) noexcept {
    for (u32 i = 0; i < targets.count; ++i)
        if (targets[i].user_id == user_id && targets[i].ssrc) return &targets[i];
    return nullptr;
}
// Reconciles the streams with the targets, sends the changed wants and, when poll is set, presents the visible
// streams' new pictures.
VideoPumpResult pump_video(ConstSlice<VideoTarget> targets, bool poll) noexcept {
    VideoPumpResult result{};
    // Streams whose camera ended are forgotten; the voice server keeps the sink
    // want for the call, so a returning camera starts from an unknown want.
    for (u32 i = 0; i < view->video_count;) {
        const auto* target = target_for(targets, view->videos[i].user_id);
        if (target && target->ssrc == view->videos[i].ssrc) {
            ++i;
            continue;
        }
        if (view->videos[i].ready) result.changed = true;
        view->videos[i] = view->videos[--view->video_count];
    }
    for (u32 t = 0; t < targets.count; ++t) {
        const auto& target = targets[t];
        if (!target.user_id || !target.ssrc || target_for(targets, target.user_id) != &target) continue;
        VideoStream* stream = video_stream(target.user_id);
        if (!stream) {
            if (view->video_count == kVideoStreams) continue;
            stream = &view->videos[view->video_count++];
            *stream = {target.user_id, target.ssrc, 0, 0, 0, 0, VideoWant::unknown, false, false};
        }
        const auto want = target.visible ? VideoWant::wanted : VideoWant::unwanted;
        if (stream->want != want) {
            if (want_video(target.user_id, target.visible)) stream->want = want;
            else result.want_pending = true;
        }
        if (!target.visible) continue;
        result.visible = true;
        if (!poll) continue;
        VideoStreamFrame frame{};
        const bool pictured = video_frame(target.ssrc, &frame);
        if (const bool undecodable = !pictured && frame.undecodable; undecodable != stream->undecodable) {
            stream->undecodable = undecodable;
            result.changed = true;
        }
        if (!pictured) continue;
        const u32 width = frame.display_width ? frame.display_width : frame.gpu.width;
        const u32 height = frame.display_height ? frame.display_height : frame.gpu.height;
        const u32 extent = reduction_extent(frame.gpu.width, frame.gpu.height, target.tile_pixels);
        // A picture the atlas evicted is presented again.
        const bool resident =
            g_app.renderer.preview_media_atlas &&
            media_atlas_peek(g_app.renderer.preview_media_atlas, media_asset_call_video(target.user_id, target.ssrc))
                .ok();
        const bool fresh = !stream->ready || frame.sequence != stream->sequence || extent != stream->extent ||
                           !resident;
        if (fresh && frame.gpu.texture && present_video(target.user_id, target.ssrc, frame, extent)) {
            result.presented = true;
            if (!stream->ready || stream->display_width != width || stream->display_height != height)
                result.changed = true;
            stream->ready = true;
            stream->sequence = frame.sequence;
            stream->extent = extent;
            stream->display_width = static_cast<u16>(width);
            stream->display_height = static_cast<u16>(height);
        }
        if (frame.gpu.texture) {
            gpu_release(frame.gpu.chroma);
            gpu_release(frame.gpu.luma);
            gpu_release(frame.gpu.texture);
        }
    }
    return result;
}
// A camera added or removed (op 12/13): the voice server's announced cameras, in snapshot order, differ.
bool roster_changed(const GatewayClientVoiceVideoSnapshot& a, const GatewayClientVoiceVideoSnapshot& b) noexcept {
    if (a.count != b.count) return true;
    for (u32 i = 0; i < a.count; ++i)
        if (a.users[i].user_id != b.users[i].user_id || a.users[i].ssrc != b.users[i].ssrc) return true;
    return false;
}
// One pass of wants (and pictures when poll is set) against the current tiles.
VideoPumpResult synchronize_video(bool poll) noexcept {
    auto& host = g_app.account;
    const auto* s = application_voice_call();
    if (!host.instance || !s || !ensure_view()) {
        if (!view) return {};
        view->snapshot_valid = false;
        view->video_count = 0;
        return {};
    }
    GatewayClientVoiceVideoSnapshot snapshot{};
    if (!account_module_voice_video_snapshot(host.instance, &snapshot)) return {};
    if (!view->snapshot_valid || snapshot.generation != view->video_generation) {
        // A new voice connection starts with fresh sink wants.
        view->video_count = 0;
        view->video_generation = snapshot.generation;
    }
    // A camera added or removed changes the tiles even when no picture was ready to report a change.
    const bool roster = !view->snapshot_valid || roster_changed(view->snapshot, snapshot);
    copy_value(&view->snapshot, snapshot);
    view->snapshot_valid = true;
    // A window in the tray shows no tile, like a minimized one: no camera or stream picture is wanted.
    const bool shown = scene_visible() && view->channel_id == s->channel_id && g_app.window && application_window_shown();
    const float pixel_scale = static_cast<float>(g_app.renderer.dpi ? g_app.renderer.dpi : 96u) / 96.f;
#if defined(MAICORD_CAMERA_SEND)
    // The announced cameras, the watched stream, your stream's and your camera's self-views.
    VideoTarget targets[kGatewayVoiceVideoUsers + 3];
    const u64 self_camera = own_camera_on() ? g_app.account_ui->chat_state.self_user_id : 0;
#else
    VideoTarget targets[kGatewayVoiceVideoUsers + 2];
#endif
    u32 count = 0;
    const auto add_target = [&](u64 user_id, u32 ssrc) noexcept {
        VideoTarget target{user_id, ssrc, 0, false};
        for (u32 t = 0; shown && t < view->scene.tile_count; ++t) {
            const auto& tile = view->scene.tiles[t];
            if (tile.user_id != user_id || !ui_call_scene_tile_visible(view->scene, t)) continue;
            target.visible = true;
            target.tile_pixels = static_cast<u32>(
                maximum(ui_rect_width(tile.target), ui_rect_height(tile.target)) * pixel_scale + .5f);
        }
        targets[count++] = target;
    };
    for (u32 i = 0; i < snapshot.count; ++i) {
        const auto& user = snapshot.users[i];
#if defined(MAICORD_CAMERA_SEND)
        if (self_camera && user.user_id == self_camera) continue;
#endif
        if (user.user_id && user.ssrc) add_target(user.user_id, user.ssrc);
    }
    // The watched stream is wanted (op 15 on its own connection) only while
    // its tile is visible, like cameras; its picture uses a tagged SSRC.
    const auto& watched = application_stream_view();
    if (watched.video_ssrc && watched.key.channel_id == s->channel_id &&
        (watched.state == UiCallStream::live || watched.state == UiCallStream::reconnecting))
        add_target(gateway_stream_video_user(watched.key.owner_id), watched.video_ssrc);
    // Your own stream's self-preview: the session's picture, never a receive want (none on a phone's page).
    if (UiCallParticipant own{}; !kUiTouchShell && application_go_live_tile(s->channel_id, &own) &&
                                 (own.stream == UiCallStream::live || own.stream == UiCallStream::reconnecting))
        add_target(own.user_id, kGoLivePreviewSsrc);
#if defined(MAICORD_CAMERA_SEND)
    if (self_camera) add_target(self_camera, kCameraPreviewSsrc);
#endif
    auto result = pump_video({targets, count}, poll && shown);
    result.changed = result.changed || roster;
    return result;
}
u64 channel_guild(u64 channel_id) noexcept {
    const auto* channel = chat_state_store_find_channel(g_app.account_ui->chat_state, channel_id);
    return channel ? channel->guild_id : 0;
}
void toggle_focus(u64 user_id) noexcept {
    view->focus_user = view->focus_user == user_id ? 0 : user_id;
    application_repaint();
}
// Opens the view on channel_id: a new channel (or a closed view) starts the join grace again. intent_pending: the
// navigation of the handler that opened it is absorbed by the first synchronize.
void open_view(u64 channel_id, u64 focus_user, bool intent_pending) noexcept {
    if (!view->open || view->channel_id != channel_id) {
        view->opened_ms = clock_monotonic_milliseconds();
        view->joined = false;
    }
    view->open = true;
    view->channel_id = channel_id;
    view->focus_user = focus_user;
    view->intent_revision = g_app.account_ui->chat_state.navigation_intent_revision;
    view->intent_pending = intent_pending;
}
#if defined(__ANDROID__)
inline u64 now_us() noexcept { return static_cast<u64>(clock_now()) / 1000; }
// Springs toward target; at_once (reduced motion) puts it there.
void spring_to(UiSpring* spring, UiSpringSpec spec, float target, float precision, u64 now, bool at_once) noexcept {
    if (at_once) ui_spring_set(spring, target, 0, now);
    ui_spring_animate(spring, spec, target, precision, now);
}
// The voice panel shown: Discord's on the touch shell, none in picture-in-picture.
UiCallPhone phone_mode() noexcept {
    if (application_android_call_picture_in_picture()) return UiCallPhone::off;
    return view->preview ? UiCallPhone::preview : view->floating ? UiCallPhone::floating : UiCallPhone::call;
}
// The floating tile's region, and the room it keeps at the bottom of the page under it: the page the stack rests on or
// heads for, so that a page change moves the tile once, on its spring, as the page starts to slide.
UiRect pip_region() noexcept {
    return call_phone_pip_region(application_viewport_dips(), application_touch_shell_safe_area());
}
float pip_avoid() noexcept {
    return application_touch_shell_focus_page() == UiTouchPage::chat ? kCallPhonePipAvoidChat : kCallPhonePipAvoidHome;
}
// The tile's springs settle where its place puts it now (a page change below moves it), on Discord's PIP_LAYOUT_PHYSICS
// (m .3, d 80, k 150: no overshoot); unless a finger holds it.
constexpr UiSpringSpec kPipLayout{5.963f, 500}, kPipHeld{.791f, 1000};
void pip_follow(u64 now) noexcept {
    if (view->pip_held) return;
    const UiRect r = call_phone_pip_rect(pip_region(), pip_avoid(), view->pip);
    const bool reduced = application_reduced_motion();
    if (view->pip_x.target != r.left || reduced) spring_to(&view->pip_x, kPipLayout, r.left, .5f, now, reduced);
    if (view->pip_y.target != r.top || reduced) spring_to(&view->pip_y, kPipLayout, r.top, .5f, now, reduced);
}
// The voice panel's sheets (PopupOwnerKind::call_panel): a row's action is popup_action_call_panel_first + its kind, a
// participant's popup_action_call_member_first + its place in the scene.
enum class CallPanelRow : u32 { deafen, videos, invite, settings, channel_settings };
PopupItem panel_row(Utf8View label, CallPanelRow row, Utf8View detail, u8 trailing, bool on, bool icon,
                    UiIcon glyph = UiIcon::settings) noexcept {
    PopupItem item{};
    popup_item_set(&item, label, popup_action_call_panel_first + static_cast<u32>(row), popup_item_enabled);
    item.detail = detail;
    item.media_flags = static_cast<u8>(trailing | (on ? kPopupItemSheetSwitchOn : 0));
    item.presentation = icon ? ui_menu_row_presentation(glyph, detail.bytes != 0) : UiMenuRowPresentation{0, detail.bytes != 0};
    return item;
}
inline PopupItem card_start(PopupItem item) noexcept {
    item.flags = static_cast<u16>(item.flags | popup_item_separator_before);
    return item;
}
PopupItem group_title(Utf8View label) noexcept {
    PopupItem item{};
    popup_item_set(&item, label, 0, static_cast<u16>(popup_item_group_title | popup_item_separator_before));
    return item;
}
constexpr Utf8View kDeafen = utf8_literal("Deafen"), kDeafenDetail = utf8_literal("Disables all sound");
constexpr Utf8View kVideos = utf8_literal("Only Show Videos"),
                   kVideosDetail = utf8_literal("Participants without video are hidden");
constexpr Utf8View kSettings = utf8_literal("Voice & Video Settings"),
                   kSettingsDetail = utf8_literal("Your voice and video settings");
bool open_panel_sheet(ConstSlice<PopupItem> items, Utf8View title, Utf8View subtitle = {}) noexcept {
    g_app.popup_scene.sheet_title = title;
    g_app.popup_scene.sheet_subtitle = subtitle;
    if (!popup_scene_open(&g_app.popup_scene, PopupKind::popover, view->channel_id, items, view->scene.bar,
                          application_viewport_dips(), 360.0f)
             .ok())
        return false;
    set_popup_owner(PopupOwnerKind::call_panel);
    refresh_popup_text();
    application_repaint();
    return true;
}
// The call page's motion springs as damping ratio d / (2 sqrt(k m)) and stiffness k / m: the
// header's and the drawer's slides as they hide (UI_SHOW_HIDE: m .4, d 60, k 150), the drawer's rise (DRAWER: m .2,
// d 10, k 200; under the finger m .1, d 20, k 500), a speaking ring (m .32, d 10, k 300); the floating tile's morph to
// and from the page (measured: 50% in 70 ms, settled by 330 ms) and the page's backdrop
// (DrawerShade: m .6, d 30, k 400, no overshoot).
constexpr UiSpringSpec kHeaderSlide{3.873f, 375}, kDrawerSlide{3.873f, 375}, kDrawerRise{.791f, 1000},
                       kDrawerHeld{1.414f, 5000}, kSpeakingRing{.510f, 937.5f}, kTileMorph{1.1f, 552},
                       kShade{.968f, 666.7f};
constexpr float kDipPrecision = .5f, kRingPrecision = 1.f / 256;
void reset_motion() noexcept {
    reset_value(&view->header_lift);
    reset_value(&view->drawer_drop);
    reset_value(&view->drawer_rise);
    view->fade_from = view->fade_to = view->rise_target = view->drawer_scroll = 0;
    view->fade_us = 0;
    view->hiding = view->drawer_held = view->rows_scrolling = false;
}
void follow_chrome(u64 now) noexcept {
    const bool hiding = view->chrome.hidden;
    if (hiding == view->hiding) return;
    view->hiding = hiding;
    const bool reduced = application_reduced_motion();
    view->fade_from = reduced ? static_cast<float>(hiding)
                              : call_phone_fade(view->fade_from, view->fade_to, view->fade_us / 1000, now / 1000);
    view->fade_to = hiding ? 1.f : 0.f;
    view->fade_us = now;
    // Hidden, the header waits its height and 16 above the page and the drawer below it.
    const float lift = hiding ? kUiCallPhoneHeaderRow + 16 : 0.f, drop = hiding ? kUiCallPhoneDrawer : 0.f;
    spring_to(&view->header_lift, kHeaderSlide, lift, kDipPrecision, now, reduced);
    spring_to(&view->drawer_drop, kDrawerSlide, drop, kDipPrecision, now, reduced);
}
void drawer_rests(float* mid, float* top) noexcept {
    ui_call_phone_drawer_rests(view->scene.viewport, mid, top);
}
// Raises or lowers the drawer to `target` (DIPs), from `velocity` (DIPs a second, up positive) when released.
void raise_drawer(float target, UiSpringSpec spec, u64 now, const float* velocity = nullptr) noexcept {
    view->rise_target = target;
    if (target <= 0) view->drawer_scroll = 0;
    if (velocity) {
        ui_spring_step(&view->drawer_rise, now);
        ui_spring_set(&view->drawer_rise, view->drawer_rise.value, *velocity, now);
    }
    spring_to(&view->drawer_rise, spec, target, kDipPrecision, now, application_reduced_motion());
    application_request_frame();
    application_repaint();
}
// Each participant's speaking ring grows in as they speak and out as they stop (in participant order).
void follow_rings(const UiCallParticipant* people, u32 count, u64 now) noexcept {
    CallView::Ring rings[kUiCallMaximumTiles];
    const bool reduced = application_reduced_motion();
    for (u32 i = 0; i < count; ++i) {
        u32 at = 0;
        while (at < view->ring_count && view->rings[at].user_id != people[i].user_id) ++at;
        CallView::Ring ring{};
        if (at < view->ring_count) ring = view->rings[at];
        else ring.user_id = people[i].user_id;
        const float target = people[i].speaking ? 1.f : 0.f;
        if (ring.spring.target != target || reduced)
            spring_to(&ring.spring, kSpeakingRing, target, kRingPrecision, now, reduced);
        rings[i] = ring;
    }
    copy_bytes(view->rings, rings, sizeof(CallView::Ring) * count);
    view->ring_count = count;
}
float ring_of(u32 index) noexcept {
    return index < view->ring_count ? clamp_value(view->rings[index].spring.value, 0.f, 1.f) : 0.f;
}
// The tile's morph (UiCallContent::floating_grow): its growth and the page's backdrop head for `target` (1 the page's
// tile, 0 the tile at rest).
void morph_tile(float target, u64 now) noexcept {
    const bool reduced = application_reduced_motion();
    spring_to(&view->grow, kTileMorph, target, 1.f / 512, now, reduced);
    spring_to(&view->shade, kShade, target, 1.f / 256, now, reduced);
    application_request_frame();
}
// A call in progress floats as its tile once its page closes (Discord's collapse to the in-app PiP), at the place the
// tile last had, shrinking there from the page's tile `from` when given; false when there is no call, or in
// picture-in-picture.
bool float_call(const UiRect* from = nullptr) noexcept {
    const auto* s = application_voice_call();
    if (!s || application_android_call_picture_in_picture()) return false;
    open_view(s->channel_id, 0, false);
    view->floating = true;
    view->preview = view->sheet_shown = view->scrolling = view->pip_held = view->expanding = false;
    reset_motion();
    const u64 now = now_us();
    const UiRect r = call_phone_pip_rect(pip_region(), pip_avoid(), view->pip);
    spring_to(&view->pip_x, kPipLayout, r.left, .5f, now, true);
    spring_to(&view->pip_y, kPipLayout, r.top, .5f, now, true);
    reset_value(&view->grow);
    reset_value(&view->shade);
    if (from && ui_rect_has_area(*from)) {
        view->grow_from = *from;
        ui_spring_set(&view->grow, 1, 0, now);
        ui_spring_set(&view->shade, 1, 0, now);
        morph_tile(0, now);
    }
    application_request_frame();
    application_repaint();
    return true;
}
void collapse_call() noexcept {
    const UiRect from = view->page_tile;
    application_call_close();
    application_touch_shell_leave_chat();
    float_call(&from);
}
// A tap on the floating tile grows it into the call page's tile over the page's backdrop; the page opens once it
// arrives (application_call_touch_frame). Without a page tile seen yet it grows into a page's lone square.
void expand_call() noexcept {
    UiRect to = view->page_tile;
    if (!ui_rect_has_area(to)) {
        const UiRect window = application_viewport_dips();
        const UiInsets safe = application_touch_shell_safe_area();
        const float left = window.left + safe.left + kUiCallPhoneEdge,
                    right = window.right - safe.right - kUiCallPhoneEdge;
        const float top = window.top + safe.top + kUiCallPhoneHeaderRow + kUiCallPhoneEdge,
                    bottom = window.bottom - safe.bottom - kUiCallPhoneDrawer - kUiCallPhoneEdge;
        const float side = minimum(right - left, bottom - top), middle = (top + bottom) * .5f;
        to = {left, middle - side * .5f, left + side, middle + side * .5f};
    }
    view->grow_from = to;
    view->expanding = true;
    morph_tile(1, now_us());
}
// The grown tile becomes the call page: it opens at once, its header and drawer coming in as Discord's do.
void finish_expand(u64 now) noexcept {
    view->expanding = false;
    application_call_open(view->channel_id, 0);
    application_touch_shell_open(UiTouchPage::chat);
    view->hiding = true;
    view->fade_from = view->fade_to = 1;
    ui_spring_set(&view->header_lift, kUiCallPhoneHeaderRow + 16, 0, now);
    ui_spring_set(&view->drawer_drop, kUiCallPhoneDrawer, 0, now);
}
// The channel's details (the title's tap): its name and its people; Channel Settings for those who may
// manage it; Voice & Video Settings, Deafen and Only Show Videos; "N Member(s)" over Invite a friend and a row per
// participant (their profile). Discord's encryption line needs the voice session's DAVE state, which the client does
// not publish.
bool open_details_sheet() noexcept {
    const u64 channel_id = view->channel_id;
    const auto& ui = *g_app.account_ui;
    const auto* channel = chat_state_store_find_channel(ui.chat_state, channel_id);
    const auto& preferences = application_voice_preferences();
    PopupItem items[8 + kUiCallMaximumTiles]{};
    u32 count = 0;
    if (channel && (channel->actions & channel_action_manage_channel))
        items[count++] = panel_row(utf8_literal("Channel Settings"), CallPanelRow::channel_settings,
                                   utf8_literal("Settings for this shared space"), kPopupItemSheetChevron,
                                   false, false);
    items[count++] = card_start(
        panel_row(kSettings, CallPanelRow::settings, kSettingsDetail, kPopupItemSheetChevron, false, true));
    items[count++] = panel_row(kDeafen, CallPanelRow::deafen, kDeafenDetail, kPopupItemSheetSwitch,
                               preferences.self_deaf, true, UiIcon::headphones_off);
    items[count++] = panel_row(kVideos, CallPanelRow::videos, kVideosDetail, kPopupItemSheetSwitch, view->videos_only,
                               true, UiIcon::video);
    u32 members = 0;
    for (u32 i = 0; i < view->scene.participant_count; ++i)
        members += view->scene.participants[i].stream == UiCallStream::none;
    char digits[12];
    const u32 bytes = decimal_write(digits, members);
    view->members_bytes = utf8_copy_truncated(view->members_label, sizeof(view->members_label), {digits, bytes});
    const Utf8View noun = members == 1 ? utf8_literal(" Member") : utf8_literal(" Members");
    view->members_bytes += utf8_copy_truncated(view->members_label + view->members_bytes,
                                               sizeof(view->members_label) - view->members_bytes, noun);
    items[count++] = group_title({view->members_label, view->members_bytes});
    if (channel_guild(channel_id))
        items[count++] = panel_row(utf8_literal("Invite a friend"), CallPanelRow::invite, {}, kPopupItemSheetChevron,
                                   false, true, UiIcon::user_plus);
    // The people in the channel under its name, ", " between them (as many as fit), as Discord's header lists them.
    view->people_bytes = 0;
    for (u32 i = 0; i < view->scene.participant_count; ++i) {
        const auto& p = view->scene.participants[i];
        const auto* user = p.stream == UiCallStream::none ? user_store_find(ui.user_store, p.user_id) : nullptr;
        if (!user) continue;
        PopupItem& item = items[count++];
        popup_item_set(&item, p.name, popup_action_call_member_first + i,
                       static_cast<u16>(popup_item_enabled | popup_item_avatar));
        item.media_id = p.user_id;
        item.media_variant = user_avatar_variant(user_store_avatar_hash(*user));
        const u32 room = sizeof(view->people_label) - view->people_bytes;
        if (view->people_bytes && room > 2) {
            copy_bytes(view->people_label + view->people_bytes, ", ", 2);
            view->people_bytes += 2;
        }
        view->people_bytes += utf8_copy_truncated(view->people_label + view->people_bytes,
                                                  sizeof(view->people_label) - view->people_bytes, p.name);
    }
    return open_panel_sheet({items, count}, {view->scene.title, view->scene.title_bytes},
                            {view->people_label, view->people_bytes});
}
// The voice panel's own controls on a phone; false for those it shares with the desktop view.
bool activate_phone(UiCallControl control) noexcept {
    const u64 channel = view->channel_id;
    if (!view->preview) call_phone_chrome_show(&view->chrome, clock_monotonic_milliseconds());
    switch (control) {
    case UiCallControl::close:
        if (view->preview) touch_sheet_close(&view->sheet, now_us());
        else collapse_call();
        application_request_frame();
        return true;
    case UiCallControl::join:
        // Joins with the mute the mic shows (application_voice_join sends the saved self mute and deafen).
        application_voice_join(channel_guild(channel), channel);
        return true;
    case UiCallControl::invite:
    case UiCallControl::drawer_invite:
    case UiCallControl::invite_nudge:
        application_guild_lifecycle_open_invite(channel_guild(channel), channel);
        return true;
    case UiCallControl::chat:
    case UiCallControl::drawer_chat: {
        // The channel's text chat on the chat page, in the panel's place; a call goes on in its floating tile, whose tap
        // brings the call page back (Discord's text chat of a voice channel).
        const UiRect from = view->page_tile;
        application_call_close();
        if (application_navigate_known_message(channel, 0)) application_touch_shell_open_chat(now_us());
        float_call(&from);
        return true;
    }
    case UiCallControl::channel:
        release_pointer();
        open_details_sheet();
        return true;
    case UiCallControl::drawer: {
        float mid = 0, top = 0;
        drawer_rests(&mid, &top);
        raise_drawer(call_phone_drawer_toggle(view->rise_target, mid), kDrawerRise, now_us());
        return true;
    }
    case UiCallControl::drawer_deafen:
        application_voice_toggle_deafen();
        return true;
    case UiCallControl::drawer_output:
        release_pointer();
        application_android_call_routes_open(view->scene.controls[static_cast<u32>(control)]);
        return true;
    case UiCallControl::drawer_videos:
        view->videos_only = !view->videos_only;
        return true;
    case UiCallControl::drawer_camera:
        view->hide_own_camera = !view->hide_own_camera;
        return true;
    case UiCallControl::drawer_noise: {
        // Noise Suppression: the system's noise suppressor, or its whole voice processing where the device has no
        // noise suppressor of its own to switch (voice_effects_controlled).
        auto& preferences = application_voice_preferences();
        preferences.audio.voice_processing = !preferences.audio.voice_processing;
        // Discord's toast for the switch.
        application_toast_show(UiToastKind::message, preferences.audio.voice_processing
                                                         ? utf8_literal("Noise Suppression On")
                                                         : utf8_literal("Noise Suppression Off"));
        application_voice_settings_changed(true);
        return true;
    }
    case UiCallControl::drawer_settings:
        application_settings_open_key(utf8_literal("voice"));
        return true;
    default: return false;
    }
}
#endif
void activate(UiCallControl control, u64 user_id) noexcept {
#if defined(__ANDROID__)
    if (view->scene.phone != UiCallPhone::off && activate_phone(control)) {
        application_repaint();
        return;
    }
#if defined(MAICORD_CAMERA_SEND)
    // A stop of your camera's zoom pill (user_id: the stop's index) zooms to it.
    if (control == UiCallControl::zoom) {
        call_phone_chrome_show(&view->chrome, clock_monotonic_milliseconds());
        if (g_app.account.instance && user_id < view->scene.zoom_count)
            account_module_camera_zoom(g_app.account.instance, view->scene.zoom_stops[user_id]);
        application_repaint();
        return;
    }
#endif
#endif
    switch (control) {
    case UiCallControl::close:
        application_call_close();
        break;
    case UiCallControl::mute:
        application_voice_toggle_mute();
        break;
    case UiCallControl::deafen:
        application_voice_toggle_deafen();
        break;
    case UiCallControl::disconnect:
        application_voice_leave();
        application_call_close();
        break;
    case UiCallControl::fullscreen:
        set_fullscreen(!view->fullscreen);
        break;
    case UiCallControl::chat:
        release_pointer();
        set_chat(!chat_showing());
        break;
    case UiCallControl::tile_fullscreen:
        if (view->fullscreen && view->focus_user == user_id) set_fullscreen(false);
        else {
            view->focus_user = user_id;
            set_fullscreen(true);
        }
        break;
    case UiCallControl::stream_watch: {
        // Switching from another stream asks nothing, as in the official client.
        const u64 owner = gateway_stream_video_owner(user_id);
        const auto* state = owner ? voice_state_store_find(g_app.account_ui->voice_states,
                                                           channel_guild(view->channel_id), owner)
                                  : nullptr;
        if (state && voice_state_live(*state))
            application_stream_watch(gateway_stream_key_for(state->guild_id, state->channel_id, owner));
        break;
    }
    case UiCallControl::stream_stop:
        if (g_app.account_ui && user_id == gateway_stream_video_user(g_app.account_ui->chat_state.self_user_id)) {
            application_go_live_stop();
            break;
        }
        [[fallthrough]];
    case UiCallControl::stream_dismiss:
        application_stream_stop();
        if (view->focus_user == user_id) view->focus_user = 0;
        break;
    case UiCallControl::stream_viewers:
        release_pointer();
        application_go_live_viewers_open(ui_call_scene_tile_control(view->scene, user_id, control));
        break;
    case UiCallControl::screen_share:
        release_pointer();
        application_go_live_button(view->scene.controls[static_cast<u32>(UiCallControl::screen_share)]);
        break;
    case UiCallControl::stream_volume:
        release_pointer();
        application_stream_menu_open(user_id, ui_call_scene_tile_control(view->scene, user_id, control),
                                     view->fullscreen && view->focus_user == user_id);
        break;
    case UiCallControl::stage_start:
    case UiCallControl::stage_topic:
    case UiCallControl::stage_end:
        release_pointer();
        application_stage_activate(view->channel_id, control, user_id);
        break;
    case UiCallControl::stage_hand:
    case UiCallControl::stage_become:
    case UiCallControl::stage_audience:
    case UiCallControl::stage_accept:
    case UiCallControl::stage_decline:
    case UiCallControl::stage_invite:
    case UiCallControl::stage_move:
        application_stage_activate(view->channel_id, control, user_id);
        break;
    case UiCallControl::soundboard:
        release_pointer();
        application_soundboard_toggle(view->channel_id,
                                      view->scene.controls[static_cast<u32>(UiCallControl::soundboard)]);
        break;
#if defined(__ANDROID__)
    case UiCallControl::route:
        release_pointer();
        application_android_call_routes_open(view->scene.controls[static_cast<u32>(UiCallControl::route)]);
        break;
#endif
#if defined(MAICORD_CAMERA_SEND)
    case UiCallControl::camera:
        // Turned on facing the user, as Discord's mobile camera starts; on Android once its permission is granted
        // (the answer turns it on, permissions.hpp).
        if (!g_app.account.instance) break;
        if (view->scene.camera == UiCallCamera::on)
            account_module_camera(g_app.account.instance, AccountCamera::off);
#if defined(__ANDROID__)
        else if (application_android_permission(AndroidPermissionUse::call_camera))
#else
        else
#endif
            account_module_camera(g_app.account.instance, AccountCamera::front);
        break;
#endif
    default: break;
    }
    application_repaint();
}
bool clear_hover() noexcept {
    if (!ui_call_scene_set_hover(&view->scene, -1e7f, -1e7f)) return false;
    application_repaint();
    return true;
}
// Keys that would edit or send through the hidden composer.
inline bool editing_key(u32 key) noexcept {
    const bool control = application_control_down(), alt = application_alt_down();
    if (alt) return false;
    if (control) return key == 'V' || key == 'Z' || key == 'Y' || key == key::backspace || key == key::del;
    switch (key) {
    case key::enter: case key::backspace: case key::del: case key::space: case key::tab: case key::up: case key::down:
    case key::left: case key::right: case key::page_up: case key::page_down: case key::home: case key::end:
        return true;
    default: return false;
    }
}
}

bool application_call_open(u64 channel_id, u64 focus_user) noexcept {
    if (!g_app.account_ui || g_app.login.visible || !ensure_view()) return false;
    if (!channel_id)
        if (const auto* s = application_voice_call()) channel_id = s->channel_id;
    if (!channel_id) return false;
    if (application_search_active()) application_search_close_panel();
    if (application_pinned_messages_active()) application_pinned_messages_close();
    if (application_thread_browser_active()) application_thread_browser_close();
    application_content_page_close();
    open_view(channel_id, focus_user, true);
#if defined(__ANDROID__)
    view->preview = view->sheet_shown = view->floating = view->pip_held = false;
    call_phone_chrome_show(&view->chrome, clock_monotonic_milliseconds());
    reset_motion();
    application_touch_shell_open_chat(now_us());
#endif
    application_repaint();
    return true;
}

void application_call_close() noexcept {
    if (!view || (!view->open && !view->window_fullscreen)) return;
    release_pointer();
    set_fullscreen(false);
    set_window_fullscreen(false);
    view->open = false;
    view->focus_user = 0;
#if defined(__ANDROID__)
    view->preview = view->sheet_shown = view->floating = view->pip_held = false;
#endif
    const bool split = view->split_width > 0;
    view->chat_open = false;
    view->split_width = 0;
    ui_call_scene_release(&view->scene);
    if (g_app.renderer.call_scene == &view->scene) g_app.renderer.call_scene = nullptr;
    if (split) relayout();
    application_repaint();
}

// The call view in sight: on a phone its page, not the floating tile.
bool application_call_visible() noexcept {
#if defined(__ANDROID__)
    if (view && view->floating) return false;
#endif
    return scene_visible();
}

void application_call_synchronize() noexcept {
    if (!view) return;
    if (!view->open) {
        if (g_app.renderer.call_scene == &view->scene) g_app.renderer.call_scene = nullptr;
        return;
    }
    if (g_app.account_ui && view->intent_pending) {
        view->intent_pending = false;
        view->intent_revision = g_app.account_ui->chat_state.navigation_intent_revision;
    }
#if defined(__ANDROID__)
    const bool floating = view->floating;
    if (floating && g_app.account_ui)
        view->intent_revision = g_app.account_ui->chat_state.navigation_intent_revision;
#else
    constexpr bool floating = false;
#endif
    if (!g_app.account_ui || g_app.login.visible ||
        g_app.account_ui->chat_state.navigation_intent_revision != view->intent_revision ||
        (!floating && (application_search_active() || application_pinned_messages_active() ||
                       application_thread_browser_read_blocked()))) {
        application_call_close();
        return;
    }
    const u64 now = clock_monotonic_milliseconds();
    const auto* s = application_voice_call();
    const bool call = s != nullptr;
#if defined(__ANDROID__)
    const bool preview = view->preview;
    if (!preview && !view->floating && phone_mode() == UiCallPhone::call && !application_touch_shell_chat_shown()) {
        application_call_close();
        float_call();
        return;
    }
#else
    constexpr bool preview = false;
#endif
    // Leaving, a server disconnect or a connection that failed for good ends the view; a join still in flight keeps
    // it for the grace period. A preview joins nothing: no join to wait for, nothing to follow.
    if (!preview) {
        const bool failed =
            call && (s->error != GatewayVoiceError::none || s->connection_error != VoiceConnectionError::none);
        if (call && !failed && s->channel_id == view->channel_id) view->joined = true;
        else if (failed || view->joined || now - view->opened_ms >= kJoinGraceMs) {
            if (!call || failed) {
                application_call_close();
                return;
            }
            view->channel_id = s->channel_id; // Moved by the server: follow the call.
        }
    }
    if (call && !view->snapshot_valid) synchronize_video(false);
#if defined(__ANDROID__)
    u32 count = project_participants(view->channel_id);
    if (view->videos_only && !view->preview) {
        u32 kept = 0;
        for (u32 i = 0; i < count; ++i)
            if (view->participants[i].video_ssrc || view->participants[i].stream != UiCallStream::none)
                view->participants[kept++] = view->participants[i];
        count = kept;
    }
    view->preview_count = count;
#else
    const u32 count = project_participants(view->channel_id);
#endif
    const bool joined = call && s->channel_id == view->channel_id;
    const auto& preferences = application_voice_preferences();
    UiCallContent content{};
    content.title = call_title(view->channel_id);
    content.participants = {view->participants, count};
    content.focus_user = view->focus_user;
    content.gap = application_theme().scale.space_4;
    content.fullscreen = view->fullscreen;
    content.connected = joined && s->socket_phase == VoiceSocketPhase::open && s->udp_phase == VoiceUdpPhase::ready;
    content.self_mute = preferences.self_mute;
    content.self_deaf = preferences.self_deaf;
    content.server_mute = joined && (s->flags & gateway_voice_mute);
    content.server_deaf = joined && (s->flags & gateway_voice_deaf);
    content.stage = application_stage_content(view->channel_id);
    content.chat_available = chat_available(view->channel_id);
    if (view->chat_open && (!content.chat_available || !chat_showing())) {
        view->chat_open = false;
        relayout();
    }
    content.chat_open = view->chat_open;
    content.soundboard_available = joined && !content.stage.active && application_soundboard_available(view->channel_id);
    content.soundboard_open = content.soundboard_available && application_soundboard_picker_open();
    content.share = joined ? application_go_live_share(view->channel_id) : UiCallShare::not_allowed;
#if defined(__ANDROID__)
    const CallRoute route = application_android_call_route();
    content.route = true;
    content.route_icon = route == CallRoute::earpiece  ? UiIcon::phone
                         : route == CallRoute::speaker ? UiIcon::speaker
                                                       : UiIcon::headphones;
    content.picture_in_picture = application_android_call_picture_in_picture();
    for (u32 i = 0; content.picture_in_picture && !content.focus_user && i < count; ++i)
        if (view->participants[i].video_ssrc) content.focus_user = view->participants[i].user_id;
    for (u32 i = 0; content.picture_in_picture && !content.focus_user && i < count; ++i)
        if (view->participants[i].speaking) content.focus_user = view->participants[i].user_id;
#endif
#if defined(MAICORD_CAMERA_SEND)
    const u8 camera = g_app.account.instance ? account_module_camera_state(g_app.account.instance) : 0;
    if (!call && (camera & kAccountCameraOn))
        account_module_camera(g_app.account.instance, AccountCamera::off);
    content.camera = !joined || !(camera & kAccountCameraAvailable) ? UiCallCamera::unavailable
                     : camera & kAccountCameraOn                    ? UiCallCamera::on
                                                                    : UiCallCamera::off;
    if (content.camera == UiCallCamera::on) {
        const AccountCameraZoom zoom = account_module_camera_zoom(g_app.account.instance, 0);
        content.zoom = {zoom.min, zoom.max, zoom.ratio};
    }
#endif
#if defined(__ANDROID__)
    content.phone = phone_mode();
    if (content.phone != UiCallPhone::off) {
        const auto* channel = chat_state_store_find_channel(g_app.account_ui->chat_state, view->channel_id);
        content.invite = channel && channel->guild_id;
        // Alone in a server's channel you are in: Discord's "Add people to Voice Chat" row.
        content.invite_nudge = content.invite && joined && count == 1;
        content.stage_join = channel && channel->type == 13;
        // The title's and the names' shaped widths in their own styles (fallback fonts included), at most the page's.
        const float page_width = ui_rect_width(call_viewport());
        content.title_width = shell_text_width(&g_app.account_ui->text_measure_cache, view->channel_id,
                                               kShellMeasureTouchCallTitle, content.title, kShellTouchTitleStyle,
                                               page_width);
        const u64 motion_us = now_us();
        // Edge to edge: the call page's surface (and the backdrop of a tile morphing to or from it) goes on under both
        // system bars, the preview sheet's under the navigation bar.
        const UiInsets safe = application_touch_shell_safe_area();
        const bool page = !view->fullscreen && (content.phone == UiCallPhone::call ||
                                                (content.phone == UiCallPhone::floating && tile_morphing()));
        content.bars_top = page ? safe.top : 0;
        content.bars_bottom = page || content.phone == UiCallPhone::preview ? safe.bottom : 0;
        if (content.phone == UiCallPhone::call) {
            if (view->rise_target > 0 || view->drawer_held) call_phone_chrome_show(&view->chrome, now);
            if (call_phone_chrome_step(&view->chrome, now)) application_repaint();
            follow_chrome(motion_us);
            content.chrome_fade =
                call_phone_fade(view->fade_from, view->fade_to, view->fade_us / 1000, motion_us / 1000);
            content.header_lift = view->header_lift.value;
            content.drawer_drop = view->drawer_drop.value;
            content.drawer_rise = view->drawer_rise.value;
            content.drawer_scroll = view->drawer_scroll;
            // The drawer's rows: Show Chat with a text chat, Invite a friend in a server.
            content.drawer_rows = static_cast<u16>(
                (content.chat_available ? ui_call_row_chat : 0u) | ui_call_row_deafen | ui_call_row_output |
                ui_call_row_videos | ui_call_row_camera | (content.invite ? ui_call_row_invite : 0u) |
                ui_call_row_noise | ui_call_row_settings);
            content.drawer_on = static_cast<u16>(
                (preferences.self_deaf ? ui_call_row_deafen : 0u) | (view->videos_only ? ui_call_row_videos : 0u) |
                (view->hide_own_camera ? 0u : ui_call_row_camera) |
                (preferences.audio.voice_processing ? ui_call_row_noise : 0u));
        } else if (content.phone == UiCallPhone::floating) {
            // The floating tile: the participant Discord's PiP picks, at the place its springs head for, and its morph
            // to or from the page.
            view->pip_user = content.focus_user = call_phone_pip_user({view->participants, count}, view->pip_user);
            pip_follow(motion_us);
            content.floating_grow = view->grow.value;
            content.floating_shade = view->shade.value;
            content.floating_tile = {view->pip_x.value, view->pip_y.value, view->pip_x.value + kCallPhonePipSize,
                                     view->pip_y.value + kCallPhonePipSize};
            content.floating_from = view->grow_from;
        }
        content.chrome_hidden = view->chrome.hidden;
        follow_rings(view->participants, count, motion_us);
        for (u32 i = 0; i < count; ++i) {
            auto& p = view->participants[i];
            p.ring = content.phone == UiCallPhone::floating ? 0.f : ring_of(i);
            const Utf8View shown = p.name.bytes ? p.name : utf8_literal("Unknown user");
            p.name_width = shell_text_width(&g_app.account_ui->text_measure_cache, p.user_id,
                                            kShellMeasureTouchCallName, shown, kShellTouchCallNameStyle, page_width);
            const auto* user = p.has_avatar ? user_store_find(g_app.account_ui->user_store, p.user_id) : nullptr;
            u32 t = 0;
            while (t < view->tint_count && view->tints[t].user_id != p.user_id) ++t;
            MediaAssetKey key{};
            if (t == view->tint_count && user && view->tint_count < kUiCallMaximumTiles &&
                avatar_media_key(user->id, user_store_avatar_hash(*user), &key) &&
                renderer_media_dominant_color(&g_app.renderer, key, &view->tints[t].rgb))
                view->tints[view->tint_count++].user_id = p.user_id;
            if (t < view->tint_count) {
                p.tile_rgb = view->tints[t].rgb;
                p.tile_tinted = true;
            }
        }
    }
    // A page that rises over the shell's pages (You, Settings) covers the floating tile at rest, as Discord's do: the
    // tile neither shows nor takes a tap there (while such a page rises or falls the renderer draws it under it).
    if (content.phone == UiCallPhone::floating && application_touch_shell_covered()) {
        if (g_app.renderer.call_scene == &view->scene) {
            g_app.renderer.call_scene = nullptr;
            application_repaint();
        }
        return;
    }
#endif
    // The search pass (earlier this frame) placed its field in the header.
    content.search_width = g_app.renderer.search_scene ? view->search_width : 0;
    const u32 revision = view->scene.revision;
    if (!ui_call_scene_update(&view->scene, content, call_viewport(), application_motion_now_ms(),
                              application_reduced_motion())) {
        // Too small to lay out (a tiny window): leave the content visible.
        if (g_app.renderer.call_scene == &view->scene) {
            g_app.renderer.call_scene = nullptr;
            application_repaint();
        }
        return;
    }
    if (view->focus_user && !view->scene.focus_user) view->focus_user = 0;
#if defined(__ANDROID__)
    if (view->scene.phone == UiCallPhone::call)
        if (const auto* tile = ui_call_scene_find_tile(
                view->scene, call_phone_pip_user({view->participants, count}, view->pip_user)))
            view->page_tile = tile->display;
#endif
    if (g_app.renderer.call_scene != &view->scene || revision != view->scene.revision) {
        g_app.renderer.call_scene = &view->scene;
        g_app.renderer.retained_presentation.valid = false;
    }
    for (u32 i = 0; !view->next_poll_ms && i < count; ++i)
        if (view->participants[i].video_ssrc) view->next_poll_ms = now + 1;
}

namespace {
HANDLE video_notification() noexcept {
    const auto& host = g_app.account;
    return host.instance ? account_module_voice_video_notification(host.instance) : nullptr;
}
u64 poll_interval() noexcept { return video_notification() ? kVideoSignaledPollMs : kVideoPollMs; }
}

HANDLE application_call_video_notification() noexcept {
    return view && view->next_poll_ms ? video_notification() : nullptr;
}

// A new-picture signal makes an armed poll due; nothing visible stays unarmed.
void application_call_video_signaled() noexcept {
    if (view && view->next_poll_ms) view->next_poll_ms = clock_monotonic_milliseconds();
}

void application_call_pump(bool* repaint_requested) noexcept {
    if (!g_app.account_ui) return;
    application_stream_pump();
    application_private_header_pump();
    const u64 now = clock_monotonic_milliseconds();
    // Poll when due (or unscheduled); earlier pumps only reconcile wants, so
    // a busy frame loop never postpones the next poll.
    const u64 next = view ? view->next_poll_ms : 0;
    const bool poll = !next || now >= next;
    const auto result = synchronize_video(poll);
#if defined(__ANDROID__)
    // The channel list's voice session timers tick each second (touch_shell.hpp), with or without a call view.
    if (const u64 timer = application_touch_shell_voice_timer_wake(); timer && now >= timer)
        *repaint_requested = true;
#endif
    if (!view) return;
    if (poll || !result.visible) view->next_poll_ms = result.visible ? now + poll_interval() : 0;
    if (result.want_pending && !view->next_poll_ms) view->next_poll_ms = now + kVideoWantRetryMs;
    const u64 morph = scene_visible() ? ui_call_scene_next_wake(view->scene, application_reduced_motion()) : 0;
#if defined(__ANDROID__)
    // The call page's header and drawer hide at their deadline (application_call_synchronize).
    const u64 chrome = scene_visible() && view->scene.phone == UiCallPhone::call
                           ? call_phone_chrome_deadline(view->chrome)
                           : 0;
#else
    constexpr u64 chrome = 0;
#endif
    if (result.presented || result.changed || (morph && now >= morph) || (chrome && now >= chrome)) {
        *repaint_requested = true;
        if (result.changed) g_app.renderer.retained_presentation.valid = false;
    }
}

void application_call_voice_pump() noexcept {
    if (!g_app.account_ui) return;
    application_stream_pump();
    application_private_header_pump();
    const auto result = synchronize_video(false);
    if (!view) return;
    if (result.visible && !view->next_poll_ms)
        view->next_poll_ms = clock_monotonic_milliseconds() + poll_interval();
    if (result.changed) application_repaint();
}

u64 application_call_next_wake() noexcept {
    u64 wake = earliest_deadline(application_stream_next_wake(), application_private_header_next_wake());
#if defined(__ANDROID__)
    wake = earliest_deadline(wake, application_touch_shell_voice_timer_wake());
#endif
    if (!view) return wake;
    wake = earliest_deadline(wake, view->next_poll_ms);
    // A join that never shows up closes the view when its grace runs out.
    if (view->open && !view->joined) wake = earliest_deadline(wake, view->opened_ms + kJoinGraceMs);
    if (scene_visible())
        wake = earliest_deadline(wake, ui_call_scene_next_wake(view->scene, application_reduced_motion()));
#if defined(__ANDROID__)
    if (scene_visible() && view->scene.phone == UiCallPhone::call)
        wake = earliest_deadline(wake, call_phone_chrome_deadline(view->chrome));
#endif
    return wake;
}

bool application_call_window_event(const WindowEvent& event) noexcept {
    if (!view) return false;
    if (event.type == EventType::capture_lost || event.type == EventType::cancel_input || input_focus_lost(event)) {
        if (view->captured && (event.type != EventType::capture_lost || event.focus.other != g_app.window)) {
            view->captured = false;
            view->pressed = UiCallControl::none;
            view->pressed_user = 0;
            if (ui_call_scene_set_pressed(&view->scene, UiCallControl::none)) application_repaint();
        }
        return false;
    }
    if (!scene_visible()) return false;
    if (event.type == EventType::pointer_leave) {
        clear_hover();
        return false;
    }
    if (modal_open()) {
        if (event.type == EventType::pointer_move) clear_hover();
        return false;
    }
    auto& scene = view->scene;
#if defined(MAICORD_TOUCH_SHELL)
    // The floating tile covers no field: keys and text go to the one under it (the composer).
    if (scene.phone == UiCallPhone::floating && (input_plain_key(event) || event.type == EventType::character))
        return false;
#endif
    if (input_plain_key(event)) {
        const u32 key = event.key.key;
        const bool down = event.type == EventType::key_down;
        if (key == key::escape && down && !application_control_down() && !application_shift_down() &&
            !application_alt_down()) {
            if (view->fullscreen) {
                set_fullscreen(false);
                return true;
            }
            if (view->focus_user) {
                toggle_focus(view->focus_user);
                return true;
            }
            return false;
        }
        if (!editing_key(key) || view->split_width > 0) return false;
        application_custom_keybind_input(down ? UiInputKind::key_down : UiInputKind::key_up, key,
                                         input_key_was_down(event));
        return true;
    }
    if (event.type == EventType::character && (event.flags & ev_system) == 0) return view->split_width <= 0;
    if (event.type == EventType::pointer_move) {
        const float x = client_dip_x(event), y = client_dip_y(event);
        if (ui_call_scene_set_hover(&scene, x, y)) application_repaint();
        return view->captured || ui_call_scene_contains(scene, x, y);
    }
    if (window_event_sent(EventType::cursor_query) && event.type == EventType::cursor_query) {
        UiPoint point{};
        if (!client_cursor_dip(event, &point) || !ui_call_scene_contains(scene, point.x, point.y))
            return false;
        const auto hit = ui_call_scene_hit_test(scene, point.x, point.y);
        const bool actionable = hit.control != UiCallControl::none ? ui_call_control_enabled(scene, hit.control)
                                                                   : hit.user_id != 0;
        application_set_cursor(ui_action_cursor(actionable));
        return true;
    }
    if (input_down(event)) {
        const float x = client_dip_x(event), y = client_dip_y(event);
        if (!ui_call_scene_contains(scene, x, y)) return false;
        window_focus(g_app.window);
        const auto hit = ui_call_scene_hit_test(scene, x, y);
        if (input_double(event) && hit.control == UiCallControl::none && hit.user_id) {
            activate(UiCallControl::tile_fullscreen, hit.user_id);
            return true;
        }
        if (hit.control != UiCallControl::none && !ui_call_control_enabled(scene, hit.control)) return true;
        view->pressed = hit.control;
        view->pressed_user = hit.user_id;
        if (hit.control != UiCallControl::none || hit.user_id) {
            ui_call_scene_set_pressed(&scene, hit.control);
            window_capture_pointer(g_app.window);
            view->captured = true;
            application_repaint();
        }
        return true;
    }
    if (input_release(event)) {
        const float x = client_dip_x(event), y = client_dip_y(event);
        const bool pressed = view->pressed != UiCallControl::none || view->pressed_user;
        const auto control = view->pressed;
        const u64 user = view->pressed_user;
        release_pointer();
#if defined(__ANDROID__)
        // A phone's panel: a participant of the preview opens their profile, a tap on a call's stage shows or hides its
        // header and drawer (call_phone.hpp).
        if (scene.phone != UiCallPhone::off && control == UiCallControl::none) {
            if (!ui_call_scene_contains(scene, x, y)) return pressed;
            // The floating tile: a tap grows it back into the call page (Discord's setMode(PANEL)).
            if (scene.phone == UiCallPhone::floating) {
                if (!view->expanding) expand_call();
                return true;
            }
            // The drawer is a surface of its own: a tap on its blank part does nothing; raised, a tap above it lowers
            // it.
            if (scene.phone == UiCallPhone::call && !view->chrome.hidden) {
                if (ui_rect_contains(scene.bar, x, y)) return true;
                if (view->rise_target > 0) {
                    raise_drawer(0, kDrawerRise, now_us());
                    return true;
                }
            }
            const auto at = ui_call_scene_hit_test(scene, x, y);
            const auto* tile = ui_call_scene_find_tile(scene, at.user_id);
            switch (call_phone_tap(scene.phone, at)) {
            case CallPhoneTap::profile:
                if (tile) application_profile_open(at.user_id, tile->display);
                break;
            case CallPhoneTap::chrome:
                call_phone_chrome_toggle(&view->chrome, clock_monotonic_milliseconds());
                application_repaint();
                break;
            default: break;
            }
            return true;
        }
#endif
        if (!pressed) return ui_call_scene_contains(scene, x, y);
        const auto hit = ui_call_scene_hit_test(scene, x, y);
        if (control != UiCallControl::none && hit.control == control) activate(control, user);
        else if (control == UiCallControl::none && user && hit.user_id == user && hit.control == UiCallControl::none)
            toggle_focus(user);
        application_repaint();
        return true;
    }
    if (event.type == EventType::wheel) {
        const UiPoint point = client_wheel_dip(event);
        if (!ui_call_scene_contains(scene, point.x, point.y)) return false;
        const bool horizontal = input_horizontal_wheel(event);
        const float pixels = static_cast<float>(horizontal ? event.wheel.dx120 : event.wheel.dy120) / 120.0f * 80;
        if (ui_call_scene_scroll(&scene, point.x, point.y, horizontal ? pixels : -pixels))
            application_repaint();
        return true;
    }
    if (input_other_button(event) && (event.flags & ev_double_click) == 0)
        return ui_call_scene_contains(scene, client_dip_x(event), client_dip_y(event));
    if (event.type == EventType::context_menu) {
        if ((event.flags & ev_keyboard) != 0) return false;
        const UiPoint point = client_context_dip(event);
        if (!ui_call_scene_contains(scene, point.x, point.y)) return false;
        const auto hit = ui_call_scene_hit_test(scene, point.x, point.y);
        if (hit.user_id && gateway_stream_video_user_tagged(hit.user_id))
            application_stream_menu_open(hit.user_id, {point.x, point.y, point.x + 1, point.y + 1},
                                         view->fullscreen && view->focus_user == hit.user_id);
        return true;
    }
    return false;
}

bool application_call_header_search(float width, UiRect* field) noexcept {
    reset_value(field);
    if (!view) return false;
    view->search_width = 0;
    if (!view->open || !g_app.account_ui || g_app.login.visible || application_settings_active() ||
        view->split_width > 0)
        return false;
    if (view->fullscreen) return true;
    const UiRect viewport = call_viewport();
    *field = ui_call_header_layout({viewport.left, viewport.top, viewport.right, viewport.top + kUiCallHeaderHeight},
                                   chat_available(view->channel_id), width)
                 .search;
    if (ui_rect_has_area(*field)) view->search_width = width;
    return true;
}

float application_call_chat_split(float available) noexcept {
    // The chat column keeps a readable width; the call keeps room for tiles.
    constexpr float kChatMinimum = 340, kChatMaximum = 520, kCallMinimum = 360;
    if (!view) return 0;
    float split = 0;
    if (view->open && view->chat_open && !view->fullscreen && available > 0) {
        const float chat = minimum(maximum(available * .4f, kChatMinimum), kChatMaximum);
        if (available - chat >= kCallMinimum) split = available - chat;
    }
    view->split_width = split;
    return split;
}

void application_call_toggle_tile_fullscreen(u64 tile_id) noexcept {
    if (view && view->open && tile_id) activate(UiCallControl::tile_fullscreen, tile_id);
}

void application_call_release() noexcept {
    application_call_close();
    if (!view) return;
    view->video_count = 0;
    view->snapshot_valid = false;
    view->next_poll_ms = 0;
}

#if defined(__ANDROID__)
bool application_call_preview(u64 channel_id) noexcept {
    if (!g_app.account_ui || g_app.login.visible || !channel_id || !ensure_view()) return false;
    application_call_close();
    open_view(channel_id, 0, true);
    view->preview = true;
    view->sheet_shown = view->scrolling = false;
    reset_value(&view->sheet);
    // Its height from the start: the sheet slides in from below by exactly that.
    view->preview_count = project_participants(channel_id);
    application_request_frame();
    application_repaint();
    return true;
}

bool application_call_touch_gesture(const UiGestureEvent& event, u64 now_us) noexcept {
    if (!view || !view->open || !scene_visible()) return false;
    const bool start = event.kind == UiGestureKind::pan_start, end =
        event.kind == UiGestureKind::pan_end || event.kind == UiGestureKind::cancel;
    if (view->preview) {
        if (!view->sheet_shown || view->sheet.closing) return false;
        if (view->sheet.held) {
            if (event.kind == UiGestureKind::pan) touch_sheet_drag(&view->sheet, event.dy, now_us);
            else if (end)
                touch_sheet_release(&view->sheet, event.kind == UiGestureKind::pan_end ? event.vy : 0, now_us);
            return true;
        }
        if (!start || event.y - event.dy < view->sheet_rect.top + view->sheet.offset.value) return false;
        if (event.axis == UiGestureAxis::vertical) touch_sheet_drag(&view->sheet, event.dy, now_us);
        return true;
    }
    if (view->floating) {
        // The floating tile: a pan that starts on it carries it, the tile following the finger on Discord's drawer
        // spring; released, it goes to the border point its speed picks (call_phone_pip_release).
        if (start) {
            view->pip_held = ui_call_scene_contains(view->scene, event.x - event.dx, event.y - event.dy);
            view->pip_grab_x = view->pip_x.value;
            view->pip_grab_y = view->pip_y.value;
        }
        if (!view->pip_held) return false;
        if (end) {
            view->pip_held = false;
            const bool flung = event.kind == UiGestureKind::pan_end;
            const float vx = flung ? event.vx : 0, vy = flung ? event.vy : 0, half = kCallPhonePipSize * .5f;
            view->pip = call_phone_pip_release(pip_region(), view->pip_grab_x + half, view->pip_grab_y + half, vx, vy);
            ui_spring_step(&view->pip_x, now_us);
            ui_spring_step(&view->pip_y, now_us);
            ui_spring_set(&view->pip_x, view->pip_x.value, vx, now_us);
            ui_spring_set(&view->pip_y, view->pip_y.value, vy, now_us);
            view->pip_x.target = view->pip_y.target = -1;
            pip_follow(now_us);
        } else {
            view->pip_grab_x += event.dx;
            view->pip_grab_y += event.dy;
            ui_spring_animate(&view->pip_x, kPipHeld, view->pip_grab_x, .5f, now_us);
            ui_spring_animate(&view->pip_y, kPipHeld, view->pip_grab_y, .5f, now_us);
        }
        application_repaint();
        return true;
    }
#if defined(MAICORD_CAMERA_SEND)
    // A pinch on your own tile while it shows your camera zooms it, from the factor in use (ui_call_zoom_pinch).
    if (event.kind == UiGestureKind::pinch_start) {
        view->zooming = g_app.account.instance && ui_call_scene_zoom_tile(view->scene, event.x, event.y);
        view->zoom_ratio = view->scene.zoom.ratio;
    }
    if (view->zooming) {
        if (event.kind == UiGestureKind::pinch_start || event.kind == UiGestureKind::pinch) {
            const UiCallZoom& zoom = view->scene.zoom;
            view->zoom_ratio = ui_call_zoom_pinch(view->zoom_ratio, event.scale, zoom.min, zoom.max);
            account_module_camera_zoom(g_app.account.instance, view->zoom_ratio);
            application_repaint();
        } else view->zooming = false;
        return true;
    }
#endif
    // The call page: a vertical pan that starts on the drawer raises or lowers it, its rows scrolling instead once it
    // is at the top; one elsewhere scrolls the tiles (more than fit), not the chat under it.
    const UiCallScene& scene = view->scene;
    float mid = 0, top = 0;
    drawer_rests(&mid, &top);
    if (start) {
        const float x = event.x - event.dx, y = event.y - event.dy;
        const bool vertical = event.axis == UiGestureAxis::vertical;
        view->drawer_held = vertical && scene.phone == UiCallPhone::call && !view->chrome.hidden &&
                            ui_rect_contains(scene.bar, x, y);
        view->rows_scrolling = view->drawer_held && view->rise_target >= top && scene.drawer_scroll_max > 0 &&
                               ui_rect_contains(scene.rows_clip, x, y) && (event.dy < 0 || view->drawer_scroll > 0);
        view->scrolling = vertical && !view->drawer_held && ui_call_scene_contains(scene, x, y);
    }
    if (view->drawer_held) {
        if (view->rows_scrolling) {
            if (!end) {
                view->drawer_scroll = clamp_value(view->drawer_scroll - event.dy, 0.f, scene.drawer_scroll_max);
                application_repaint();
            }
        } else if (end) {
            const float vy = event.kind == UiGestureKind::pan_end ? event.vy : 0, velocity = -vy;
            raise_drawer(call_phone_drawer_rest(view->rise_target, vy, mid, top), kDrawerRise, now_us, &velocity);
        } else raise_drawer(clamp_value(view->rise_target - event.dy, 0.f, top), kDrawerHeld, now_us);
        if (end) view->drawer_held = view->rows_scrolling = false;
        return true;
    }
    if (!view->scrolling) return false;
    if (end) view->scrolling = false;
    else if (ui_call_scene_scroll(&view->scene, event.x, event.y, -event.dy)) application_repaint();
    return true;
}

bool application_call_touch_frame(u64 present_us) noexcept {
    if (!view || !view->open) return false;
    bool rings = false;
    for (u32 i = 0; i < view->ring_count; ++i)
        rings = ui_spring_step(&view->rings[i].spring, present_us) || rings;
    if (!view->preview) {
        bool moving = rings || present_us < view->fade_us + kCallPhoneFadeMs * 1000;
        moving = ui_spring_step(&view->header_lift, present_us) || moving;
        moving = ui_spring_step(&view->drawer_drop, present_us) || moving;
        moving = ui_spring_step(&view->drawer_rise, present_us) || moving;
        moving = ui_spring_step(&view->pip_x, present_us) || moving;
        moving = ui_spring_step(&view->pip_y, present_us) || moving;
        const bool growing = ui_spring_step(&view->grow, present_us);
        moving = ui_spring_step(&view->shade, present_us) || growing || moving;
        if (view->floating && view->expanding && (!growing || view->grow.value > .995f)) {
            finish_expand(present_us);
            moving = true;
        }
        if (moving) application_repaint();
        return moving;
    }
    if (!view->sheet_shown) {
        // Slides up from below the window's bottom (Discord's sheet spring), all of it in sight once it rests.
        const UiRect window = application_viewport_dips();
        const UiInsets safe = application_touch_shell_safe_area();
        const float room = ui_rect_height(window) - safe.top - safe.bottom;
        view->sheet_shown = true;
        touch_sheet_open(&view->sheet,
                         minimum(ui_call_phone_preview_height(view->preview_count, ui_rect_height(window)), room), 0,
                         present_us);
        if (application_reduced_motion()) touch_sheet_reduce(&view->sheet, present_us);
    }
    const bool sliding = touch_sheet_step(&view->sheet, present_us), moving = sliding || rings;
    if (view->sheet.closing && !sliding && !view->sheet.held) {
        application_call_close();
        return float_call();
    }
    if (moving) application_repaint();
    return moving;
}

bool application_call_touch_back(u64 now_us) noexcept {
    if (!view || !view->open) return false;
    if (!view->preview) {
        if (view->rise_target > 0) raise_drawer(0, kDrawerRise, now_us);
        else if (!view->floating && view->scene.phone == UiCallPhone::call) collapse_call();
        else return false;
        return true;
    }
    if (view->sheet.closing) return false;
    touch_sheet_close(&view->sheet, now_us);
    application_request_frame();
    return true;
}

bool application_call_touch_contains(float x, float y) noexcept {
    return view && view->open && scene_visible() && ui_call_scene_contains(view->scene, x, y);
}

// The preview, the raised drawer and the call page (which back collapses) are what back has to close first.
bool application_call_touch_overlay() noexcept {
    return view && view->open &&
           (view->preview || view->rise_target > 0 || (!view->floating && view->scene.phone == UiCallPhone::call));
}

bool application_call_panel_action(u32 action) noexcept {
    if (!view || !view->open || !g_app.account_ui) return dismiss_popup();
    PopupScene& popup = g_app.popup_scene;
    u32 index = 0;
    while (index < popup.item_count && popup.items[index].action != action) ++index;
    const u64 channel = view->channel_id;
    if (action >= popup_action_call_member_first) {
        const u32 at = action - popup_action_call_member_first;
        const u64 user = at < view->scene.participant_count ? view->scene.participants[at].user_id : 0;
        dismiss_popup();
        return !user || application_profile_open(user, view->scene.viewport) || true;
    }
    auto& preferences = application_voice_preferences();
    switch (static_cast<CallPanelRow>(action - popup_action_call_panel_first)) {
    case CallPanelRow::deafen:
        application_voice_toggle_deafen();
        return popup_scene_set_item_switch(&popup, index, preferences.self_deaf) || true;
    case CallPanelRow::videos:
        view->videos_only = !view->videos_only;
        application_repaint();
        return popup_scene_set_item_switch(&popup, index, view->videos_only) || true;
    case CallPanelRow::invite:
        dismiss_popup();
        return application_guild_lifecycle_open_invite(channel_guild(channel), channel) || true;
    case CallPanelRow::settings:
        dismiss_popup();
        return application_settings_open_key(utf8_literal("voice")) || true;
    case CallPanelRow::channel_settings:
        dismiss_popup();
        return application_channel_overview_open(channel) || true;
    default: return dismiss_popup();
    }
}
#endif
}
