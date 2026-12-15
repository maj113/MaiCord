#include "client_internal.hpp"
#include "maicord/core/hash.hpp"
#include "maicord/protocol/voice/channel_info.hpp"

namespace maicord {
namespace {

// Takes one send from the outbound rate limit; otherwise records when the next one is allowed.
bool acquire_send(GatewayClientRuntime* runtime, u64 now_ms) noexcept {
    const auto rate = gateway_rate_limit_acquire(&runtime->outbound.limiter, now_ms);
    if (!rate.acquired) runtime->rate_deadline_ms = rate.next_allowed_ms;
    return rate.acquired;
}

u64 mix_ranges(u64 hash, const GatewayMemberSubscriptionRange* ranges, u32 count) noexcept {
    for (u32 i = 0; i < count; ++i) hash = hash64_mix(hash64_mix(hash, ranges[i].first), ranges[i].last);
    return hash;
}

u64 ranges_digest(const GatewayGuildSubscription& subscription) noexcept {
    u64 hash = mix_ranges(hash64_mix(kHash64Seed, subscription.channel_id), subscription.ranges,
                          subscription.range_count);
    for (u32 c = 0; c < subscription.channel_count; ++c)
        hash = mix_ranges(hash64_mix(hash, subscription.channels[c].channel_id), subscription.channels[c].ranges,
                          subscription.channels[c].range_count);
    return hash;
}

GatewayClientRuntime::SentGuildSubscription* find_sent_guild(GatewayClientRuntime* runtime, u64 guild_id) noexcept {
    for (u32 i = 0; i < runtime->sent_guild_count; ++i)
        if (runtime->sent_guilds[i].guild_id == guild_id) return &runtime->sent_guilds[i];
    return nullptr;
}

// As the desktop client's subscription store: a guild's typing, activities and threads go once a session, its
// member list ranges again only when they changed, and thread member lists only to set or clear one. Returns the
// guild's sent record (null before its first frame) and the frame's ranges digest (zero without ranges); false when
// the server already holds everything the frame says.
bool shape_guild_subscription(GatewayClientRuntime* runtime, GatewayGuildSubscription* frame,
                              GatewayClientRuntime::SentGuildSubscription** sent, u64* ranges) noexcept {
    *sent = find_sent_guild(runtime, frame->guild_id);
    if (*sent) frame->omit_features = true;
    *ranges = frame->omit_channel_ranges ? 0 : ranges_digest(*frame);
    if (*sent && *ranges && (*sent)->ranges_digest == *ranges) {
        frame->omit_channel_ranges = true;
        frame->channel_id = 0;
        frame->range_count = frame->channel_count = 0;
    }
    if (frame->thread_member_lists_present && !frame->thread_id && !frame->clear_thread_guild_id &&
        runtime->thread_subscription_owner.sent_guild_id != frame->guild_id)
        frame->thread_member_lists_present = false;
    return !frame->omit_features || !frame->omit_channel_ranges || frame->members_present ||
           frame->thread_member_lists_present;
}

#if defined(MAICORD_ACCOUNT_IMAGE)
// A frame went to `guild_id`: the server may hold subscriptions of it until a background frame empties it.
void hold_guild(GatewayClientRuntime* runtime, u64 guild_id) noexcept {
    for (u32 i = 0; i < runtime->held_guild_count; ++i)
        if (runtime->held_guilds[i] == guild_id) return;
    if (runtime->held_guild_count < sizeof(runtime->held_guilds) / sizeof(runtime->held_guilds[0]))
        runtime->held_guilds[runtime->held_guild_count++] = guild_id;
}
#endif

void note_guild_subscription(GatewayClientRuntime* runtime, GatewayClientRuntime::SentGuildSubscription* sent,
                             u64 guild_id, u64 ranges) noexcept {
#if defined(MAICORD_ACCOUNT_IMAGE)
    hold_guild(runtime, guild_id);
#endif
    if (!sent && runtime->sent_guild_count < 16) {
        sent = &runtime->sent_guilds[runtime->sent_guild_count++];
        reset_value(sent);
    }
    if (!sent) return;
    sent->guild_id = guild_id;
    if (ranges) sent->ranges_digest = ranges;
}
#if defined(MAICORD_ACCOUNT_IMAGE)
// The first frame with member list ranges for a guild of the image's session (inherited_session) withdraws them
// instead: an empty channels map, which replaces the guild's channels as discord.py-self's clear does, with the frame's
// features and nothing else. The server then holds no range, so the desired frame that follows gets its SYNC. True when
// *frame became that withdrawal; the guild is noted as withdrawn (once a session) and *ranges is its digest.
bool withdraw_inherited_channels(GatewayClientRuntime* runtime, GatewayGuildSubscription* frame, u64* ranges) noexcept {
    if (!runtime->inherited_session || frame->omit_channel_ranges || !frame->channel_id) return false;
    for (u32 i = 0; i < runtime->withdrawn_guild_count; ++i)
        if (runtime->withdrawn_guilds[i] == frame->guild_id) return false;
    if (runtime->withdrawn_guild_count < sizeof(runtime->withdrawn_guilds) / sizeof(runtime->withdrawn_guilds[0]))
        runtime->withdrawn_guilds[runtime->withdrawn_guild_count++] = frame->guild_id;
    frame->channel_id = 0;
    frame->range_count = frame->channel_count = 0;
    frame->members_present = frame->thread_member_lists_present = false;
    frame->clear_thread_guild_id = 0;
    *ranges = ranges_digest(*frame);
    return true;
}

// The held guilds are empty: the server holds no subscription of this session, so the desired frames go again (with
// the guild's features first) once the app is in front.
void forget_background_guilds(GatewayClientRuntime* runtime) noexcept {
    runtime->background_cleared = true;
    runtime->sent_guild_count = 0;
    runtime->sent_members_guild = runtime->members_release_ms = 0;
    runtime->sent_member_count = 0;
    runtime->sent_subscription_revision = runtime->sent_members_revision = 0;
    reset_value(&runtime->thread_subscription_owner);
}

// The guilds one background frame empties: the most whose frame fits the payload.
inline constexpr u32 kBackgroundFrameGuilds = 24;

// In the background (Android: the activity stopped) nothing of a guild is shown: its member list, typing and the
// presence of its members only woke the processor and the radio for each event (about one a second in a busy guild).
// Op 37 frames empty every held guild, as Discord's client empties the guilds it leaves when the user goes idle (one
// frame for up to kBackgroundFrameGuilds), and park the shown member list past its end (GatewayParkedList): the server
// keeps a channel's ranges until others replace them. Messages, mentions, DMs and the read state still arrive. The
// desired frames wait until the app is in front again, and bring the list's ranges and its SYNC back.
OutboundDrive drive_background_subscriptions(GatewayClientRuntime* runtime, u64 now_ms) noexcept {
    if (runtime->background_cleared) return OutboundDrive::idle;
    if (!runtime->held_guild_count) {
        forget_background_guilds(runtime);
        return OutboundDrive::idle;
    }
    if (!acquire_send(runtime, now_ms)) return OutboundDrive::rate_limited;
    const u32 count = minimum(runtime->held_guild_count, kBackgroundFrameGuilds);
    GatewayParkedList parked;
    AcquireSRWLockShared(&runtime->subscription_lock);
    copy_value(&parked, runtime->parked);
    ReleaseSRWLockShared(&runtime->subscription_lock);
    const GatewayCommandWriteResult command = gateway_write_guild_subscriptions_clear(
        runtime->held_guilds + runtime->held_guild_count - count, count, parked,
        Slice<u8>{runtime->gateway_payload, sizeof(runtime->gateway_payload)});
    const auto result = send_control_command(runtime, command, SendPurpose::guild_members);
    if (result == OutboundDrive::sending) runtime->held_guild_count -= count;
    return result;
}
#endif

// The desired frame of `revision` (a revision field of the runtime) when it is not the one `sent`. The UI thread
// writes the revision under subscription_lock and then wakes the worker. A revision that the first read misses has a
// later drive, so an unchanged revision needs no lock.
bool take_desired(GatewayClientRuntime* runtime, const u32& revision, u32 sent, const GatewayGuildSubscription& desired,
                  GatewayGuildSubscription* frame, u32* taken) noexcept {
    const u32 seen = static_cast<const volatile u32&>(revision);
    if (seen == 0 || seen == sent) return false;
    AcquireSRWLockShared(&runtime->subscription_lock);
    *taken = revision;
    const bool changed = *taken != 0 && *taken != sent;
    if (changed) copy_value(frame, desired);
    ReleaseSRWLockShared(&runtime->subscription_lock);
    return changed;
}

OutboundDrive drive_guild_subscription(GatewayClientRuntime* runtime, u64 now_ms) noexcept {
    GatewayGuildSubscription subscription;
    u32 revision = 0;
    if (!take_desired(runtime, runtime->subscription_revision, runtime->sent_subscription_revision,
                      runtime->desired_subscription, &subscription, &revision))
        return OutboundDrive::idle;
    gateway_subscription_thread_owner_prepare(runtime->thread_subscription_owner, &subscription);
    GatewayClientRuntime::SentGuildSubscription* sent = nullptr;
    u64 ranges = 0;
    if (!shape_guild_subscription(runtime, &subscription, &sent, &ranges)) {
        runtime->sent_subscription_revision = revision;
        return OutboundDrive::idle;
    }
    if (!acquire_send(runtime, now_ms)) return OutboundDrive::rate_limited;
#if defined(MAICORD_ACCOUNT_IMAGE)
    // A guild the image's session followed: its ranges are withdrawn first, and the desired frame stays desired.
    const bool withdraw = withdraw_inherited_channels(runtime, &subscription, &ranges);
#endif
    const GatewayCommandWriteResult command = gateway_write_guild_subscriptions_bulk(
        subscription, Slice<u8>{runtime->gateway_payload, sizeof(runtime->gateway_payload)});
    const auto result = send_control_command(runtime, command, SendPurpose::guild_subscription);
    if (result == OutboundDrive::sending) {
#if defined(MAICORD_ACCOUNT_IMAGE)
        if (!withdraw)
#endif
        {
            runtime->active_subscription_revision = revision;
            gateway_subscription_thread_owner_admit(&runtime->thread_subscription_owner, subscription);
        }
        note_guild_subscription(runtime, sent, subscription.guild_id, ranges);
    }
#if defined(MAICORD_ACCOUNT_IMAGE)
    // A withdrawal that did not go out goes out on the next session's drive again.
    else if (withdraw && runtime->withdrawn_guild_count &&
             runtime->withdrawn_guilds[runtime->withdrawn_guild_count - 1] == subscription.guild_id)
        --runtime->withdrawn_guild_count;
#endif
    return result;
}

// The desktop client releases a followed user a minute after the view stops showing them, so a user who drops out
// and comes back (an author list refilling after a reload) sends nothing.
inline constexpr u64 kGatewayMemberReleaseDelayMs = 60'000;

bool members_within(const GatewayGuildSubscription& desired, const u64* sent, u32 sent_count) noexcept {
    for (u32 i = 0; i < desired.member_count; ++i) {
        bool found = false;
        for (u32 j = 0; j < sent_count && !found; ++j) found = sent[j] == desired.members[i];
        if (!found) return false;
    }
    return true;
}

// Order-free: the same users in another order are the same set.
u64 members_digest(const GatewayGuildSubscription& subscription) noexcept {
    u64 digest = 0;
    for (u32 i = 0; i < subscription.member_count; ++i) digest += hash64_mix(kHash64Seed, subscription.members[i]);
    return digest;
}

// The server follows, per guild, the users this session last sent for it: a guild the view comes back to with the
// same users needs no frame.
bool members_held(GatewayClientRuntime* runtime, const GatewayGuildSubscription& subscription) noexcept {
    const auto* guild = find_sent_guild(runtime, subscription.guild_id);
    return guild && runtime->sent_members_guild != subscription.guild_id &&
           guild->members_digest == members_digest(subscription);
}

// The server follows `subscription`'s users now (sent, or held from an earlier frame).
void note_members(GatewayClientRuntime* runtime, const GatewayGuildSubscription& subscription, u32 revision) noexcept {
    if (auto* guild = find_sent_guild(runtime, subscription.guild_id))
        guild->members_digest = members_digest(subscription);
    runtime->sent_members_revision = revision;
    runtime->members_release_ms = 0;
    runtime->sent_members_guild = subscription.guild_id;
    runtime->sent_member_count = subscription.member_count;
    copy_bytes(runtime->sent_member_ids, subscription.members, subscription.member_count * sizeof(u64));
}

// The members key of op 37: the users followed in the guild (see gateway_client_subscribe_guild_members).
OutboundDrive drive_member_subscription(GatewayClientRuntime* runtime, u64 now_ms) noexcept {
    GatewayGuildSubscription subscription;
    u32 revision = 0;
    if (!take_desired(runtime, runtime->members_revision, runtime->sent_members_revision, runtime->desired_members,
                      &subscription, &revision))
        return OutboundDrive::idle;
    const bool same_guild = runtime->sent_members_guild == subscription.guild_id;
    if (same_guild && members_within(subscription, runtime->sent_member_ids, runtime->sent_member_count)) {
        if (subscription.member_count == runtime->sent_member_count) {
            runtime->sent_members_revision = revision;
            runtime->members_release_ms = 0;
            return OutboundDrive::idle;
        }
        if (!runtime->members_release_ms)
            runtime->members_release_ms = deadline_after(now_ms, kGatewayMemberReleaseDelayMs);
        if (now_ms < runtime->members_release_ms) return OutboundDrive::idle;
    }
    if (members_held(runtime, subscription)) {
        note_members(runtime, subscription, revision);
        return OutboundDrive::idle;
    }
    if (!acquire_send(runtime, now_ms)) return OutboundDrive::rate_limited;
    const GatewayCommandWriteResult command = gateway_write_guild_subscriptions_bulk(
        subscription, Slice<u8>{runtime->gateway_payload, sizeof(runtime->gateway_payload)});
    const auto result = send_control_command(runtime, command, SendPurpose::guild_members);
    if (result == OutboundDrive::sending) {
        note_members(runtime, subscription, revision);
#if defined(MAICORD_ACCOUNT_IMAGE)
        hold_guild(runtime, subscription.guild_id);
#endif
    }
    return result;
}

OutboundDrive drive_voice_output(GatewayClientRuntime* runtime, u64 now_ms) noexcept {
    gateway_voice_expire(&runtime->voice, now_ms);
    GatewayVoiceStateUpdate desired{};
    // The UI thread sets the flag under voice_lock and then wakes the worker. A flag that this read misses was set
    // after it, and its wake drives again. So only a set flag needs the lock.
    bool requested = static_cast<const volatile bool&>(runtime->voice_request_pending);
    if (requested) {
        AcquireSRWLockExclusive(&runtime->voice_lock);
        requested = runtime->voice_request_pending;
        desired = runtime->desired_voice;
        runtime->voice_request_pending = false;
        ReleaseSRWLockExclusive(&runtime->voice_lock);
    }
    if (requested) {
        gateway_voice_request(&runtime->voice, desired);
        if (!runtime->voice.setup.user_id) {
            const auto bound =
                voice_setup_bind_utf8(&runtime->voice.setup, runtime->self_user_id,
                                      {runtime->resume.session_id, runtime->resume.session_id_bytes});
            if (bound != VoiceSetupResult::updated)
                gateway_voice_cancel(&runtime->voice, GatewayVoiceError::storage);
        }
    }
    publish_voice_snapshot(runtime);
    GatewayVoiceStateUpdate state;
    if (!gateway_voice_next(runtime->voice, &state)) return OutboundDrive::idle;
    if (!acquire_send(runtime, now_ms)) return OutboundDrive::rate_limited;
    const auto command = gateway_write_voice_state(
        state, runtime->voice_recording_disallowed ? 0 : kGatewayVoiceStateAllowVoiceRecording,
        {runtime->gateway_payload, static_cast<u32>(sizeof(runtime->gateway_payload))});
    const auto result = send_control_command(runtime, command, SendPurpose::voice_state);
    if (result == OutboundDrive::sending && !gateway_voice_submitted(&runtime->voice, state, now_ms))
        return OutboundDrive::failed;
    publish_voice_snapshot(runtime);
    return result;
}

// Go Live commands (ops 18-22): the watched stream's, then our own stream's.
// UI requests apply here, after the voice request, so a join and a watch or
// start posted together see the joined channel.
OutboundDrive drive_stream_output(GatewayClient* client, GatewayClientRuntime* runtime, u64 now_ms) noexcept {
    apply_go_live(client, runtime, now_ms);
    auto* control = &runtime->stream.control;
    bool requested = false, volume = false;
    GatewayStreamKey desired{};
    // As drive_voice_output: the UI thread sets the two flags under voice_lock and then wakes the worker.
    if (static_cast<const volatile bool&>(runtime->stream_request_pending) ||
        static_cast<const volatile bool&>(runtime->stream_volume_pending)) {
        AcquireSRWLockExclusive(&runtime->voice_lock);
        requested = runtime->stream_request_pending;
        desired = runtime->desired_stream;
        runtime->stream_request_pending = false;
        volume = runtime->stream_volume_pending;
        if (volume) gateway_stream_session_set_volume(&runtime->stream, runtime->desired_stream_volume);
        runtime->stream_volume_pending = false;
        ReleaseSRWLockExclusive(&runtime->voice_lock);
    }
    if (volume && !requested) publish_voice_snapshot(runtime);
    if (requested) {
        if (desired.type == GatewayStreamType::none)
            gateway_stream_stop(control, GatewayStreamEnd::stopped);
        else {
            if (!control->setup.user_id)
                gateway_stream_bind(control, runtime->self_user_id,
                                    {runtime->resume.session_id, runtime->resume.session_id_bytes});
            gateway_stream_watch(control, desired, now_ms);
        }
        publish_voice_snapshot(runtime);
    }
    GatewayStreamCommand command;
    if (!gateway_stream_next(*control, &command)) {
        control = &runtime->go_live.control;
        if (!gateway_stream_next(*control, &command)) return OutboundDrive::idle;
    }
    if (!acquire_send(runtime, now_ms)) return OutboundDrive::rate_limited;
    const auto written =
        gateway_stream_write(command, {runtime->gateway_payload, static_cast<u32>(sizeof(runtime->gateway_payload))});
    if (!written.ok()) {
        gateway_stream_submitted(control, command);
        return OutboundDrive::idle;
    }
    const auto result = send_control_command(runtime, written, SendPurpose::stream);
    if (result == OutboundDrive::sending) gateway_stream_submitted(control, command);
    return result;
}

// Opcode 3 for `presence` into gateway_payload; with activities, the custom status and the shared game the session
// publishes. Caller holds subscription_lock.
GatewayCommandWriteResult write_self_presence(GatewayClientRuntime* runtime, const GatewayPresenceUpdate& presence,
                                              bool activities) noexcept {
    SelfCustomStatus custom{};
    GatewayCustomStatusActivity activity{};
    const ConstSlice<u8> status_group{runtime->self_status_group, runtime->self_status_group_bytes};
    const bool visible = activities && presence.status != GatewayUserStatus::invisible;
    const bool publish = visible && self_status_settings_read_custom(status_group, &custom) &&
                         self_custom_status_active(custom, clock_unix_milliseconds());
    if (publish)
        activity = {{custom.text, custom.text_bytes}, {custom.emoji_name, custom.emoji_name_bytes}, custom.emoji_id,
                    custom.expires_at_ms};
    // The game is shared only while "Share my activity" is on.
    const auto& local = runtime->local_presence;
    bool share = true;
    const bool game = visible && local.game && self_status_settings_read_show_game(status_group, &share) && share;
    const GatewayGameActivity played{{local.game_name, local.game_name_bytes}, local.game_application_id,
                                     local.game_started_ms, local.game_ends_ms,
                                     {local.game_details, local.game_details_bytes},
                                     {local.game_state, local.game_state_bytes}, local.game_type};
    return gateway_write_presence_update(presence, publish ? &activity : nullptr, game ? &played : nullptr,
                                         {runtime->gateway_payload, sizeof(runtime->gateway_payload)});
}

// A queued command, decided and sent under the subscription lock.
template <typename Send>
OutboundDrive drive_locked(GatewayClientRuntime* runtime, Send send) noexcept {
    AcquireSRWLockExclusive(&runtime->subscription_lock);
    const OutboundDrive result = send();
    ReleaseSRWLockExclusive(&runtime->subscription_lock);
    return result;
}

OutboundDrive drive_self_status(GatewayClientRuntime* runtime, u64 now_ms) noexcept {
    return drive_locked(runtime, [&]() noexcept {
        auto& owner = runtime->self_status;
        // The server does not hold ready_presence until the owner's revision is sent. A status that is not saved
        // publishes too (Online, Idle while away), as the official client does.
        if (!gateway_self_status_pending(owner)) {
            runtime->self_status_deadline_ms = 0;
            return OutboundDrive::idle;
        }
        runtime->self_status_deadline_ms = gateway_self_status_deadline(&owner, now_ms);
        if (runtime->self_status_deadline_ms)
            return OutboundDrive::idle; // Presence cap must not delay other traffic.
        if (!acquire_send(runtime, now_ms)) return OutboundDrive::rate_limited;
        const auto written = write_self_presence(runtime, ready_presence(runtime), true);
        const auto sent = send_control_command(runtime, written, SendPurpose::self_status);
        if (sent == OutboundDrive::sending) gateway_self_status_admit(&owner, owner.revision, now_ms);
        return sent;
    });
}
OutboundDrive drive_member_requests(GatewayClientRuntime* runtime, u64 now_ms) noexcept {
    return drive_locked(runtime, [&]() noexcept {
        const GatewayGuildMemberRequest* next = gateway_member_request_next(runtime->member_requests);
        if (!next) return OutboundDrive::idle;
        if (!acquire_send(runtime, now_ms)) return OutboundDrive::rate_limited;
        runtime->rate_deadline_ms = 0;
        const auto command =
            gateway_write_guild_member_request(*next, {runtime->gateway_payload, kGatewayUserMaximumCommandBytes});
        const auto result = send_control_command(runtime, command, SendPurpose::guild_members);
        if (result == OutboundDrive::sending) gateway_member_request_sent(&runtime->member_requests, next);
        return result;
    });
}

// Request Channel Info (opcode 43), once per guild per session.
OutboundDrive drive_channel_info(GatewayClientRuntime* runtime, u64 now_ms) noexcept {
    return drive_locked(runtime, [&]() noexcept {
        const u64 guild = gateway_channel_info_next(runtime->channel_info);
        if (!guild) return OutboundDrive::idle;
        if (!acquire_send(runtime, now_ms)) return OutboundDrive::rate_limited;
        const auto command =
            gateway_write_channel_info_request(guild, {runtime->gateway_payload, sizeof(runtime->gateway_payload)});
        const auto result = send_control_command(runtime, command, SendPurpose::channel_info);
        if (result == OutboundDrive::sending) gateway_channel_info_sent(&runtime->channel_info, guild);
        return result;
    });
}

}
namespace client_detail {

OutboundDrive drive_application_output(GatewayClient* client, GatewayClientRuntime* runtime,
                                       u64 now_ms) noexcept {
    if (runtime->send_purpose != SendPurpose::none) return OutboundDrive::sending;
    if (runtime->has_pending_pong)
        return send_pending_pong(runtime) ? OutboundDrive::sending : OutboundDrive::failed;
    const OutboundDrive lifecycle = drive_gateway_outbound(client, runtime, now_ms);
    // The commands below are a ready session's.
    if (lifecycle != OutboundDrive::idle || runtime->session.lifecycle.phase != GatewayLifecyclePhase::ready)
        return lifecycle;
    const auto voice = drive_voice_output(runtime, now_ms);
    if (voice != OutboundDrive::idle) return voice;
    const auto stream = drive_stream_output(client, runtime, now_ms);
    if (stream != OutboundDrive::idle) return stream;
    const auto presence = drive_self_status(runtime, now_ms);
    if (presence != OutboundDrive::idle) return presence;
    // Finite targeted batches precede last-write-wins viewport subscriptions;
    // continuous sidebar scrolling cannot starve visible-author metadata.
    const auto members = drive_member_requests(runtime, now_ms);
    if (members != OutboundDrive::idle) return members;
#if defined(MAICORD_ACCOUNT_IMAGE)
    if (ReadAcquire(&runtime->background)) {
        const auto cleared = drive_background_subscriptions(runtime, now_ms);
        return cleared == OutboundDrive::idle ? drive_channel_info(runtime, now_ms) : cleared;
    }
    runtime->background_cleared = false;
#endif
    const auto subscription = drive_guild_subscription(runtime, now_ms);
    if (subscription != OutboundDrive::idle) return subscription;
    const auto followed = drive_member_subscription(runtime, now_ms);
    return followed == OutboundDrive::idle ? drive_channel_info(runtime, now_ms) : followed;
}

GatewayPresenceUpdate ready_presence(const GatewayClientRuntime* runtime) noexcept {
    return gateway_presence_effective(gateway_self_status_published(runtime->self_status), &runtime->local_presence);
}

// As the desktop client's connection store does on CONNECTION_OPEN: it commits the presence its identify carried
// unless that is plain Online (its starting state), then the voice state, then the presence the session settles on
// once it differs from the first. The server then holds the owner's status: drive_self_status adds nothing.
void queue_ready_outputs(GatewayClientRuntime* runtime) noexcept {
    static constexpr char plain[] = R"({"op":3,"d":{"status":"online","since":0,"activities":[],"afk":false}})";
    const u8* payload = runtime->gateway_payload;
    AcquireSRWLockExclusive(&runtime->subscription_lock);
    auto& owner = runtime->self_status;
    const GatewayPresenceUpdate ready = ready_presence(runtime);
    const auto initial = write_self_presence(runtime, runtime->identify_presence, false);
    const u64 initial_digest = hash64_bytes(kHash64Seed, payload, initial.bytes);
    const bool initial_plain = initial.bytes == sizeof(plain) - 1 && bytes_equal(payload, plain, initial.bytes);
    const auto settled = write_self_presence(runtime, ready, true);
    const bool changed = settled.ok() && hash64_bytes(kHash64Seed, payload, settled.bytes) != initial_digest;
    if (initial.ok() && !initial_plain)
        gateway_outbound_enqueue(&runtime->outbound, GatewayLifecycleAction::send_identify_presence);
    gateway_outbound_enqueue(&runtime->outbound, GatewayLifecycleAction::send_idle_voice_state);
    if (changed) gateway_outbound_enqueue(&runtime->outbound, GatewayLifecycleAction::send_ready_presence);
    else owner.transmitted_revision = owner.revision;
    note_launch_presence(ready.status);
    ReleaseSRWLockExclusive(&runtime->subscription_lock);
}

// One of the post-READY frames; the outbound queue already took its send from the rate limit.
OutboundDrive send_ready_output(GatewayClientRuntime* runtime, GatewayLifecycleAction action, u64 now_ms) noexcept {
    if (action == GatewayLifecycleAction::send_idle_voice_state) {
        AcquireSRWLockShared(&runtime->voice_lock);
        const GatewayVoiceStateUpdate idle{0, 0, runtime->desired_voice.self_mute, runtime->desired_voice.self_deaf,
                                           false, false};
        ReleaseSRWLockShared(&runtime->voice_lock);
        return send_control_command(
            runtime,
            gateway_write_voice_state(idle,
                                      runtime->voice_recording_disallowed ? 0 : kGatewayVoiceStateAllowVoiceRecording,
                                      {runtime->gateway_payload, static_cast<u32>(sizeof(runtime->gateway_payload))}),
            SendPurpose::gateway_action);
    }
    const bool settled = action == GatewayLifecycleAction::send_ready_presence;
    AcquireSRWLockExclusive(&runtime->subscription_lock);
    auto& owner = runtime->self_status;
    const auto written = write_self_presence(runtime, settled ? ready_presence(runtime) : runtime->identify_presence,
                                             settled);
    const auto sent = send_control_command(runtime, written, settled ? SendPurpose::self_status
                                                                     : SendPurpose::gateway_action);
    if (sent == OutboundDrive::sending && settled) {
        gateway_self_status_deadline(&owner, now_ms);
        gateway_self_status_admit(&owner, owner.revision, now_ms);
    }
    ReleaseSRWLockExclusive(&runtime->subscription_lock);
    return sent;
}

PlaintextDrive fail_plaintext(GatewayClientRuntime* runtime, GatewayClientFailureStage stage) noexcept {
    runtime->failure_stage = stage;
    return PlaintextDrive::failed;
}

PlaintextDrive fail_session_event(GatewayClientRuntime* runtime,
                                  const GatewaySessionEvent& event) noexcept {
    runtime->failure_stage = GatewayClientFailureStage::session_event;
    runtime->session_error = event.error;
    runtime->handshake_error = event.handshake_error;
    runtime->websocket_error = event.websocket_error;
    runtime->gateway_decode_error = event.gateway_error;
    runtime->json_scan_error = event.scan_error;
    runtime->event_decode_error = event.event_error;
    runtime->compression_error = event.zstd_error;
    runtime->etf_error = event.etf_error;
    return PlaintextDrive::failed;
}

static bool publish_private_channel(void* opaque, u32, JsonValue value) noexcept {
    auto* context = static_cast<PrivateChannelPublish*>(opaque);
    GatewayEnvelope envelope{};
    envelope.data = value;
    envelope.event_name = JsonString{utf8_literal("CHANNEL_CREATE"), 0, false};
    envelope.sequence = context->sequence;
    envelope.has_sequence = true;
    envelope.has_event_name = true;
    GatewayClientEvent record;
    ConstSlice<u8> payload;
    // The outer array still owns runtime->structural_scratch while its visitor runs. The plaintext staging
    // buffer is idle during inbound dispatch, so it is the per-record structural scratch instead of 128 KiB on
    // the network-worker stack.
    context->route = gateway_client_route_dispatch(envelope, object_scratch(context->runtime), 64,
                                                   dispatch_scratch(context->runtime), Slice<u64>{nullptr, 0},
                                                   context->runtime->self_user_id, &record, &payload);
    if (!context->route.ok()) return false;
    if (record.dispatch_kind != GatewayClientDispatchKind::channel_create || record.state.guild_id != 0 ||
        (record.state.type != 1 && record.state.type != 3)) {
        context->route.error = GatewayClientDispatchRouteError::decode;
        context->route.event_error = GatewayEventDecodeError::invalid_data;
        return false;
    }
    record.timestamp_ms = context->now_ms;
    if (!publish_event_payload(context->client, context->runtime, record, payload)) {
        context->publish_failed = true;
        return false;
    }
    return true;
}

PrivateChannelPublish publish_private_channels(GatewayClient* client, GatewayClientRuntime* runtime,
                                               const JsonIndexedDocument& document, JsonValue channels,
                                               u64 sequence, u64 now_ms) noexcept {
    PrivateChannelPublish context{client, runtime, sequence, now_ms, {}, false};
    const JsonReadResult read = json_visit_indexed_array(document, channels, 64, publish_private_channel, &context);
    if (!read.ok() && context.route.ok() && !context.publish_failed)
        context.route = route_decode_error(
            {read.error_offset, GatewayEventDecodeError::invalid_json, JsonScanError::none, read.error});
    return context;
}

PlaintextDrive drive_queued_actions(GatewayClient* client, GatewayClientRuntime* runtime,
                                    u64 now_ms) noexcept {
    const OutboundDrive outbound = drive_application_output(client, runtime, now_ms);
    return outbound == OutboundDrive::failed
               ? PlaintextDrive::failed
               : (outbound == OutboundDrive::sending ? PlaintextDrive::sending : PlaintextDrive::receive);
}

// A dispatch that cannot be handed to the consumer ends the connection as the page's socket reset does (a close
// frame without a code); the session resumes.
PlaintextDrive resume_reconnect(GatewayClient* client, GatewayClientRuntime* runtime, u64 now_ms) noexcept {
    return schedule_reconnect(client, runtime, GatewayLifecycleAction::reconnect_resume, now_ms, 0, kCloseWithoutCode)
               ? PlaintextDrive::reconnecting
               : PlaintextDrive::failed;
}

// After a handled dispatch, so a RESUME continues behind it. The worker is the only writer: a release store keeps
// the snapshot reader (UI thread) lock-free. The session and URL stay under resume_lock; `resume.sequence` is its
// READY value, this is the live one.
void checkpoint_resume_sequence(GatewayClientRuntime* runtime) noexcept {
    if (runtime->resume.valid && runtime->session.lifecycle.has_sequence)
        runtime->resume_sequence = static_cast<LONG64>(runtime->session.lifecycle.last_sequence);
}

}
}
