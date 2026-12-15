#include "client_internal.hpp"
#include "maicord/core/hash.hpp"

namespace maicord {

bool gateway_user_client_configuration_validate(
    const GatewayUserClientConfiguration& configuration) noexcept {
    u8 output[kGatewayUserMaximumCommandBytes];
    const GatewayCommandWriteResult written = gateway_write_user_identify(
        GatewayUserIdentify{utf8_literal("x"), configuration.properties, configuration.since_ms,
                            configuration.status, configuration.has_since, configuration.afk},
        Slice<u8>{output, static_cast<u32>(sizeof(output))});
    SecureZeroMemory(output, sizeof(output));
    return written.ok();
}

GatewayClientResult gateway_client_start_user(GatewayClient* client, AccountProfile* profile,
                                              const GatewayUserClientConfiguration* configuration,
                                              const GatewayEndpoint* gateway_endpoint) noexcept {
    const AccountProfileMetadata metadata = profile->metadata;
    const GatewayClientResult started =
        start_client(client, &profile->credential, &metadata, configuration, gateway_endpoint);
    if (!profile->credential.data) reset_value<AccountProfile>(profile);
    return started;
}

GatewayClientResult gateway_client_stop_return_user_profile(GatewayClient* client, u32 timeout_milliseconds,
                                                            AccountProfile* returned_profile) noexcept {
    auto* initial_runtime = static_cast<GatewayClientRuntime*>(client->runtime);
    if (!client->worker.thread || !initial_runtime || !initial_runtime->user) return invalid_input_result();
    if (!thread_wait(static_cast<Thread*>(client->worker.thread), 0)) {
        gateway_mailbox_cancel(&initial_runtime->events, initial_runtime->mailbox_space);
        network_worker_request_stop(&client->worker);
    }
    const NetworkWorkerResult joined = network_worker_join(&client->worker, timeout_milliseconds);
    GatewayClientResult value = gateway_client_status(client);
    if (!joined.ok()) {
        value.error = GatewayClientError::worker;
        value.native_error = joined.native_error;
        return value;
    }
    if (client->notification_event) waitable_close(client->notification_event);
    auto* runtime = static_cast<GatewayClientRuntime*>(client->runtime);
    waitable_close(runtime->mailbox_space);
    voice_receive_stop(&runtime->voice_receive);
    // Decode threads must stop asking a freed receive path for keyframes.
    if (runtime->video_frames.bind_keyframes)
        runtime->video_frames.bind_keyframes(runtime->video_frames.context, {});
    gateway_voice_release(&runtime->voice);
    gateway_stream_session_release(&runtime->stream);
    gateway_go_live_release(&runtime->go_live);
#if defined(MAICORD_CAMERA_SEND)
    camera_send_stop(&runtime->camera_send);
#endif
    // A replaced token the worker had not sent yet is the one the profile keeps.
    gateway_adopt_replacement_credential(runtime);
    if (runtime->credential.data &&
        secure_buffer_transfer(&returned_profile->credential, &runtime->credential)) {
        returned_profile->metadata = runtime->user->metadata;
    } else {
        secure_buffer_release(&runtime->credential);
        value.error = GatewayClientError::invalid_input;
    }
    release_runtime_allocation(client);
    reset_value<GatewayClient>(client);
    value.phase =
        value.error == GatewayClientError::none ? GatewayClientPhase::stopped : GatewayClientPhase::failed;
    return value;
}

AccountRequirement gateway_client_required_action(const GatewayClient* client) noexcept {
    return static_cast<AccountRequirement>(ReadAcquire(&client->required_action));
}

GatewayClientPopResult gateway_client_pop_event_payload(GatewayClient* client, GatewayClientEvent* event,
                                                        Slice<u8> payload_output) noexcept {
    if (!client->runtime || (!payload_output.data && payload_output.count != 0))
        return GatewayClientPopResult{0, GatewayClientPopError::invalid_input};
    auto* runtime = static_cast<GatewayClientRuntime*>(client->runtime);
    const u32 before = spsc_mailbox_load_u32(&runtime->events.read_sequence);
    // Only after the head descriptor is visible: the worker sets the lease
    // (and its committed bytes) before it publishes an external record.
    const ConstSlice<u8> large =
        spsc_mailbox_head_external(runtime->events) && ReadAcquire(&runtime->large_record_lease)
            ? ConstSlice<u8>{runtime->large_record.base, runtime->large_record.committed}
            : ConstSlice<u8>{};
    const SpscMailboxResult popped = spsc_mailbox_pop(&runtime->events, event, payload_output, large);
    if (popped.ok() && popped.external) release_large_record(runtime);
    if (spsc_mailbox_load_u32(&runtime->events.read_sequence) != before)
        gateway_mailbox_signal_space(&runtime->events, runtime->mailbox_space);
    // By SpscMailboxError: none, empty, event_capacity, payload_capacity, output_too_small, corrupt.
    static_assert(static_cast<u8>(SpscMailboxError::corrupt) == 5);
    static constexpr GatewayClientPopError kErrors[] = {
        GatewayClientPopError::none,          GatewayClientPopError::empty,
        GatewayClientPopError::invalid_input, GatewayClientPopError::invalid_input,
        GatewayClientPopError::output_too_small, GatewayClientPopError::corrupt};
    return GatewayClientPopResult{popped.payload_bytes, kErrors[static_cast<u8>(popped.error)]};
}

HANDLE gateway_client_notification_handle(const GatewayClient* client) noexcept {
    return client->notification_event;
}

bool gateway_client_snapshot_user_session(const GatewayClient* client,
                                          GatewayUserSessionSnapshot* session) noexcept {
    if (!client->runtime) return false;
    const auto* runtime = static_cast<const GatewayClientRuntime*>(client->runtime);
    if (!runtime->user || runtime->user->metadata.profile_id == 0) return false;
    // Written in place: a local copy and a zeroed snapshot would each move the 2.3 KB resume state again.
    AcquireSRWLockShared(const_cast<SRWLOCK*>(&runtime->resume_lock));
    session->resume = runtime->resume;
    // The lock pairs the session with its READY; the worker advances the sequence without it.
    session->resume.sequence = static_cast<u64>(ReadAcquire64(&runtime->resume_sequence));
    session->self_user_id = runtime->resume_user_id;
    ReleaseSRWLockShared(const_cast<SRWLOCK*>(&runtime->resume_lock));
    session->profile_id = runtime->user->metadata.profile_id;
    session->has_resume = session->resume.valid;
    if (!session->has_resume) {
        reset_value(&session->resume);
        session->self_user_id = 0;
    } else if (!gateway_resume_validate(session->resume)) {
        // Every caller that reads a failed snapshot passes a zeroed one.
        reset_value(session);
        return false;
    }
    return true;
}

bool gateway_client_take_refreshed_credential(GatewayClient* client, SecureBuffer* output) noexcept {
    auto* runtime = user_runtime(client);
    // A token arrives a few times in a session. The worker sets the notification event after it stores one, so a
    // pump that reads null here has a later pump.
    if (!runtime || !output || output->data ||
        !*static_cast<u8* const volatile*>(&runtime->refreshed_credential.data))
        return false;
    AcquireSRWLockExclusive(&runtime->resume_lock);
    const bool taken = runtime->refreshed_credential.data &&
                       secure_buffer_transfer(output, &runtime->refreshed_credential);
    ReleaseSRWLockExclusive(&runtime->resume_lock);
    return taken;
}

bool gateway_client_replace_credential(GatewayClient* client, ConstSlice<u8> token) noexcept {
    // The worker takes its copy at its next IDENTIFY or RESUME; the owner takes the other the way it takes a token
    // READY refreshed (REST and the saved profile).
    auto* runtime = user_runtime(client);
    return runtime && gateway_hand_over_token(client, runtime, &runtime->replacement_credential, token);
}

bool gateway_client_subscribe_guild_members(GatewayClient* client,
                                            const GatewayGuildSubscription& subscription) noexcept {
    auto* runtime = live_user_runtime(client);
    if (!runtime) return false;
    // The largest frame (a cleanup, 50 members, 5 channels of 5 ranges, a thread) is about 2.1 KB: it always fits.
    u8 command[kGatewayUserMaximumCommandBytes];
    const GatewayCommandWriteResult written = gateway_write_guild_subscriptions_bulk(
        subscription, Slice<u8>{command, kGatewayUserMaximumCommandBytes});
    const u64 digest = hash64_bytes(kHash64Seed, command, written.bytes);
    SecureZeroMemory(command, sizeof(command));
    // A members-only frame (the users followed in a guild) is independent of the viewport frame it travels
    // beside: each is last-write-wins in its own slot, so neither can overwrite the other before it is sent.
    const bool members_only = subscription.members_present && subscription.omit_channel_ranges &&
                              subscription.omit_features && !subscription.thread_member_lists_present;
    AcquireSRWLockExclusive(&runtime->subscription_lock);
    u32& revision = members_only ? runtime->members_revision : runtime->subscription_revision;
    u64& desired_digest = members_only ? runtime->members_digest : runtime->subscription_digest;
    // The same request again is not a new subscription: its revision is sent once per session.
    if (revision != 0 && desired_digest == digest) {
        ReleaseSRWLockExclusive(&runtime->subscription_lock);
        return true;
    }
    copy_value(members_only ? &runtime->desired_members : &runtime->desired_subscription, subscription);
    desired_digest = digest;
    u32& sent = members_only ? runtime->sent_members_revision : runtime->sent_subscription_revision;
    if (++revision == 0) {
        revision = 1;
        sent = 0;
    }
    ReleaseSRWLockExclusive(&runtime->subscription_lock);
    // A concurrent already-pending post also guarantees a worker wake and the
    // desired state is last-write-wins under subscription_lock.
    return wake_worker(client, &runtime->subscription_signal);
}

bool gateway_client_request_guild_members(GatewayClient* client,
                                          const GatewayGuildMemberRequest& request) noexcept {
    auto* runtime = live_user_runtime(client);
    if (!runtime || !gateway_guild_member_request_valid(request)) return false;
    AcquireSRWLockExclusive(&runtime->subscription_lock);
    const auto prior = runtime->member_requests;
    bool admitted = gateway_member_request_admit(&runtime->member_requests, request);
    if (admitted && !wake_worker(client, &runtime->subscription_signal)) {
        runtime->member_requests = prior;
        admitted = false;
    }
    ReleaseSRWLockExclusive(&runtime->subscription_lock);
    return admitted;
}

bool gateway_client_request_channel_info(GatewayClient* client, u64 guild_id) noexcept {
    auto* runtime = live_user_runtime(client);
    if (!runtime || !guild_id) return false;
    AcquireSRWLockExclusive(&runtime->subscription_lock);
    bool admitted = gateway_channel_info_admit(&runtime->channel_info, guild_id);
    if (admitted && !wake_worker(client, &runtime->subscription_signal)) {
        --runtime->channel_info.pending_count; // The admitted guild is the last one queued.
        admitted = false;
    }
    ReleaseSRWLockExclusive(&runtime->subscription_lock);
    return admitted;
}

void gateway_client_cancel_guild_member_request(GatewayClient* client, bool query) noexcept {
    if (!client || !client->runtime) return;
    auto* runtime = static_cast<GatewayClientRuntime*>(client->runtime);
    AcquireSRWLockExclusive(&runtime->subscription_lock);
    if (query) gateway_member_request_cancel_query(&runtime->member_requests);
    else gateway_member_request_cancel_batch(&runtime->member_requests);
    ReleaseSRWLockExclusive(&runtime->subscription_lock);
}

GatewayClientSelfStatusSnapshot gateway_client_self_status_snapshot(const GatewayClient* client) noexcept {
    GatewayClientSelfStatusSnapshot result{};
    auto* runtime = user_runtime(client);
    if (!runtime) return result;
    AcquireSRWLockShared(&runtime->subscription_lock);
    const auto& owner = runtime->self_status;
    result.profile_id = owner.profile_id;
    result.self_user_id = owner.self_user_id;
    result.status = owner.desired.status;
    result.authoritative = owner.authoritative;
    result.settings_known = owner.settings_known;
    result.available = owner.self_user_id && load_phase(client) == GatewayClientPhase::ready;
    result.pending = owner.authoritative && gateway_self_status_pending(owner);
    // Matches gateway_presence_effective, which reads the same local presence.
    result.idle = runtime->local_presence.idle && runtime->local_presence.idle_since_ms;
    result.revision = owner.revision_serial * 8 + (result.authoritative ? 1 : 0) + (result.available ? 2 : 0) +
                      (result.idle ? 4 : 0);
    ReleaseSRWLockShared(&runtime->subscription_lock);
    return result;
}

bool gateway_client_self_status_observe(GatewayClient* client, u64 profile, u64 self, ConstSlice<u8> group) noexcept {
    auto* runtime = user_runtime(client);
    SelfStatusSettingsProjection projection{};
    if (!runtime || !self_status_settings_project(group, &projection)) return false;
    AcquireSRWLockExclusive(&runtime->subscription_lock);
    const bool current = runtime->self_status.profile_id == profile && runtime->self_status.self_user_id == self &&
                         self_settings_apply_locked(runtime, group, projection);
    ReleaseSRWLockExclusive(&runtime->subscription_lock);
    if (current) post_subscription_change(client, runtime);
    return current;
}

bool gateway_client_local_presence(GatewayClient* client, const GatewayLocalPresence* input,
                                   GatewayActivitySharing* output) noexcept {
    if (output) reset_value(output);
    auto* runtime = user_runtime(client);
    if (!runtime || (input && !gateway_local_presence_valid(*input))) return false;
    bool changed = false;
    AcquireSRWLockExclusive(&runtime->subscription_lock);
    auto& owner = runtime->self_status;
    if (input && !gateway_local_presence_equal(runtime->local_presence, *input)) {
        copy_value(&runtime->local_presence, *input);
        if (++owner.revision == 0) owner.revision = 1;
        changed = true;
    }
    if (output) {
        output->known = owner.authoritative && runtime->self_status_group &&
                        self_status_settings_read_show_game(
                            {runtime->self_status_group, runtime->self_status_group_bytes}, &output->share);
        if (!output->known) output->share = false;
    }
    ReleaseSRWLockExclusive(&runtime->subscription_lock);
    if (changed) post_subscription_change(client, runtime);
    return true;
}
void gateway_client_activity_changed(GatewayClient* client) noexcept {
    if (user_runtime(client))
        network_signal_post(&client->worker.loop,
                            &static_cast<GatewayClientRuntime*>(client->runtime)->subscription_signal, 1);
}

bool gateway_client_request_voice_state(GatewayClient* client,
                                        const GatewayVoiceStateUpdate& state) noexcept {
    auto* runtime = user_runtime(client);
    if (!runtime || !client->worker.thread || load_phase(client) != GatewayClientPhase::ready) return false;
    AcquireSRWLockExclusive(&runtime->voice_lock);
    if (!runtime->voice_snapshot.user_id) {
        ReleaseSRWLockExclusive(&runtime->voice_lock);
        return false;
    }
    const auto previous = runtime->desired_voice;
    const bool was_pending = runtime->voice_request_pending;
    runtime->desired_voice = state;
    runtime->voice_request_pending = true;
    const bool posted = wake_worker(client, &runtime->voice_signal);
    if (!posted) {
        runtime->desired_voice = previous;
        runtime->voice_request_pending = was_pending;
    }
    ReleaseSRWLockExclusive(&runtime->voice_lock);
    return posted;
}

namespace {
template <class Snapshot>
bool copy_snapshot(const GatewayClient* client, Snapshot GatewayClientRuntime::* snapshot, Snapshot* output) noexcept {
    auto* runtime = user_runtime(client);
    if (!runtime) return false;
    AcquireSRWLockShared(&runtime->voice_lock);
    copy_value(output, runtime->*snapshot);
    ReleaseSRWLockShared(&runtime->voice_lock);
    return true;
}
}

bool gateway_client_voice_snapshot(const GatewayClient* client,
                                   GatewayClientVoiceSnapshot* output) noexcept {
    return copy_snapshot(client, &GatewayClientRuntime::voice_snapshot, output);
}
u32 gateway_client_voice_revision(const GatewayClient* client) noexcept {
    auto* runtime = user_runtime(client);
    return runtime ? static_cast<u32>(read_acquire(&runtime->voice_revision)) : 0;
}

bool gateway_client_voice_user_audio(GatewayClient* client, u64 user_id, u32 gain_percent, bool muted) noexcept {
    auto* runtime = user_runtime(client);
    if (!runtime) return false;
    // The table and its word change under voice_lock, which the audio thread never takes. The worker copies the
    // table into the playback after this wake (apply_user_audio). A worker that starts later finds the word set.
    AcquireSRWLockExclusive(&runtime->voice_lock);
    const bool stored =
        voice_user_audio_set(runtime->desired_users, &runtime->desired_user_count, user_id, gain_percent, muted);
    if (stored) write_release(&runtime->users_pending, 1);
    ReleaseSRWLockExclusive(&runtime->voice_lock);
    if (stored && client->worker.thread) wake_worker(client, &runtime->voice_signal);
    return stored;
}

bool gateway_client_voice_audio_configure(GatewayClient* client, const VoiceAudioSettings& settings) noexcept {
    auto* runtime = user_runtime(client);
    if (!runtime || !client->worker.thread) return false;
    voice_send_configure(&runtime->voice_send, settings);
    wake_worker(client, &runtime->voice_send_signal);
    return true;
}

bool gateway_client_voice_audio_status(GatewayClient* client, VoiceAudioStatus* output) noexcept {
    auto* runtime = user_runtime(client);
    if (!runtime) return false;
    *output = voice_send_status(&runtime->voice_send);
    return true;
}

bool gateway_client_voice_video_snapshot(const GatewayClient* client,
                                         GatewayClientVoiceVideoSnapshot* output) noexcept {
    return copy_snapshot(client, &GatewayClientRuntime::voice_video_snapshot, output);
}

bool gateway_client_stream_watch(GatewayClient* client, const GatewayStreamKey& key) noexcept {
    auto* runtime = user_runtime(client);
    const bool stop = key.type == GatewayStreamType::none;
    if (!runtime || !client->worker.thread || load_phase(client) != GatewayClientPhase::ready ||
        (!stop && !gateway_stream_key_valid(key)))
        return false;
    AcquireSRWLockExclusive(&runtime->voice_lock);
    const auto& voice = runtime->voice_snapshot;
    // Watching needs the local call in the stream's channel; the worker
    // re-checks and ends the stream when the call leaves it.
    if (!voice.user_id || (!stop && (voice.phase == VoiceSetupPhase::idle || voice.channel_id != key.channel_id ||
                                     key.owner_id == voice.user_id))) {
        ReleaseSRWLockExclusive(&runtime->voice_lock);
        return false;
    }
    const auto previous = runtime->desired_stream;
    const bool was_pending = runtime->stream_request_pending;
    runtime->desired_stream = stop ? GatewayStreamKey{} : key;
    runtime->stream_request_pending = true;
    const bool posted = wake_worker(client, &runtime->voice_signal);
    if (!posted) {
        runtime->desired_stream = previous;
        runtime->stream_request_pending = was_pending;
    }
    ReleaseSRWLockExclusive(&runtime->voice_lock);
    return posted;
}

bool gateway_client_stream_snapshot(const GatewayClient* client, GatewayClientStreamSnapshot* output) noexcept {
    return copy_snapshot(client, &GatewayClientRuntime::stream_snapshot, output);
}

bool gateway_client_stream_volume(GatewayClient* client, u32 percent) noexcept {
    auto* runtime = user_runtime(client);
    if (!runtime || percent > kGatewayStreamVolumeMaximum) return false;
    AcquireSRWLockExclusive(&runtime->voice_lock);
    runtime->desired_stream_volume = percent;
    runtime->stream_volume_pending = true;
    ReleaseSRWLockExclusive(&runtime->voice_lock);
    wake_worker(client, &runtime->voice_signal);
    return true;
}

bool gateway_client_voice_video_wanted(GatewayClient* client, u64 user_id, bool wanted) noexcept {
    auto* runtime = user_runtime(client);
    if (!runtime || !client->worker.thread || !user_id) return false;
    bool ok = true;
    AcquireSRWLockExclusive(&runtime->voice_lock);
    if (gateway_stream_video_user_tagged(user_id)) {
        // The watched stream's tile: its own connection's op 15.
        const u64 owner = gateway_stream_video_owner(user_id);
        if (wanted ? runtime->stream_unwanted_owner == owner : runtime->stream_unwanted_owner != owner) {
            runtime->stream_unwanted_owner = wanted ? 0 : owner;
            runtime->stream_wants_dirty = true;
            write_release(&runtime->video_wants_pending, 1);
        }
        ReleaseSRWLockExclusive(&runtime->voice_lock);
        wake_worker(client, &runtime->voice_send_signal);
        return owner != 0;
    }
    u32 at = 0;
    while (at != runtime->video_unwanted_count && runtime->video_unwanted[at] != user_id) ++at;
    if (wanted && at != runtime->video_unwanted_count)
        runtime->video_unwanted[at] = runtime->video_unwanted[--runtime->video_unwanted_count];
    else if (!wanted && at == runtime->video_unwanted_count) {
        ok = at != kVoiceVideoUnwantedUsers;
        if (ok) runtime->video_unwanted[runtime->video_unwanted_count++] = user_id;
    }
    runtime->video_unwanted_dirty = true;
    write_release(&runtime->video_wants_pending, 1);
    ReleaseSRWLockExclusive(&runtime->voice_lock);
    if (ok) wake_worker(client, &runtime->voice_send_signal);
    return ok;
}

GatewayStateRecoveryResult gateway_client_request_fresh_state(GatewayClient* client) noexcept {
    if (!client || !client->runtime || !client->worker.thread)
        return GatewayStateRecoveryResult::unavailable;
    auto* runtime = static_cast<GatewayClientRuntime*>(client->runtime);
    AcquireSRWLockExclusive(&runtime->subscription_lock);
    auto result = gateway_state_recovery_request(&runtime->state_recovery,
                                                 load_phase(client) == GatewayClientPhase::ready);
    if (result == GatewayStateRecoveryResult::queued &&
        !wake_worker(client, &runtime->subscription_signal)) {
        gateway_state_recovery_cancel_post(&runtime->state_recovery);
        result = GatewayStateRecoveryResult::unavailable;
    }
    ReleaseSRWLockExclusive(&runtime->subscription_lock);
    return result;
}

#if defined(MAICORD_ACCOUNT_IMAGE)
bool gateway_client_connect_now(GatewayClient* client) noexcept {
    auto* runtime = user_runtime(client);
    if (!runtime || !client->worker.thread) return false;
    InterlockedExchange(&runtime->connect_now, 1);
    return wake_worker(client, &runtime->subscription_signal);
}

void gateway_client_beat_early(GatewayClient* client) noexcept {
    auto* runtime = user_runtime(client);
    if (!runtime || !client->worker.thread) return;
    InterlockedExchange(&runtime->beat_early, 1);
    wake_worker(client, &runtime->subscription_signal);
}

// The flag holds before the worker starts too: a client started without an activity begins in the background. The
// parked list goes in before the flag, so the worker that sees the flag sees the list.
void gateway_client_set_background(GatewayClient* client, bool background, const GatewayParkedList& parked) noexcept {
    auto* runtime = user_runtime(client);
    if (!runtime || runtime->background == (background ? 1 : 0)) return;
    if (background) {
        AcquireSRWLockExclusive(&runtime->subscription_lock);
        copy_value(&runtime->parked, parked);
        ReleaseSRWLockExclusive(&runtime->subscription_lock);
    }
    InterlockedExchange(&runtime->background, background ? 1 : 0);
    if (client->worker.thread) wake_worker(client, &runtime->subscription_signal);
}

void gateway_client_park(GatewayClient* client) noexcept {
    if (auto* runtime = user_runtime(client)) write_release(&runtime->park, 1);
}
#endif

void gateway_client_set_video_frames(GatewayClient* client, const GatewayVideoFrames& frames) noexcept {
    auto* runtime = user_runtime(client);
    if (!runtime || !client->worker.thread) return;
    AcquireSRWLockExclusive(&runtime->voice_lock);
    runtime->video_frames = frames;
    runtime->video_frames_dirty = true;
    write_release(&runtime->video_wants_pending, 1);
    ReleaseSRWLockExclusive(&runtime->voice_lock);
    wake_worker(client, &runtime->voice_send_signal);
}

// Only the owner thread writes the sink and the backend (the two setters), so its own reads need no lock.
bool gateway_client_has_video_frames(const GatewayClient* client, const void* context) noexcept {
    return client && client->runtime &&
           static_cast<GatewayClientRuntime*>(client->runtime)->video_frames.context == context;
}

bool gateway_client_go_live(GatewayClient* client, const GoLiveCommand& command) noexcept {
    auto* runtime = user_runtime(client);
    if (!runtime || !client->worker.thread || load_phase(client) != GatewayClientPhase::ready) return false;
    AcquireSRWLockExclusive(&runtime->voice_lock);
    const auto& voice = runtime->voice_snapshot;
    // Streaming needs the local call in the stream's channel; the worker re-checks.
    const bool allowed = command.kind != GoLiveCommandKind::start ||
                         (voice.phase != VoiceSetupPhase::idle && voice.channel_id == command.channel_id);
    const bool queued = allowed && runtime->go_live_command_count != kGatewayGoLiveCommands;
    if (queued) runtime->go_live_commands[runtime->go_live_command_count++] = command;
    ReleaseSRWLockExclusive(&runtime->voice_lock);
    if (queued) wake_worker(client, &runtime->voice_signal);
    return queued;
}

bool gateway_client_go_live_snapshot(const GatewayClient* client, GoLiveSnapshot* output) noexcept {
    return copy_snapshot(client, &GatewayClientRuntime::go_live_snapshot, output);
}

bool gateway_client_set_go_live_backend(GatewayClient* client, void* context) noexcept {
    auto* runtime = user_runtime(client);
    if (!runtime || !client->worker.thread) return false;
    AcquireSRWLockExclusive(&runtime->voice_lock);
    runtime->go_live_backend = context;
    runtime->go_live_backend_dirty = true;
    ReleaseSRWLockExclusive(&runtime->voice_lock);
    wake_worker(client, &runtime->voice_signal);
    return true;
}

bool gateway_client_has_go_live_backend(const GatewayClient* client) noexcept {
    return client && client->runtime && static_cast<GatewayClientRuntime*>(client->runtime)->go_live_backend;
}

#if defined(MAICORD_CAMERA_SEND)
bool gateway_client_set_camera(GatewayClient* client, const CameraProducer* producer, void* context) noexcept {
    auto* runtime = user_runtime(client);
    if (!runtime || !client->worker.thread) return false;
    AcquireSRWLockExclusive(&runtime->voice_lock);
    runtime->camera_backend = producer;
    runtime->camera_backend_context = context;
    runtime->camera_backend_dirty = true;
    ReleaseSRWLockExclusive(&runtime->voice_lock);
    wake_worker(client, &runtime->voice_signal);
    return true;
}

bool gateway_client_has_camera(const GatewayClient* client) noexcept {
    return client && client->runtime && static_cast<GatewayClientRuntime*>(client->runtime)->camera_backend;
}
#endif

bool gateway_client_attach_soundboard(GatewayClient* client, SoundboardMixer* mixer) noexcept {
    auto* runtime = user_runtime(client);
    if (!runtime || !client->worker.thread) return false;
    auto& playback = runtime->voice_receive.playback;
    if (voice_playback_effects(&playback) != mixer) voice_playback_set_effects(&playback, mixer);
    // One pointer that only the worker writes: the UI thread reads it with no lock, so the audio thread never waits
    // behind this read. The lock gave no newer value: the worker can change the pointer after the release.
    return *static_cast<VoicePlaybackStream* const volatile*>(&playback.streams) != nullptr;
}

}
