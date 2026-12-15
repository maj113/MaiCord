#include "account_module_internal.hpp"
#include "maicord/app/guild/account_guild_community.hpp"
#include "maicord/core/time.hpp"
#include "maicord/app/chat/threads/account_thread_actions.hpp"
#include "maicord/app/chat/polls/account_message_poll.hpp"
#include "maicord/app/guild/account_guild_invite.hpp"
#include "maicord/app/settings/account_settings_rest.hpp"
#include "maicord/app/gateway/stream_control.hpp"
#include "maicord/protocol/media/attachment_refresh.hpp"
#include "maicord/app/guild/account_guild_assets.hpp"
#include "maicord/app/account/account_logout.hpp"
#include "maicord/app/account/account_profile_edit.hpp"
#include "maicord/core/virtual_memory.hpp"
#include "maicord/protocol/messages/typing.hpp"
#include "../shell/owner.hpp"

namespace maicord {

RestClientSubmitResult account_module_reaction_users(void* instance, u64 channel_id, u64 message_id,
                                                     u64 emoji_id, Utf8View emoji_name,
                                                     MessageReactionType type,
                                                     u64 after_user_id, u32 limit,
                                                     u64 request_id) noexcept {
    RestClient* rest = module_rest(instance);
    if (!rest || channel_id == 0 || message_id == 0 || request_id == 0) return kInvalidSubmit;
    u8 target[kReactionUsersMaximumTargetBytes];
    const auto written = write_reaction_users_target(channel_id, message_id, emoji_id, emoji_name, type,
                                                     after_user_id, limit, {target, sizeof(target)});
    return submit_channel_target(rest, written.ok(), target, written.bytes, kReactionUsersRouteId, channel_id,
                                 RestMethod::get, request_id);
}

RestClientSubmitResult account_module_message_typing(void* instance, u64 channel_id,
                                                     u64 request_id) noexcept {
    RestClient* rest = module_rest(instance);
    if (!rest || channel_id == 0 || request_id == 0) return kInvalidSubmit;
    u8 target[kMessageTypingMaximumTargetBytes];
    const auto written = write_message_typing_target(channel_id, {target, sizeof(target)});
    return submit_channel_target(rest, written.ok(), target, written.bytes, kMessageTypingRouteId, channel_id,
                                 RestMethod::post, request_id);
}

bool account_module_guild_members_request(void* instance,
                                          const GatewayGuildMemberRequest* request) noexcept {
    auto* gateway = module_gateway(instance);
    if (!gateway) return false;
    if (!request) {
        gateway_client_cancel_guild_member_request(gateway, false);
        return true;
    }
    return gateway_client_request_guild_members(gateway, *request);
}
void account_module_guild_members_query_cancel(void* instance) noexcept {
    gateway_client_cancel_guild_member_request(module_gateway(instance), true);
}
bool account_module_channel_info(void* instance, u64 guild_id) noexcept {
    return gateway_client_request_channel_info(module_gateway(instance), guild_id);
}
void account_module_client_focus(void* instance, bool focused) noexcept {
    if (client_session_metadata_set_focus(&static_cast<AccountModuleRuntime*>(instance)->client_metadata, focused))
        gateway_client_activity_changed(module_gateway(instance));
}
#if defined(__ANDROID__)
void account_module_gateway_wake(void* instance) noexcept {
    gateway_client_beat_early(module_gateway(instance));
}
#endif
void account_module_media_release_videos(void* instance) noexcept {
    account_media_worker_release_videos(&static_cast<AccountModuleRuntime*>(instance)->media);
}
void account_module_media_vp8_cpu(void* instance, bool on_cpu) noexcept {
    account_media_worker_set_vp8_cpu(&static_cast<AccountModuleRuntime*>(instance)->media, on_cpu);
}

RestClientSubmitResult account_module_account_settings(void* instance, const AccountSettingsRequest* request,
                                                            u64 request_id) noexcept {
    if (!request_id) return {RestClientSubmitError::invalid_input};
    // Settings share the PRIMARY lane with the self-status settings writer;
    // a cancel without a request tries both lanes.
    if (!request) {
        const auto primary = rest_client_cancel_result(module_rest(instance), request_id);
        return primary.error == RestClientSubmitError::none
                   ? primary
                   : rest_client_cancel_result(module_rest(instance, true), request_id);
    }
    return account_settings_submit(module_rest(instance, !account_settings_primary(request->operation)), *request,
                                   request_id);
}
bool account_module_credential_replace(void* instance, const u8* token, u32 bytes) noexcept {
    return user_account_coordinator_replace_credential(&static_cast<AccountModuleRuntime*>(instance)->coordinator,
                                                       {token, bytes});
}
namespace account_module_detail {
// Thread, forum and poll requests act as the signed-in user of this profile; forum posts and polls also
// need a published identity.
bool admit_thread_action(AccountModuleRuntime& runtime, const ThreadActionRequest& request) noexcept {
    const auto identity = gateway_client_self_status_snapshot(&runtime.coordinator.gateway);
    return identity.self_user_id && request.self_user_id == identity.self_user_id &&
           identity.profile_id == runtime.coordinator.metadata.profile_id;
}
bool admit_thread_creation(AccountModuleRuntime& runtime, const ThreadCreationRequest&) noexcept {
    const auto identity = gateway_client_self_status_snapshot(&runtime.coordinator.gateway);
    return identity.self_user_id && identity.profile_id == runtime.coordinator.metadata.profile_id;
}
}

RestClientSubmitResult account_module_poll_create(void* instance, u64 channel_id, u64 nonce,
                                                  const PollCreate* poll, u64 request_id) noexcept {
    auto* rest = request_lane(instance, request_id);
    if (!rest) return kInvalidSubmit;
    return poll ? account_poll_create_submit(rest, channel_id, nonce, poll, request_id)
                : rest_client_cancel_result(rest, request_id);
}
bool account_module_local_presence(void* instance, const GatewayLocalPresence* input,
                                   GatewayActivitySharing* output) noexcept {
    return gateway_client_local_presence(&static_cast<AccountModuleRuntime*>(instance)->coordinator.gateway, input,
                                         output);
}
RestClientSubmitResult account_module_guild_assets(void* instance, const GuildAssetRequest* request,
                                                   u64 request_id) noexcept {
    // The image probe needs no lane or request id.
    if (request && request->operation == GuildAssetOperation::image_probe)
        return {account_guild_assets_probe(request) ? RestClientSubmitError::none
                                                    : RestClientSubmitError::invalid_input};
    return module_lane<account_guild_assets_submit>(instance, request, request_id);
}
bool account_module_profile_image(void*, ProfileImageRequest* request) noexcept {
    return account_profile_image(request);
}

namespace {

void bind_video_keyframes(void* context, VideoKeyframeRequester requester) noexcept {
    video_stream_decoders_set_requester(static_cast<VideoStreamDecoders*>(context), requester);
}
// Installs the decoders into the gateway runtime that currently exists (a new
// session allocates a new runtime that starts without a sink).
void ensure_video_frames(AccountModuleRuntime* runtime, GatewayClient* gateway) noexcept {
    if (!gateway) return;
    if (!gateway_client_has_go_live_backend(gateway))
        gateway_client_set_go_live_backend(gateway, &runtime->go_live);
#if defined(MAICORD_CAMERA_SEND)
    if (!gateway_client_has_camera(gateway))
        gateway_client_set_camera(gateway, &kCameraDevicesProducer, &runtime->camera);
#endif
    if (gateway_client_has_video_frames(gateway, &runtime->video)) return;
    gateway_client_set_video_frames(
        gateway, {video_stream_decoders_sink(&runtime->video), &runtime->video, bind_video_keyframes});
}

}

bool account_module_voice_request(void* instance, const GatewayVoiceStateUpdate* state) noexcept {
    auto* gateway = module_gateway(instance);
    return gateway && state && gateway_client_request_voice_state(gateway, *state);
}
bool account_module_voice_snapshot(void* instance, GatewayClientVoiceSnapshot* output) noexcept {
    auto* runtime = static_cast<AccountModuleRuntime*>(instance);
    auto* gateway = user_account_coordinator_gateway(&runtime->coordinator);
    ensure_video_frames(runtime, gateway);
    return gateway && gateway_client_voice_snapshot(gateway, output);
}
u32 account_module_voice_revision(void* instance) noexcept {
    auto* runtime = static_cast<AccountModuleRuntime*>(instance);
    auto* gateway = user_account_coordinator_gateway(&runtime->coordinator);
    ensure_video_frames(runtime, gateway);
    return gateway ? gateway_client_voice_revision(gateway) : 0;
}
bool account_module_voice_video_snapshot(void* instance, GatewayClientVoiceVideoSnapshot* output) noexcept {
    auto* runtime = static_cast<AccountModuleRuntime*>(instance);
    auto* gateway = user_account_coordinator_gateway(&runtime->coordinator);
    ensure_video_frames(runtime, gateway);
    return gateway && gateway_client_voice_video_snapshot(gateway, output);
}
bool account_module_voice_video_device(void* instance, GpuDevice* device) noexcept {
    auto* runtime = static_cast<AccountModuleRuntime*>(instance);
    video_stream_decoders_set_device(&runtime->video, device);
    go_live_devices_set_device(&runtime->go_live, device);
#if defined(MAICORD_CAMERA_SEND)
    camera_devices_set_device(&runtime->camera, device);
#endif
    ensure_video_frames(runtime, user_account_coordinator_gateway(&runtime->coordinator));
    return true;
}
bool account_module_voice_video_frame(void* instance, u32 ssrc, VideoStreamFrame* output) noexcept {
    auto* runtime = static_cast<AccountModuleRuntime*>(instance);
    if (!output) return false;
    ensure_video_frames(runtime, user_account_coordinator_gateway(&runtime->coordinator));
    return video_stream_decoders_frame(&runtime->video, ssrc, output);
}
HANDLE account_module_voice_video_notification(void* instance) noexcept {
    return static_cast<AccountModuleRuntime*>(instance)->video.frame_event;
}
bool account_module_stream_watch(void* instance, const GatewayStreamKey* key) noexcept {
    auto* runtime = static_cast<AccountModuleRuntime*>(instance);
    auto* gateway = user_account_coordinator_gateway(&runtime->coordinator);
    if (!gateway) return false;
    // Stream video goes to the same decoders as call video.
    ensure_video_frames(runtime, gateway);
    return gateway_client_stream_watch(gateway, key ? *key : GatewayStreamKey{});
}
bool account_module_go_live(void* instance, const GoLiveCommand* command) noexcept {
    auto* runtime = static_cast<AccountModuleRuntime*>(instance);
    auto* gateway = user_account_coordinator_gateway(&runtime->coordinator);
    if (!gateway || !command) return false;
    ensure_video_frames(runtime, gateway);
    return gateway_client_go_live(gateway, *command);
}
bool account_module_go_live_snapshot(void* instance, GoLiveSnapshot* output) noexcept {
    auto* runtime = static_cast<AccountModuleRuntime*>(instance);
    auto* gateway = user_account_coordinator_gateway(&runtime->coordinator);
    ensure_video_frames(runtime, gateway);
    return gateway && gateway_client_go_live_snapshot(gateway, output);
}
// The self-preview: the encoder's newest NV12 picture, as a remote stream's.
bool account_module_go_live_preview(void* instance, VideoStreamFrame* output) noexcept {
    auto* runtime = static_cast<AccountModuleRuntime*>(instance);
    if (!output) return false;
    GpuVideoFrame frame{};
    u32 sequence = 0;
    if (!go_live_producer_preview(&runtime->go_live, &frame, &sequence)) return false;
    reset_value(output);
    output->gpu = frame;
    output->sequence = sequence;
    output->display_width = static_cast<u16>(frame.width);
    output->display_height = static_cast<u16>(frame.height);
    return true;
}
#if defined(MAICORD_CAMERA_SEND)
// The UI's thread: the camera's on/off/flip, its state and its self-view (as the Go Live self-preview).
bool account_module_camera(void* instance, AccountCamera command) noexcept {
    auto* runtime = static_cast<AccountModuleRuntime*>(instance);
    ensure_video_frames(runtime, user_account_coordinator_gateway(&runtime->coordinator));
    switch (command) {
    case AccountCamera::off:
        camera_devices_stop(&runtime->camera);
        return true;
    case AccountCamera::flip: return camera_devices_switch(&runtime->camera);
    default:
        return camera_devices_start(&runtime->camera,
                                    command == AccountCamera::back ? CameraFacing::back : CameraFacing::front);
    }
}
u8 account_module_camera_state(void* instance) noexcept {
    auto* runtime = static_cast<AccountModuleRuntime*>(instance);
    return static_cast<u8>((camera_devices_available(&runtime->camera) ? kAccountCameraAvailable : 0) |
                           (camera_devices_on(&runtime->camera) ? kAccountCameraOn : 0));
}
bool account_module_camera_preview(void* instance, VideoStreamFrame* output) noexcept {
    auto* runtime = static_cast<AccountModuleRuntime*>(instance);
    GpuVideoFrame frame{};
    u32 sequence = 0;
    if (!output || !camera_devices_preview(&runtime->camera, &frame, &sequence)) return false;
    reset_value(output);
    output->gpu = frame;
    output->sequence = sequence;
    const bool turned = frame.rotation & 1;
    output->display_width = static_cast<u16>(turned ? frame.height : frame.width);
    output->display_height = static_cast<u16>(turned ? frame.width : frame.height);
    return true;
}
AccountCameraZoom account_module_camera_zoom(void* instance, float ratio) noexcept {
    const CameraZoom zoom = camera_devices_zoom(&static_cast<AccountModuleRuntime*>(instance)->camera, ratio);
    return {zoom.min, zoom.max, zoom.ratio};
}
#endif

RestClientSubmitResult account_module_stream_preview(void* instance, const GatewayStreamKey* key,
                                                     u64 request_id) noexcept {
    auto* runtime = static_cast<AccountModuleRuntime*>(instance);
    if (!request_id || (key && !gateway_stream_key_valid(*key)))
        return {RestClientSubmitError::invalid_input};
    auto* rest = user_account_coordinator_rest(&runtime->coordinator, true);
    if (!rest) return {RestClientSubmitError::invalid_input};
    if (!key) return rest_client_cancel_result(rest, request_id);
    // version busts intermediate caches, as the official client's Date.now().
    u8 target[kGatewayStreamPreviewMaximumTargetBytes];
    const u32 bytes = gateway_stream_preview_target(*key, clock_unix_milliseconds(), {target, sizeof(target)});
    if (!bytes) return {RestClientSubmitError::invalid_input};
    return rest_client_submit(
        rest, {target, bytes}, {},
        {kGatewayStreamPreviewRouteId, 0, RestMethod::get, RestMajorParameter::none},
        request_id, false);
}
namespace account_module_detail {
// The Gateway session id rides a lurking join and an invite accept, as in the official client.
bool joins_guild(const GuildCommunityRequest& request) noexcept {
    return request.operation == GuildCommunityOperation::guild_join;
}
bool accepts_invite(const GuildInviteRequest& request) noexcept {
    return request.operation == GuildInviteOperation::accept;
}
bool admit_invite(AccountModuleRuntime&, const GuildInviteRequest& request) noexcept {
    return guild_invite_request_valid(request);
}
}

bool account_module_voice_audio_configure(void* instance, const VoiceAudioSettings* settings) noexcept {
    auto* runtime = static_cast<AccountModuleRuntime*>(instance);
    auto* gateway = user_account_coordinator_gateway(&runtime->coordinator);
    if (settings) {
        account_soundboard_output(&runtime->soundboard, *settings);
        account_voice_message_configure(&runtime->voice_message, *settings);
    }
    return gateway && settings && gateway_client_voice_audio_configure(gateway, *settings);
}
RestClientSubmitResult account_module_soundboard(void* instance, const SoundboardRequest* request,
                                                 u64 request_id) noexcept {
    // The sound probe needs no lane or request id.
    if (request && request->operation == SoundboardOperation::probe)
        return {account_soundboard_probe(request) ? RestClientSubmitError::none
                                                  : RestClientSubmitError::invalid_input};
    return module_lane<account_soundboard_submit>(instance, request, request_id);
}
bool account_module_soundboard_audio(void* instance, const SoundboardAudioCommand* command) noexcept {
    auto* runtime = static_cast<AccountModuleRuntime*>(instance);
    return account_soundboard_command(&runtime->soundboard, user_account_coordinator_gateway(&runtime->coordinator),
                                      command, clock_monotonic_milliseconds());
}
bool account_module_voice_message(void* instance, const VoiceMessageCommand* command,
                                  VoiceMessageStatus* status) noexcept {
    return account_voice_message_command(&static_cast<AccountModuleRuntime*>(instance)->voice_message, command,
                                         status);
}

CaptchaBridgeStatus account_module_action_captcha(void* instance, const AccountActionCaptchaRequest* request) noexcept {
    auto* runtime = static_cast<AccountModuleRuntime*>(instance);
    return account_action_captcha(&runtime->action_captcha, user_account_coordinator_rest(&runtime->coordinator),
                                  user_account_coordinator_rest(&runtime->coordinator, true), *request);
}

AccountMediaRequestResult account_module_collection_title(void* instance, const AccountMediaCollectionTitleRequest* request, MediaTrackTitle* title) noexcept {
    auto* runtime = static_cast<AccountModuleRuntime*>(instance);
    return account_media_worker_collection_title(&runtime->media, *request, title);
}
AccountMediaRequestResult
account_module_catalog_preview_request(void* instance, const AccountMediaCatalogPreviewRequest* request, u64 now_ms,
                                       u64 now_seconds) noexcept {
    auto* runtime = static_cast<AccountModuleRuntime*>(instance);
    return account_media_worker_request_catalog_preview(&runtime->media, *request, now_ms, now_seconds);
}
AccountMediaRequestResult account_module_media_local_preview(void* instance,
                                                             AccountLocalPreviewOperation operation,
                                                             const AccountMediaLocalPreviewRequest* request,
                                                             u64 now_ms, u64 now_seconds) noexcept {
    auto* runtime = static_cast<AccountModuleRuntime*>(instance);
    if (operation == AccountLocalPreviewOperation::presented)
        return account_media_worker_local_previews_presented(&runtime->media);
    if (operation == AccountLocalPreviewOperation::uploaded)
        return account_media_worker_local_preview_uploaded(&runtime->media, *request);
    return operation == AccountLocalPreviewOperation::request
               ? account_media_worker_request_local_preview(&runtime->media, *request, now_ms, now_seconds)
               : account_media_worker_retire_local_preview(&runtime->media, *request);
}

RestClientSubmitResult account_module_media_url_refresh(void* instance, Utf8View source,
                                                        u64 request_id) noexcept {
    RestClient* rest = module_rest(instance);
    u8* const body = g_request_body;
    const u32 bytes = attachment_refresh_body(source, {body, kCdnMaximumTargetBytes * 2});
    if (!rest || request_id == 0 || bytes == 0) return {RestClientSubmitError::invalid_input};
    return rest_client_submit(
        rest, {reinterpret_cast<const u8*>(kAttachmentRefreshTarget.data), kAttachmentRefreshTarget.bytes},
        {body, bytes},
        kAttachmentRefreshRoute,
        request_id,
        true);
}

RestClientTakeResult account_module_rest_take(void* instance, RestClientResponse* response,
                                              Slice<u8> body_output) noexcept {
    RestClientTakeResult invalid{};
    invalid.error = RestClientTakeError::invalid_input;
    auto* runtime = static_cast<AccountModuleRuntime*>(instance);
    if (runtime->logout_request_id)
        return module_rest(instance) ? rest_client_take_response(&runtime->coordinator.details, response, body_output)
                                     : invalid;
    // The startup history page may complete before READY.
    return user_account_coordinator_take(&runtime->coordinator, response, body_output);
}

AccountLogoutResult account_module_logout(void* instance, AccountLogoutOperation operation, u64 request_id,
                                          AccountLogoutResponse* response) noexcept {
    auto* runtime = static_cast<AccountModuleRuntime*>(instance);
    if (!request_id) return {RestClientSubmitError::invalid_input, false, false};
    if (operation == AccountLogoutOperation::begin) {
        if ((runtime->logout_request_id && runtime->logout_request_id != request_id) ||
            runtime->logout_submitted)
            return {RestClientSubmitError::busy, false, false};
        runtime->logout_request_id = request_id;
    } else if (runtime->logout_request_id != request_id) {
        return {RestClientSubmitError::invalid_input, false, false};
    }
    // A 401 can fail the coordinator before the UI reads this response. The
    // PRIMARY worker stays alive until module_stop joins it.
    const auto result = account_logout(&runtime->coordinator.rest, operation, request_id, response);
    if (operation == AccountLogoutOperation::begin &&
        result.submit_error == RestClientSubmitError::none)
        runtime->logout_submitted = true;
    if (result.consumed) {
        runtime->logout_request_id = 0;
        runtime->logout_submitted = false;
    }
    return result;
}

AccountMediaRequestResult account_module_media_request(void* instance, MediaAssetKey key,
                                                       u64 monotonic_now_ms, u64 unix_now_seconds) noexcept {
    return account_media_worker_request_static_asset(&static_cast<AccountModuleRuntime*>(instance)->media, key,
                                                     monotonic_now_ms, unix_now_seconds);
}

AccountMediaRequestResult
account_module_media_guild_icon_request(void* instance, const AccountMediaGuildIconRequest* request,
                                        u64 monotonic_now_ms, u64 unix_now_seconds) noexcept {
    auto* runtime = static_cast<AccountModuleRuntime*>(instance);
    return account_media_worker_request_guild_icon(&runtime->media, *request, monotonic_now_ms,
                                                   unix_now_seconds);
}

AccountMediaRequestResult
account_module_media_attachment_request(void* instance, const AccountMediaAttachmentRequest* request,
                                        u64 monotonic_now_ms, u64 unix_now_seconds) noexcept {
    auto* runtime = static_cast<AccountModuleRuntime*>(instance);
    return account_media_worker_request_attachment(&runtime->media, *request, monotonic_now_ms,
                                                   unix_now_seconds);
}

AccountMediaRequestResult account_module_media_advance(void* instance, MediaAssetKey key,
                                                       u16 cache_generation, u32 frame_index,
                                                       u64 unix_now_seconds) noexcept {
    return account_media_worker_advance_animation(&static_cast<AccountModuleRuntime*>(instance)->media, key,
                                                  cache_generation, frame_index, unix_now_seconds);
}

bool account_module_media_take(void* instance, AccountMediaFrame* frame) noexcept {
    return account_media_worker_take_frame(&static_cast<AccountModuleRuntime*>(instance)->media, frame);
}

AccountVideoResult account_module_video_select(void* instance,
                                               const AccountVideoSelection* selection) noexcept {
    auto* runtime = static_cast<AccountModuleRuntime*>(instance);
    return selection ? account_media_worker_video_select(&runtime->media, *selection)
                     : AccountVideoResult{AccountVideoError::invalid_input};
}
AccountVideoResult account_module_video_control(void* instance,
                                                const AccountVideoControl* command) noexcept {
    auto* runtime = static_cast<AccountModuleRuntime*>(instance);
    return command ? account_media_worker_video_control(&runtime->media, *command)
                   : AccountVideoResult{AccountVideoError::invalid_input};
}
AccountVideoPlaybackStatus account_module_video_status(void* instance) noexcept {
    return account_media_worker_video_status(&static_cast<AccountModuleRuntime*>(instance)->media);
}
bool account_module_video_take(void* instance, AccountVideoFrame* frame) noexcept {
    return account_media_worker_video_take(&static_cast<AccountModuleRuntime*>(instance)->media, frame);
}
bool account_module_video_acknowledge(void* instance, const AccountVideoFrame* frame) noexcept {
    auto* runtime = static_cast<AccountModuleRuntime*>(instance);
    return frame && account_media_worker_video_acknowledge(&runtime->media, *frame);
}
AccountModuleStatus account_module_stop(void** instance, u32 timeout_ms) noexcept {
    auto* runtime = static_cast<AccountModuleRuntime*>(*instance);
    if (runtime->download) {
        if (!https_file_download_release(&runtime->download->transfer, timeout_ms))
            return stop_failure(runtime, AccountModuleError::download);
        pages_release(runtime->download);
        runtime->download = nullptr;
    }
    if (!https_file_upload_release(&runtime->upload, timeout_ms))
        return stop_failure(runtime, AccountModuleError::upload);
    runtime->upload_id = 0;
    account_voice_message_release(&runtime->voice_message);
    if (!account_soundboard_stop(&runtime->soundboard, user_account_coordinator_gateway(&runtime->coordinator),
                                 timeout_ms))
        return stop_failure(runtime, AccountModuleError::media);
    if (!account_media_worker_stop(&runtime->media, timeout_ms))
        return stop_failure(runtime, AccountModuleError::media);
    account_action_captcha_release(&runtime->action_captcha, user_account_coordinator_rest(&runtime->coordinator),
                                   user_account_coordinator_rest(&runtime->coordinator, true));
    const bool rejected =
        runtime->coordinator.state.error == UserAccountCoordinatorError::authentication_rejected;
    // A refreshed token not saved yet gets one more try before its Gateway goes.
    persist_refreshed_credential(runtime, true);
    secure_buffer_release(&runtime->refreshed_credential);
    GatewayUserSessionSnapshot snapshot{};
    const UserAccountCoordinatorResult stopped =
        user_account_coordinator_stop(&runtime->coordinator, timeout_ms, &snapshot);
    bool final_session_saved = true;
    if (!rejected) final_session_saved = save_snapshot(runtime, snapshot, true);
    AccountModuleStatus status = build_status(runtime);
    if (!stopped.ok() || stopped.phase != UserAccountCoordinatorPhase::stopped) {
        // The gateway may still deliver frames: keep the decoders alive.
        status.error = AccountModuleError::coordinator;
        status.failed = true;
        return status;
    }
    status.profile_id = snapshot.profile_id;
    status.error = final_session_saved ? AccountModuleError::none : AccountModuleError::session_store;
    go_live_devices_release(&runtime->go_live);
#if defined(MAICORD_CAMERA_SEND)
    camera_devices_release(&runtime->camera);
#endif
    video_stream_decoders_release(&runtime->video);
    app_detail::owner_wipe_written(runtime, sizeof(*runtime));
    pages_release(runtime);
    *instance = nullptr;
    return status;
}

}
