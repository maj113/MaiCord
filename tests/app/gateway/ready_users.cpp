#include "../../../src/app/gateway/client.cpp"
#include "../../../src/app/gateway/client_storage.cpp"
#include "../../../src/app/gateway/client_transport.cpp"
#include "../../../src/app/gateway/client_outputs.cpp"
#include "../../../src/app/gateway/client_session.cpp"
#include "../../support/spsc_mailbox_state.hpp"
#include "../../support/op37_schema.hpp"
#include "maicord/model/user/profile.hpp"
#include "maicord/protocol/encoding/writer.hpp"
#include "../../../src/app/gateway/user_payload.hpp"
#include "maicord/protocol/user/settings_proto.hpp"
#include "../../fixtures/gateway_growth.hpp"
#include "../../fixtures/gateway_growth_etf.hpp"
#include "../../fixtures/oversized_guild.hpp"

#include "maicord/sys/winsock.hpp"
#include "../../support/released_memory.hpp"
#include "maicord/app/account/user_account_coordinator.hpp"
#include "../../support/model_store_fixtures.hpp"
#include "maicord/app/chat/messages/event_pump.hpp"

namespace maicord {
namespace ready_probe {
GatewayClientRuntime runtime{};
GatewayClient client{};
GatewayUserRuntime growth_user{};
u8 json[128 * 1024], output[128 * 1024];
char rich[2048];
constexpr auto basic = utf8_literal("{\"id\":\"123\",\"username\":\"sample\",\"avatar\":null}");
constexpr auto escaped = utf8_literal("{\"id\":\"123\",\"username\":\"a\\u0062\\ud83d\\ude00\",\"global_name\":\"Name\\u00e9\",\"premium_type\":2}");

Utf8View rich_user() noexcept {
    ProtocolWriter w{{reinterpret_cast<u8*>(rich), sizeof(rich)}, 0};
    protocol_writer_append_literal(&w, "{\"id\":\"123\",\"username\":\"");
    for (u32 i = 0; i < 128; ++i) protocol_writer_append_byte(&w, 'u');
    protocol_writer_append_literal(&w, "\",\"global_name\":\"");
    for (u32 i = 0; i < 128; ++i) protocol_writer_append_byte(&w, 'n');
    protocol_writer_append_literal(&w, "\",\"bot\":true,\"public_flags\":65536,\"display_name_styles\":{\"font_id\":3,\"effect_id\":4,\"colors\":[16711680,255]},\"collectibles\":{\"nameplate\":{\"sku_id\":\"456\",\"asset\":\"");
    for (u32 i = 0; i < 128; ++i) protocol_writer_append_byte(&w, 'p');
    protocol_writer_append_literal(&w, "\"}},\"avatar_decoration_data\":{\"asset\":\"");
    for (u32 i = 0; i < 64; ++i) protocol_writer_append_byte(&w, 'd');
    protocol_writer_append_literal(&w, "\"},\"avatar\":\"00000000000000000000000000000000\",\"primary_guild\":{\"identity_guild_id\":\"789\",\"identity_enabled\":true,\"tag\":\"TEST\",\"badge\":\"00000000000000000000000000000000\"}}");
    return {rich, w.used};
}
// A READY whose own user and `count` users are all `user`: the projection publishes the own user, then the users
// in batches of 64.
JsonValue ready_with_users(Utf8View user, u32 count) noexcept {
    ProtocolWriter w{{json, sizeof(json)}, 0};
    protocol_writer_append_literal(&w, "{\"v\":9,\"guilds\":[],\"session_id\":\"users\",\"resume_gateway_url\":"
                                       "\"wss://gateway.discord.gg\",\"user\":");
    protocol_writer_append_bytes(&w, reinterpret_cast<const u8*>(user.data), user.bytes);
    protocol_writer_append_literal(&w, ",\"users\":[");
    for (u32 i = 0; i < count; ++i) {
        if (i) protocol_writer_append_byte(&w, ',');
        if (!protocol_writer_append_bytes(&w, reinterpret_cast<const u8*>(user.data), user.bytes)) return {};
    }
    if (!protocol_writer_append_literal(&w, "]}")) return {};
    return {{reinterpret_cast<const char*>(json), w.used}, 0, JsonValueKind::object};
}
bool drain(u32 expected, bool rich_record) noexcept {
    u32 count = 0;
    GatewayClientEvent event{};
    for (;;) {
        const auto popped = spsc_mailbox_pop(&runtime.events, &event, {output, sizeof(output)});
        if (popped.error == SpscMailboxError::empty) break;
        if (!popped.ok() || event.dispatch_kind != GatewayClientDispatchKind::user_snapshot ||
            !event.state.record_count || event.state.record_count > 64 || event.sequence != 9 ||
            event.timestamp_ms != 10 || event.dispatch_payload_bytes != popped.payload_bytes) return false;
        u32 cursor = 0;
        for (u32 i = 0; i < event.state.record_count; ++i) {
            GatewayClientUserRecord record;
            const auto& [user, name, avatar, username, appearance] = record;
            if (!gateway_client_user_record({output, popped.payload_bytes}, &cursor, &record) || user.id != 123)
                return false;
            if (rich_record) {
                UserAppearance decoded{};
                if (name.bytes != 128 || username.bytes != 128 || avatar.bytes != 32 ||
                    !user_appearance_read(appearance, user.id, 0, &decoded) ||
                    decoded.nameplate.bytes != 128 || decoded.decoration.bytes != 64 ||
                    decoded.name.font_id != 3 || decoded.name.effect_id != 4 ||
                    decoded.name.colors[0] != 16711680 || decoded.primary_guild_id != 789 || !decoded.bot)
                    return false;
                for (u32 j = 0; j < 128; ++j)
                    if (name.data[j] != 'n' || username.data[j] != 'u' || decoded.nameplate.data[j] != 'p') return false;
                for (u32 j = 0; j < 64; ++j) if (decoded.decoration.data[j] != 'd') return false;
            } else {
                const bool separate = (user.flags & 4) != 0;
                constexpr u8 unicode_name[]{'N','a','m','e',0xc3,0xa9};
                constexpr u8 unicode_user[]{'a','b',0xf0,0x9f,0x98,0x80};
                if (name.bytes != 6 || username.bytes != 6) return false;
                for (u32 j = 0; j < 6; ++j)
                    if (static_cast<u8>(name.data[j]) != (separate ? unicode_name[j] : static_cast<u8>("sample"[j])) ||
                        static_cast<u8>(username.data[j]) != (separate ? unicode_user[j] : static_cast<u8>("sample"[j]))) return false;
            }
            ++count;
        }
        if (cursor != popped.payload_bytes) return false;
    }
    return count == expected && !spsc_mailbox_payload_used(runtime.events);
}
bool batch(JsonValue data, u32 count, bool rich_record = false) noexcept {
    if (!data.source.bytes) return false;
    auto scan = json_scan_structurals_avx1(data.source, main_index_view(&runtime));
    while (scan.error == JsonScanError::output_overflow && runtime.structural_scratch.capacity < kStructuralCount) {
        Slice<u32> backed{};
        if (!grow_main_index(&runtime, runtime.structural_scratch.capacity * 2, &backed)) return false;
        scan = json_scan_structurals_avx1(data.source, backed);
    }
    if (!scan.ok()) return false;
    const JsonIndexedDocument document{data.source, {main_index_view(&runtime).data, scan.count}};
    GatewayReady ready{};
    if (!gateway_decode_ready(document, data, 64, &ready).ok()) return false;
    const auto routed = gateway_ready_project(
        ready,
        {main_index_view(&runtime), ready_record_index_view(&runtime), dispatch_scratch(&runtime),
         {reinterpret_cast<char*>(runtime.gateway_payload), sizeof(runtime.gateway_payload)}, grow_ready_record_index,
         &runtime},
        9, 10,
        [](void*, const GatewayClientEvent& event, ConstSlice<u8> payload) noexcept {
            return event.dispatch_kind != GatewayClientDispatchKind::user_snapshot ||
                   publish_event_payload(&client, &runtime, event, payload);
        },
        nullptr, nullptr);
    return routed.ok() && drain(count + 1, rich_record);
}
bool initialize() noexcept {
    if (!stable_storage_initialize(&runtime.structural_scratch, kStructuralCount,
                                  kInitialStructuralCount, sizeof(u32))) return false;
    if (!stable_storage_initialize(&runtime.ready_record_index, kStructuralCount,
        kInitialStructuralCount, sizeof(u32))) {
        release_wiped_storage(&runtime.structural_scratch);
        return false;
    }
    client.notification_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    runtime.mailbox_space = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (client.notification_event && runtime.mailbox_space) return true;
    if (runtime.mailbox_space) CloseHandle(runtime.mailbox_space);
    if (client.notification_event) CloseHandle(client.notification_event);
    runtime.mailbox_space = client.notification_event = nullptr;
    release_wiped_storage(&runtime.structural_scratch);
    stable_storage_release(&runtime.ready_record_index);
    return false;
}
void release() noexcept {
    CloseHandle(runtime.mailbox_space);CloseHandle(client.notification_event);
    runtime.mailbox_space = client.notification_event = nullptr;
    release_wiped_storage(&runtime.structural_scratch);
    if (runtime.ready_record_index.arena.base)
        SecureZeroMemory(runtime.ready_record_index.arena.base, runtime.ready_record_index.arena.committed);
    stable_storage_release(&runtime.ready_record_index);
}
bool projection_packet(bool malformed) noexcept {
    ProtocolWriter writer{{json, sizeof(json)}, 0};
    if (!protocol_writer_append_literal(&writer,
        "{\"op\":0,\"t\":\"READY\",\"s\":88,\"d\":{\"v\":9,\"user\":{\"id\":\"1\",\"username\":\"self\"},"
        "\"guilds\":[],\"session_id\":\"worker-projection\",\"resume_gateway_url\":\"wss://gateway.discord.gg\",\"users\":[")) return false;
    for (u32 i = 0; i < 65; ++i) {
        if (i && !protocol_writer_append_byte(&writer, ',')) return false;
        if (!protocol_writer_append_literal(&writer, "{\"id\":\"") ||
            !protocol_writer_append_u64(&writer, i + 2) ||
            !protocol_writer_append_literal(&writer, "\",\"username\":\"peer\"}")) return false;
    }
    if (!protocol_writer_append_literal(&writer, "],\"read_state\":{\"entries\":[{\"id\":\"90\"}]}")) return false;
    // A READY whose friend presences are not a list cannot be projected (rows of a list it cannot type are skipped).
    if (malformed && !protocol_writer_append_literal(&writer, ",\"merged_presences\":{\"friends\":7}")) return false;
    if (!protocol_writer_append_literal(&writer, ",\"dense_probe\":[")) return false;
    for (u32 i = 0; i < 4096; ++i) {
        if (i && !protocol_writer_append_byte(&writer, ',')) return false;
        if (!protocol_writer_append_byte(&writer, '0')) return false;
    }
    if (!protocol_writer_append_literal(&writer, "]}}") || writer.used > 65535) return false;
    // Complete unmasked server text frame; no socket or app window is opened.
    output[0] = 0x81; output[1] = 126;
    output[2] = static_cast<u8>(writer.used >> 8); output[3] = static_cast<u8>(writer.used);
    copy_bytes(output + 4, json, writer.used);
    const u8 key[kWebSocketClientKeyBytes]{};
    release_wiped_storage(&runtime.structural_scratch);
    if (!stable_storage_initialize(&runtime.structural_scratch, kStructuralCount,
        kInitialStructuralCount, sizeof(u32))) return false;
    if (!gateway_session_initialize(&runtime.session, {runtime.session_input, kSessionInputBytes},
        {runtime.handshake_output, kMessageBytes}, main_index_view(&runtime),
        {key, sizeof(key)}, kSessionInputBytes - 14, kMessageBytes, false, false, 0)) return false;
    runtime.session.grow_index = grow_main_index;
    runtime.session.grow_index_context = &runtime;
    runtime.session.opened = true;
    runtime.session.lifecycle.phase = GatewayLifecyclePhase::awaiting_session;
    runtime.user = &growth_user;
    runtime.stopping = false;
    runtime.self_user_id = runtime.resume_user_id = 77;
    runtime.resume = {};
    runtime.resume_sequence = 7;
    runtime.voice_snapshot.user_id = 77;
    runtime.failure_stage = GatewayClientFailureStage::none;
    return gateway_session_push(&runtime.session, {output, writer.used + 4});
}
void worker_projection(void (*check)(bool, const char*) noexcept) noexcept {
    ReadyProjectionBinding binding{&client, &runtime, AccountRequirement::none};
    runtime.mailbox_deadline_ms = GetTickCount64();
    check(!ready_projection_work(&binding), "shipping READY guard applies the absolute deadline to every record");
    check(projection_packet(true), "READY malformed-tail worker fixture initializes");
    const u64 before_failure = GetTickCount64();
    const auto failed = process_session(&client, &runtime, before_failure);
    GatewayClientEvent event{};
    bool reported = false, scheduled = false, prefix = false;
    u32 report_delay = ~0u, scheduled_delay = 0;
    for (u32 i = 0; i < 64 && spsc_mailbox_pop(&runtime.events, &event, {output, sizeof(output)}).ok(); ++i) {
        const bool report = event.kind == GatewayClientEventKind::reconnecting &&
                            event.error == GatewayClientError::session &&
                            event.failure_stage == GatewayClientFailureStage::ready_route;
        if (report) report_delay = event.retry_delay_ms;
        reported = reported || report;
        if (event.kind == GatewayClientEventKind::reconnecting && event.error == GatewayClientError::none) {
            scheduled = true;
            scheduled_delay = event.retry_delay_ms;
        }
        prefix = prefix || event.kind == GatewayClientEventKind::ready ||
                 event.kind == GatewayClientEventKind::dispatch;
    }
    // A READY that cannot be projected is never a logout: the records before the failure are published, the
    // categorical reason is reported, and a fresh IDENTIFY is scheduled after the READY-failure floor instead of
    // ending the worker.
    check(failed == PlaintextDrive::reconnecting && reported && scheduled && prefix &&
        runtime.self_user_id == 1 && !runtime.resume.valid &&
        runtime.reconnecting && runtime.ready_failures == 1 &&
        runtime.reconnect_deadline_ms >= before_failure + gateway_ready_failure_delay(1),
        "shipping READY worker reports an unprojectable READY and re-identifies later after its published prefix");
    runtime.reconnecting = false;
    // The connection indicator counts down the scheduled wait; the report before it carries none.
    check(report_delay == 0 && scheduled_delay >= gateway_ready_failure_delay(1) &&
              scheduled_delay == runtime.reconnect_deadline_ms - before_failure,
          "shipping READY worker's scheduled reconnecting event carries the wait before the next IDENTIFY");
    runtime.reconnect_deadline_ms = 0;
    runtime.ready_failures = 0;
    gateway_reconnect_reset(&runtime.reconnect_backoff);
    check(projection_packet(false), "READY canceled worker fixture initializes");
    runtime.events.cancelled = 1;
    const auto cancelled_checkpoint = runtime.resume;
    const auto cancelled = process_session(&client, &runtime, GetTickCount64());
    const auto cancelled_empty = spsc_mailbox_pop(&runtime.events, &event, {output, sizeof(output)});
    check(cancelled == PlaintextDrive::failed && cancelled_empty.error == SpscMailboxError::empty &&
        runtime.self_user_id == 77 && runtime.voice_snapshot.user_id == 77 &&
        bytes_equal(&cancelled_checkpoint, &runtime.resume, sizeof(cancelled_checkpoint)),
        "shipping READY cancellation before the first record leaves old producer checkpoint and owners untouched");
    runtime.events.cancelled = 0;
    check(projection_packet(false), "READY accepted worker fixture initializes");
    const auto accepted = process_session(&client, &runtime, GetTickCount64());
    u32 completions = 0, batches = 0, users = 0;
    bool ordered = true, saw_complete = false;
    for (;;) {
        const auto popped = spsc_mailbox_pop(&runtime.events, &event, {output, sizeof(output)});
        if (popped.error == SpscMailboxError::empty) break;
        if (!popped.ok()) { ordered = false; break; }
        ordered = ordered && !saw_complete && event.sequence == 88 && event.has_sequence;
        if (event.dispatch_kind == GatewayClientDispatchKind::ready_state_complete) {
            ++completions; saw_complete = true;
        }
        if (event.dispatch_kind == GatewayClientDispatchKind::user_snapshot) {
            ++batches; users += event.state.record_count;
        }
    }
    check(accepted == PlaintextDrive::receive && ordered && completions == 1 && batches == 3 && users == 66 &&
        runtime.resume.valid && runtime.resume_sequence == 88 && runtime.resume_user_id == 1 &&
        runtime.self_user_id == 1 && runtime.resume.session_id_bytes == 17 &&
        load_phase(&client) == GatewayClientPhase::ready,
        "shipping READY checkpoints fresh sequence only after ordered complete projection enters the mailbox");
}

// Issue #37: a DM call that the other user started. The users already in the call come only in CALL_CREATE's
// voice_states; our own join comes as a VOICE_STATE_UPDATE without guild_id. The call grid draws the channel's voice
// states, so both users must reach them; CALL_DELETE takes them away again, also without leave updates. The frames
// go through the shipping worker on the READY session of worker_projection (self is user 1), and its events through
// the UI's event pump into the voice state store.
bool dispatch_frame(Utf8View frame) noexcept {
    const u32 head = frame.bytes < 126 ? 2 : 4;
    output[0] = 0x81;
    output[1] = static_cast<u8>(head == 2 ? frame.bytes : 126);
    output[2] = static_cast<u8>(frame.bytes >> 8);
    output[3] = static_cast<u8>(frame.bytes);
    copy_bytes(output + head, frame.data, frame.bytes);
    return gateway_session_push(&runtime.session, {output, frame.bytes + head}) &&
           process_session(&client, &runtime, GetTickCount64()) == PlaintextDrive::receive;
}
void private_call_roster(void (*check)(bool, const char*) noexcept) noexcept {
    VoiceState records[8];
    VoiceStateStore store{};
    MessageEventPump pump{};
    const bool stored = voice_state_store_initialize_sparse(&store, {records, 8}) &&
                        (pump.voice_states = &store, true);
    bool rung = false;
    const auto apply = [&]() noexcept {
        GatewayClientEvent event{};
        for (;;) {
            const auto popped = spsc_mailbox_pop(&runtime.events, &event, {output, sizeof(output)});
            if (!popped.ok()) return popped.error == SpscMailboxError::empty;
            message_event_pump_consume(&pump, event, {output, popped.payload_bytes});
            rung = rung || (event.dispatch_kind == GatewayClientDispatchKind::call_update && event.state.id == 12 &&
                            event.state.record_count == 1);
        }
    };
    const bool created =
        dispatch_frame(utf8_literal(
            R"({"op":0,"t":"CALL_CREATE","s":89,"d":{"voice_states":[{"user_id":"2","suppress":false,)"
            R"("session_id":"other-session","self_video":false,"self_mute":false,"self_deaf":false,"mute":false,)"
            R"("deaf":false,"channel_id":"12"}],"ringing":["1"],"region":"rotterdam","message_id":"50",)"
            R"("embedded_activities":[],"channel_id":"12"}})")) &&
        apply();
    const bool joined =
        dispatch_frame(utf8_literal(
            R"({"op":0,"t":"VOICE_STATE_UPDATE","s":90,"d":{"user_id":"1","suppress":false,)"
            R"("session_id":"worker-projection","self_video":false,"self_mute":false,"self_deaf":false,)"
            R"("request_to_speak_timestamp":null,"mute":false,"deaf":false,"channel_id":"12"}})")) &&
        apply();
    const auto roster = voice_state_store_channel(store, 12);
    check(stored && created && joined && rung && roster.count == 2 && roster[0].user_id == 2 && !roster[0].guild_id &&
              roster[1].user_id == 1,
          "DM call: the users already in the call (CALL_CREATE voice_states) and the own join reach the call roster");
    const bool guild =
        dispatch_frame(utf8_literal(
            R"({"op":0,"t":"VOICE_STATE_UPDATE","s":91,"d":{"guild_id":"5","user_id":"3","suppress":false,)"
            R"("session_id":"guild-session","self_video":false,"self_mute":true,"self_deaf":false,"mute":false,)"
            R"("deaf":false,"channel_id":"7"}})")) &&
        apply();
    const u32 revision = store.revision;
    const bool deleted =
        dispatch_frame(
            utf8_literal(R"({"op":0,"t":"CALL_DELETE","s":92,"d":{"channel_id":"12","unavailable":true}})")) &&
        apply();
    const auto kept = voice_state_store_channel(store, 7);
    check(guild && deleted && !voice_state_store_channel(store, 12).count && store.revision != revision &&
              kept.count == 1 && kept[0].user_id == 3 && kept[0].guild_id == 5,
          "DM call: CALL_DELETE without leave updates clears the call roster and keeps a guild channel's voice states");
    // A deleted channel takes its voice states with it, as in the desktop client; other channels keep theirs.
    const bool other =
        dispatch_frame(utf8_literal(
            R"({"op":0,"t":"VOICE_STATE_UPDATE","s":93,"d":{"guild_id":"5","user_id":"4","suppress":false,)"
            R"("session_id":"other-guild-session","self_video":false,"self_mute":false,"self_deaf":false,)"
            R"("mute":false,"deaf":false,"channel_id":"8"}})")) &&
        apply();
    const bool removed =
        dispatch_frame(utf8_literal(
            R"({"op":0,"t":"CHANNEL_DELETE","s":94,"d":{"id":"7","type":2,"guild_id":"5","name":"Voice",)"
            R"("position":0,"parent_id":null,"bitrate":64000,"user_limit":0,"permission_overwrites":[]}})")) &&
        apply();
    const auto remaining = voice_state_store_channel(store, 8);
    check(other && removed && !voice_state_store_channel(store, 7).count && remaining.count == 1 &&
              remaining[0].user_id == 4 && store.count == 1,
          "CHANNEL_DELETE clears its channel's voice states and keeps another channel's");
    // Issue #37: a DM call that we start. The other user joins after us and leaves again; both come as
    // VOICE_STATE_UPDATE without guild_id. The call grid (project_participants) draws one tile for each voice state
    // of the channel, so the roster must show the user while they are in the call and drop them when they leave.
    const bool started =
        dispatch_frame(utf8_literal(
            R"({"op":0,"t":"VOICE_STATE_UPDATE","s":95,"d":{"user_id":"1","suppress":false,)"
            R"("session_id":"worker-projection","self_video":false,"self_mute":false,"self_deaf":false,)"
            R"("request_to_speak_timestamp":null,"mute":false,"deaf":false,"channel_id":"13"}})")) &&
        apply() &&
        dispatch_frame(utf8_literal(
            R"({"op":0,"t":"CALL_CREATE","s":96,"d":{"voice_states":[{"user_id":"1","suppress":false,)"
            R"("session_id":"worker-projection","self_video":false,"self_mute":false,"self_deaf":false,)"
            R"("mute":false,"deaf":false,"channel_id":"13"}],"ringing":["2"],"region":"rotterdam",)"
            R"("message_id":"51","embedded_activities":[],"channel_id":"13"}})")) &&
        apply();
    const auto alone = voice_state_store_channel(store, 13);
    const bool alone_ok = alone.count == 1 && alone[0].user_id == 1;
    const bool second =
        dispatch_frame(utf8_literal(
            R"({"op":0,"t":"VOICE_STATE_UPDATE","s":97,"d":{"user_id":"2","suppress":false,)"
            R"("session_id":"other-session","self_video":false,"self_mute":true,"self_deaf":false,)"
            R"("request_to_speak_timestamp":null,"mute":false,"deaf":false,"channel_id":"13"}})")) &&
        apply();
    const auto pair = voice_state_store_channel(store, 13);
    check(started && alone_ok && second && pair.count == 2 && pair[0].user_id == 1 && pair[1].user_id == 2 &&
              !pair[1].guild_id && (pair[1].flags & voice_self_mute),
          "DM call: the other user who joins after us reaches the call roster");
    const bool left =
        dispatch_frame(utf8_literal(
            R"({"op":0,"t":"VOICE_STATE_UPDATE","s":98,"d":{"user_id":"2","suppress":false,)"
            R"("session_id":"other-session","self_video":false,"self_mute":true,"self_deaf":false,)"
            R"("request_to_speak_timestamp":null,"mute":false,"deaf":false,"channel_id":null}})")) &&
        apply();
    const auto after = voice_state_store_channel(store, 13);
    check(left && after.count == 1 && after[0].user_id == 1 && voice_state_store_channel(store, 8).count == 1,
          "DM call: the other user who leaves goes from the call roster, and we stay");
}

// The worker's oversized guild record: routed into its reservation, handed to
// the consumer outside the ring, and decommitted by the consumer's pop. The
// frame is decoded as the worker decodes it, so the larger retry routes data
// whose index the first attempt overwrote.
u8 oversized_json[1024 * 1024], oversized_output[kGatewayClientGuildRecordCapacity];
void oversized_record(void (*check)(bool, const char*) noexcept) noexcept {
    namespace fixture = oversized_guild_fixture;
    constexpr u64 guild = 88'000'000;
    client.runtime = &runtime;
    runtime.owner = &client;
    runtime.self_user_id = 1;
    const bool reserved = reserved_bytes_initialize(&runtime.large_record, kGatewayClientGuildRecordCapacity);
    constexpr char head[] = R"({"op":0,"s":12,"t":"GUILD_CREATE","d":)";
    copy_bytes(oversized_json, head, sizeof(head) - 1);
    const Utf8View source = fixture::write({oversized_json + sizeof(head) - 1, sizeof(oversized_json) - sizeof(head)},
                                           guild, 1);
    oversized_json[sizeof(head) - 1 + source.bytes] = '}';
    const Slice<char> scratch{reinterpret_cast<char*>(runtime.handshake_output + kMessageBytes),
                              kHandshakeBytes - kMessageBytes};
    Slice<u32> index{};
    runtime.mailbox_deadline_ms = 0;
    const bool indexed = grow_main_index(&runtime, 1u << 18, &index);
    GatewayEnvelope envelope{};
    const bool decoded = indexed && gateway_decode_envelope({reinterpret_cast<const char*>(oversized_json),
                                                             static_cast<u32>(sizeof(head) + source.bytes)},
                                                            index, 64, &envelope).ok();
    GatewayClientEvent event{};
    ConstSlice<u8> payload{};
    runtime.mailbox_deadline_ms = GetTickCount64() + kPhaseTimeoutMs;
    const auto routed = decoded ? gateway_client_route_dispatch_large(envelope, index, 64, scratch, {}, 1,
                                                                      {acquire_large_record, &runtime}, &event, &payload)
                                : GatewayClientDispatchRouteResult{};
    const u32 record_bytes = static_cast<u32>(payload.count);
    check(reserved && indexed && source.bytes && routed.ok() && event.state.record_count == fixture::kChannels &&
              record_bytes > kGatewayClientDispatchPayloadCapacity &&
              payload.data == runtime.large_record.base && runtime.large_record.committed == 256 * 1024 &&
              !runtime.large_record_lease,
          "oversized guild: worker commits only the 256 KiB the record needs");
    event.timestamp_ms = 13;
    const u32 ring_before = spsc_mailbox_payload_used(runtime.events);
    check(publish_event_payload(&client, &runtime, event, payload) && runtime.large_record_lease == 1 &&
              spsc_mailbox_payload_used(runtime.events) == ring_before && spsc_mailbox_size(runtime.events) == 1,
          "oversized guild: the record is handed over outside the 128 KiB ring");
    settle_large_record(&runtime);
    runtime.mailbox_deadline_ms = GetTickCount64();
    Slice<char> busy{};
    check(runtime.large_record.committed == 256 * 1024 && !acquire_large_record(&runtime, 256 * 1024, &busy),
          "oversized guild: the worker cannot reuse its storage before the consumer took the record");
    GatewayClientEvent popped_event{};
    const auto small = gateway_client_pop_event_payload(&client, &popped_event, {output, sizeof(output)});
    check(small.error == GatewayClientPopError::output_too_small && small.payload_bytes == record_bytes &&
              runtime.large_record_lease == 1 && spsc_mailbox_size(runtime.events) == 1,
          "oversized guild: a small consumer buffer leaves the record queued with its size");
    const auto popped =
        gateway_client_pop_event_payload(&client, &popped_event, {oversized_output, sizeof(oversized_output)});
    u32 cursor = 0, position = 0, channels = 0;
    GatewayClientGuildChannelRecord record;
    while (popped.ok() && gateway_client_event_next_guild_channel(popped_event, {oversized_output, popped.payload_bytes},
                                                                   &cursor, &position, &record))
        channels += record.channel.overwrite_count == fixture::kOverwrites;
    MEMORY_BASIC_INFORMATION region{};
    check(popped.ok() && popped.payload_bytes == record_bytes && popped_event.state.id == guild &&
              channels == fixture::kChannels && !runtime.large_record_lease && !runtime.large_record.committed &&
              spsc_mailbox_size(runtime.events) == 0 &&
              VirtualQuery(runtime.large_record.base, &region, sizeof(region)) && region.State == MEM_RESERVE,
          "oversized guild: the consumer copies the whole record and decommits the worker storage");
    // The ordinary scratch reports the overflow instead of dropping parts. The routes above overwrote the index.
    GatewayClientEvent limited{};
    ConstSlice<u8> limited_payload{};
    envelope.document = {};
    const auto old = gateway_client_route_dispatch(envelope, index, 64, scratch, {}, 1, &limited, &limited_payload);
    check(!old.ok() && old.payload_overflow && old.error == GatewayClientDispatchRouteError::payload_capacity,
          "oversized guild: the ordinary scratch reports an overflow the caller can retry");
    runtime.mailbox_deadline_ms = 0;
    reserved_bytes_release(&runtime.large_record);
    runtime.owner = nullptr;
    client.runtime = nullptr;
}

void failure_receipt(void (*check)(bool, const char*) noexcept) noexcept {
    for (u32 full = 0; full < 2; ++full) {
        runtime.stopping = false;
        runtime.failed = false;
        runtime.connection.socket = INVALID_SOCKET;
        runtime.failure_stage = GatewayClientFailureStage::session_event;
        runtime.session_error = GatewaySessionError::compression;
        runtime.compression_error = ZstdError::output_capacity;
        InterlockedExchange(&client.error, static_cast<LONG>(GatewayClientError::none));
        InterlockedExchange(&client.phase, static_cast<LONG>(GatewayClientPhase::ready));
        ResetEvent(client.notification_event);
        runtime.events.cancelled = 0;
        GatewayClientEvent queued{};
        queued.kind = GatewayClientEventKind::heartbeat_acknowledged;
        bool filled = true;
        if (full) for (u32 i = 0; i < kGatewayClientEventCapacity; ++i)
            filled = spsc_mailbox_push(&runtime.events, queued, {}).ok() && filled;
        fail_and_drain(&client, &runtime, GatewayClientError::session, 0);
        GatewayClientEvent receipt{};
        bool matching = true;
        const u32 expected = full ? kGatewayClientEventCapacity : 1;
        for (u32 i = 0; i < expected; ++i) {
            const auto popped = spsc_mailbox_pop(&runtime.events, &receipt, {output, sizeof(output)});
            matching = matching && popped.ok() && !popped.payload_bytes && (full ?
                receipt.kind == GatewayClientEventKind::heartbeat_acknowledged :
                receipt.kind == GatewayClientEventKind::failed && receipt.failure_stage == GatewayClientFailureStage::session_event &&
                receipt.session_error == GatewaySessionError::compression && receipt.compression_error == ZstdError::output_capacity);
        }
        check(filled && matching && load_phase(&client) == GatewayClientPhase::failed &&
            load_error(&client) == GatewayClientError::session &&
            WaitForSingleObject(client.notification_event, 0) == WAIT_OBJECT_0 &&
            spsc_mailbox_pop(&runtime.events, &receipt, {output, sizeof(output)}).error == SpscMailboxError::empty,
            "Gateway terminal status retains categorical receipt or full FIFO and wakes consumer after failure publication");
    }
    runtime.stopping = runtime.failed = false;
    runtime.events.cancelled = 0;
}

struct SpaceProducer {
    GatewayClientEvent event;
    bool published;
};
DWORD WINAPI blocked_producer(void* opaque) noexcept {
    auto& task = *static_cast<SpaceProducer*>(opaque);
    task.published = publish_event_payload(&client, &runtime, task.event, {});
    return 0;
}
// A drain costs the consumer no kernel call per record and leaves no stale wake, yet a producer blocked
// on a full mailbox is still woken by the first pop that frees room.
void mailbox_wakeups(void (*check)(bool, const char*) noexcept) noexcept {
    client.runtime = &runtime;
    secure_clear_bytes(&runtime.events, sizeof(runtime.events));
    runtime.notify_pending = false;
    ResetEvent(client.notification_event);
    ResetEvent(runtime.mailbox_space);
    runtime.events.cancelled = 0;
    runtime.mailbox_deadline_ms = GetTickCount64() + 10'000;
    GatewayClientEvent event{};
    event.kind = GatewayClientEventKind::heartbeat_acknowledged;
    bool published = true;
    for (u32 i = 0; i < 16; ++i) published = publish_event_payload(&client, &runtime, event, {}) && published;
    notify_consumer(&client, &runtime);
    const bool woken = WaitForSingleObject(client.notification_event, 0) == WAIT_OBJECT_0;
    u32 popped = 0;
    for (;;) {
        const auto result = gateway_client_pop_event_payload(&client, &event, {output, sizeof(output)});
        if (!result.ok()) break;
        ++popped;
    }
    check(published && woken && popped == 16 &&
              WaitForSingleObject(client.notification_event, 0) == WAIT_TIMEOUT &&
              WaitForSingleObject(runtime.mailbox_space, 0) == WAIT_TIMEOUT,
          "Gateway drain that ends empty leaves no stale wake and signals no space nobody waits for");

    bool filled = true;
    for (u32 i = 0; i < kGatewayClientEventCapacity; ++i)
        filled = spsc_mailbox_push(&runtime.events, event, {}).ok() && filled;
    SpaceProducer task{event, false};
    const HANDLE thread = CreateThread(nullptr, 0, blocked_producer, &task, 0, nullptr);
    // The producer announces its wait before it blocks; the first pop must then signal space.
    bool announced = false;
    for (u32 i = 0; thread && !announced && i < 1000; ++i) {
        announced = ReadAcquire(&runtime.events.space_waiting) != 0;
        if (!announced) Sleep(1);
    }
    const auto freed = gateway_client_pop_event_payload(&client, &event, {output, sizeof(output)});
    const bool joined = thread && WaitForSingleObject(thread, 3000) == WAIT_OBJECT_0;
    if (thread && !joined) {
        gateway_mailbox_cancel(&runtime.events, runtime.mailbox_space);
        WaitForSingleObject(thread, 3000);
    }
    if (thread) CloseHandle(thread);
    check(filled && announced && freed.ok() && joined && task.published &&
              spsc_mailbox_size(runtime.events) == kGatewayClientEventCapacity &&
              !ReadAcquire(&runtime.events.space_waiting),
          "Gateway producer blocked on a full mailbox is woken by the consumer's first pop");
    while (gateway_client_pop_event_payload(&client, &event, {output, sizeof(output)}).ok()) {
    }
    runtime.events.cancelled = 0;
    ResetEvent(runtime.mailbox_space);
    ResetEvent(client.notification_event);
    runtime.notify_pending = false;
    runtime.mailbox_deadline_ms = 0;
    client.runtime = nullptr;
}

u32 index_growth_calls{};
bool counted_growth(void* context, u32 required, Slice<u32>* backed) noexcept {
    ++index_growth_calls;
    return grow_main_index(context, required, backed);
}
bool denied_growth(void*, u32, Slice<u32>*) noexcept {
    ++index_growth_calls;
    return false;
}

u32 dense_packet(u32 values, bool malformed, bool compressed) noexcept {
    ProtocolWriter writer{{json, sizeof(json)}, 0};
    if (!protocol_writer_append_literal(&writer, "{\"op\":0,\"t\":\"DENSE_PROBE\",\"s\":99,\"d\":[")) return 0;
    for (u32 i = 0; i < values; ++i) {
        if (i && !protocol_writer_append_byte(&writer, ',')) return 0;
        if (!protocol_writer_append_byte(&writer, '0')) return 0;
    }
    if (malformed ? !protocol_writer_append_literal(&writer, "]?}") :
                    !protocol_writer_append_literal(&writer, "]}")) return 0;
    u32 bytes = writer.used;
    if (compressed) {
        // The term in one raw block of a zstd frame (64 KiB window) that does not end.
        u8 term[2 * 4096 + 64];
        const auto packed = etf_from_json({reinterpret_cast<const char*>(json), bytes}, {term, sizeof(term)});
        if (!packed.ok()) return 0;
        const u8 frame[]{0x28, 0xb5, 0x2f, 0xfd, 0x00, 0x30};
        copy_bytes(output + 4, frame, sizeof(frame));
        const u32 block = packed.bytes << 3; // raw, not last
        output[10] = static_cast<u8>(block); output[11] = static_cast<u8>(block >> 8);
        output[12] = static_cast<u8>(block >> 16);
        copy_bytes(output + 13, term, packed.bytes);
        bytes = 9 + packed.bytes;
    } else {
        const u32 header = bytes > 65535 ? 10 : 4;
        copy_bytes(output + header, json, bytes);
    }
    output[0] = compressed ? 0x82 : 0x81;
    if (bytes > 65535) {
        output[1] = 127;
        for (u32 i = 0; i < 8; ++i) output[2 + i] = static_cast<u8>(static_cast<u64>(bytes) >> ((7 - i) * 8));
        return bytes + 10;
    }
    output[1] = 126;
    output[2] = static_cast<u8>(bytes >> 8); output[3] = static_cast<u8>(bytes);
    return bytes + 4;
}

bool index_session(GatewaySessionGrowIndex grow = counted_growth,
                   ZstdStreamDecoder* stream = nullptr, Slice<u8> stream_storage = {}) noexcept {
    const u8 key[kWebSocketClientKeyBytes]{};
    if (!gateway_session_initialize(&runtime.session, {runtime.session_input, kSessionInputBytes},
        {runtime.handshake_output, kMessageBytes}, main_index_view(&runtime), {key, sizeof(key)},
        kSessionInputBytes - 14, kMessageBytes, true, true, 7)) return false;
    runtime.session.grow_index = grow;
    runtime.session.grow_index_context = &runtime;
    if (stream && (!zstd_stream_initialize(stream, stream_storage, stream_storage.count, nullptr, nullptr) ||
        !gateway_session_enable_zstd_etf(&runtime.session, stream,
        {runtime.handshake_output + kMessageBytes, kHandshakeBytes - kMessageBytes}))) return false;
    runtime.session.opened = true;
    runtime.session.lifecycle.phase = GatewayLifecyclePhase::ready;
    runtime.mailbox_deadline_ms = 0;
    index_growth_calls = 0;
    return true;
}

bool fresh_index() noexcept {
    release_wiped_storage(&runtime.structural_scratch);
    return stable_storage_initialize(&runtime.structural_scratch, kStructuralCount,
        kInitialStructuralCount, sizeof(u32));
}

void release_message() noexcept {
    if (runtime.decoded_message.arena.base)
        SecureZeroMemory(runtime.decoded_message.arena.base, runtime.decoded_message.arena.committed);
    stable_storage_release(&runtime.decoded_message);
    if (runtime.zstd_storage.arena.base)
        SecureZeroMemory(runtime.zstd_storage.arena.base, runtime.zstd_storage.arena.committed);
    stable_storage_release(&runtime.zstd_storage);
}

// A reserve below the stream's initial storage also pins the stream storage.
bool growing_session(u32 reserve = kGatewaySessionMaximumDecodedMessageBytes) noexcept {
    release_message();
    runtime.stopping = false;
    runtime.mailbox_deadline_ms = 0;
    runtime.user = &growth_user;
    const u8 key[kWebSocketClientKeyBytes]{};
    const u32 stream_reserve = reserve < kZstdInitialStorageBytes ? kZstdInitialStorageBytes : kZstdStorageBytes;
    return fresh_index() && stable_storage_initialize(&runtime.decoded_message, reserve,
        kInitialDecodedMessageBytes, sizeof(u8)) &&
        stable_storage_initialize(&runtime.zstd_storage, stream_reserve, kZstdInitialStorageBytes, sizeof(u8)) &&
        initialize_session(&runtime, key);
}

// One zstd-stream message; `first` sends only its first bytes as an unfinished
// frame, and `rest` the remainder as the final continuation.
bool compressed_packet(ConstSlice<u8> bytes, u32 first = 0, bool rest = false) noexcept {
    if (!bytes.data || !bytes.count || bytes.count > sizeof(output) - 4) return false;
    const u32 part = first ? first : bytes.count;
    if (part > bytes.count) return false;
    output[0] = first ? 0x02 : rest ? 0x80 : 0x82;
    const u32 header = part <= 125 ? 2 : 4;
    if (header == 2) output[1] = static_cast<u8>(part);
    else {
        output[1] = 126;
        output[2] = static_cast<u8>(part >> 8);
        output[3] = static_cast<u8>(part);
    }
    copy_bytes(output + header, bytes.data, part);
    return gateway_session_push(&runtime.session, {output, part + header});
}

void decoded_storage(void (*check)(bool, const char*) noexcept) noexcept {
    check(growing_session(), "Gateway growing native session initializes actual shipping adapter");
    if (!runtime.decoded_message.arena.base) return;
    auto* base = runtime.decoded_message.arena.base;
    runtime.session.opened = true;
    runtime.session.lifecycle.phase = GatewayLifecyclePhase::awaiting_hello;
    check(compressed_packet({kGatewayGrowthHelloEtf, sizeof(kGatewayGrowthHelloEtf)}), "Gateway compressed HELLO accepted");
    auto received = gateway_session_next(&runtime.session, 0, GetTickCount64());
    check(received.kind == GatewaySessionEventKind::hello, "Gateway compressed HELLO decodes");
    runtime.session.lifecycle.phase = GatewayLifecyclePhase::awaiting_session;
    check(compressed_packet({kGatewayGrowthReadyEtf, sizeof(kGatewayGrowthReadyEtf)}, 17), "Gateway first READY compressed chunk accepted");
    check(gateway_session_next(&runtime.session, 0, GetTickCount64()).kind == GatewaySessionEventKind::need_input &&
        runtime.session.compressed_bytes == 17, "Gateway partial message waits without decoding or growing output");
    check(compressed_packet({kGatewayGrowthReadyEtf + 17, sizeof(kGatewayGrowthReadyEtf) - 17}, 0, true),
        "Gateway remaining READY compressed chunk accepted");
    received = gateway_session_next(&runtime.session, 0, GetTickCount64());
    check(received.kind == GatewaySessionEventKind::ready && received.envelope.data.source.bytes > 128 * 1024 &&
        runtime.decoded_message.arena.base == base && runtime.decoded_message.capacity >= kGatewayGrowthReadyOutputBytes &&
        runtime.decoded_message.capacity < 2 * kGatewayGrowthReadyOutputBytes &&
        runtime.structural_scratch.capacity == 128 * 1024 && !growth_user.zstd.failed && !runtime.session.compressed_bytes,
        "Gateway actual compressed READY expands beyond 128 KiB and scans large dense tail once with stable banks");
    const u32 committed = static_cast<u32>(runtime.decoded_message.arena.committed);
    check(compressed_packet({kGatewayGrowthFollowEtf, sizeof(kGatewayGrowthFollowEtf)}), "Gateway dictionary continuation frame accepted");
    received = gateway_session_next(&runtime.session, 0, GetTickCount64());
    check(received.kind == GatewaySessionEventKind::dispatch && received.envelope.sequence == 12 &&
        runtime.decoded_message.arena.committed == committed && !growth_user.zstd.failed,
        "Gateway stream continuation keeps the window and the message backing high-water mark");
    check(stable_storage_grow(&runtime.decoded_message, 2 * 1024 * 1024) &&
              stable_storage_grow(&runtime.ready_record_index, 64 * 1024),
          "Gateway banks grow past the trim threshold");
    runtime.session.message_storage = decoded_message_view(&runtime);
    trim_message_banks(&runtime);
    check(runtime.decoded_message.arena.committed == kRetainedDecodedMessageBytes &&
              runtime.session.message_storage.data == base &&
              runtime.session.message_storage.count == kRetainedDecodedMessageBytes &&
              runtime.ready_record_index.arena.committed == kInitialStructuralCount * sizeof(u32),
          "Gateway returns decoded and READY record pages past the threshold between events");
    for (u32 mode = 0; mode < 3; ++mode) {
        check(growing_session(mode == 2 ? 4096 : kGatewaySessionMaximumDecodedMessageBytes), "Gateway failed growth owner initializes");
        runtime.session.opened = true;
        runtime.session.lifecycle.phase = GatewayLifecyclePhase::ready;
        runtime.session.lifecycle.has_sequence = true;
        runtime.session.lifecycle.last_sequence = 7;
        check(compressed_packet({kGatewayGrowthBoundEtf, sizeof(kGatewayGrowthBoundEtf)}), "Gateway growth boundary failure frame accepted");
        if (mode == 0) runtime.events.cancelled = 1;
        if (mode == 1) runtime.mailbox_deadline_ms = GetTickCount64();
        received = gateway_session_next(&runtime.session, 0, GetTickCount64());
        runtime.events.cancelled = 0;
        runtime.mailbox_deadline_ms = 0;
        check(received.kind == GatewaySessionEventKind::error && received.error == GatewaySessionError::compression &&
            received.zstd_error == ZstdError::output_capacity && growth_user.zstd.failed &&
            runtime.decoded_message.arena.committed == 4096 && runtime.session.lifecycle.last_sequence == 7,
            "Gateway cancellation deadline or denied reserve fails at write boundary without dispatch or checkpoint mutation");
    }
    for (u32 excess = 0; excess < 2; ++excess) {
        check(growing_session(), "Gateway structural maximum native session initializes");
        runtime.session.opened = true;
        runtime.session.lifecycle.phase = GatewayLifecyclePhase::ready;
        runtime.session.lifecycle.has_sequence = true;
        runtime.session.lifecycle.last_sequence = 7;
        const ConstSlice<u8> bytes = excess ? ConstSlice<u8>{kGatewayGrowthExcessIndexEtf, sizeof(kGatewayGrowthExcessIndexEtf)} :
            ConstSlice<u8>{kGatewayGrowthExactIndexEtf, sizeof(kGatewayGrowthExactIndexEtf)};
        check(compressed_packet(bytes), "Gateway compressed structural boundary frame accepted within wire bound");
        received = gateway_session_next(&runtime.session, 0, GetTickCount64());
        // Past 1M offsets the index doubles once more instead of failing.
        const u32 capacity = excess ? 2 * 1024 * 1024 : 1024 * 1024;
        check(runtime.structural_scratch.capacity == capacity &&
            runtime.structural_scratch.arena.committed == capacity * sizeof(u32) && !growth_user.zstd.failed &&
            received.kind == GatewaySessionEventKind::dispatch && runtime.session.lifecycle.last_sequence == 99,
            "Gateway 1M and 1M+1 offset frames both dispatch, committing only the index each needs");
    }
    clear_user_transport(&runtime);
    bool wiped = true;
    for (u32 i = 0; wiped && i < runtime.decoded_message.arena.committed; ++i)
        wiped = runtime.decoded_message.arena.base[i] == 0;
    for (u32 i = 0; wiped && i < runtime.zstd_storage.arena.committed; ++i)
        wiped = runtime.zstd_storage.arena.base[i] == 0;
    check(wiped && !growth_user.zstd.initialized, "Gateway reconnect clears committed decoded bytes and the stream window");
    release_message();
    runtime.user = nullptr;
    check(fresh_index(), "Gateway decoded fixtures restore index baseline");
}

void index_storage(void (*check)(bool, const char*) noexcept) noexcept {
    u32 bytes = dense_packet(4096, false, false);
    check(bytes && index_session(), "Gateway grow/rescan fixture initializes");
    const auto* base = main_index_view(&runtime).data;
    check(gateway_session_push(&runtime.session, {output, bytes}), "Gateway dense frame is accepted once");
    const auto dense = gateway_session_next(&runtime.session, 0, GetTickCount64());
    check(dense.kind == GatewaySessionEventKind::dispatch && dense.envelope.sequence == 99 &&
        runtime.session.lifecycle.last_sequence == 99 &&
        main_index_view(&runtime).data == base && runtime.structural_scratch.capacity == 8192 &&
        runtime.structural_scratch.arena.committed == 32768 &&
        gateway_session_next(&runtime.session, 0, GetTickCount64()).kind == GatewaySessionEventKind::need_input,
        "Gateway envelope grows only its stable index and dispatches the consumed frame once");
    bytes = dense_packet(4096, false, false);
    check(fresh_index() && index_session(denied_growth) && gateway_session_push(&runtime.session, {output, bytes}),
        "Gateway failed reserve fixture initializes");
    auto failed = gateway_session_next(&runtime.session, 0, GetTickCount64());
    check(failed.kind == GatewaySessionEventKind::error && index_growth_calls == 1 &&
        runtime.session.lifecycle.last_sequence == 7 && runtime.structural_scratch.capacity == 1024,
        "Gateway owner growth failure does not dispatch or mutate lifecycle sequence");
    runtime.json_scan_error = JsonScanError::none;
    check(failed.scan_error == JsonScanError::output_overflow &&
        fail_session_event(&runtime, failed) == PlaintextDrive::failed &&
        runtime.json_scan_error == JsonScanError::output_overflow,
        "Gateway envelope scan failures report the scan error to the client's diagnostics");
    check(index_session() && gateway_session_push(&runtime.session, {output, bytes}), "Gateway cancel growth fixture initializes");
    runtime.events.cancelled = 1;
    failed = gateway_session_next(&runtime.session, 0, GetTickCount64());
    runtime.events.cancelled = 0;
    check(failed.kind == GatewaySessionEventKind::error && index_growth_calls == 1 &&
        runtime.session.lifecycle.last_sequence == 7 && runtime.structural_scratch.capacity == 1024,
        "Gateway cancellation rejects growth before lifecycle dispatch");
    check(index_session() && gateway_session_push(&runtime.session, {output, bytes}), "Gateway expired growth fixture initializes");
    runtime.mailbox_deadline_ms = GetTickCount64();
    failed = gateway_session_next(&runtime.session, 0, GetTickCount64());
    runtime.mailbox_deadline_ms = 0;
    check(failed.kind == GatewaySessionEventKind::error && index_growth_calls == 1 &&
        runtime.session.lifecycle.last_sequence == 7 && runtime.structural_scratch.capacity == 1024,
        "Gateway growth retains one absolute owner deadline before dispatch");
    check(fresh_index() && index_session(), "Gateway malformed tail fixture initializes");
    bytes = dense_packet(4096, true, false);
    check(gateway_session_push(&runtime.session, {output, bytes}), "Gateway malformed dense frame accepted");
    failed = gateway_session_next(&runtime.session, 0, GetTickCount64());
    check(failed.kind == GatewaySessionEventKind::error && failed.gateway_error == GatewayDecodeError::invalid_json &&
        runtime.session.lifecycle.last_sequence == 7,
        "Gateway bounded growth reveals a malformed tail without dispatching its prefix");
    check(fresh_index() && index_session(), "Gateway expanded structural policy fixture initializes");
    bytes = dense_packet(40000, false, false);
    check(bytes && gateway_session_push(&runtime.session, {output, bytes}), "Gateway larger dense frame accepted within unchanged wire bound");
    const auto larger = gateway_session_next(&runtime.session, 0, GetTickCount64());
    check(larger.kind == GatewaySessionEventKind::dispatch &&
        runtime.structural_scratch.capacity == 65536 && runtime.structural_scratch.arena.committed == 256 * 1024 &&
        runtime.session.lifecycle.last_sequence == 99,
        "Gateway demand index accepts more than the old 32768-offset bound without eager maximum commit");
    check(fresh_index() && index_session(), "Gateway lexical error fixture initializes");
    constexpr auto control_json = utf8_literal("{\"op\":0,\"d\":\"\x01\"}");
    output[0] = 0x81; output[1] = static_cast<u8>(control_json.bytes);
    copy_bytes(output + 2, control_json.data, control_json.bytes);
    check(gateway_session_push(&runtime.session, {output, control_json.bytes + 2}), "Gateway lexical error frame accepted");
    failed = gateway_session_next(&runtime.session, 0, GetTickCount64());
    check(failed.kind == GatewaySessionEventKind::error && !index_growth_calls &&
        runtime.structural_scratch.capacity == 1024 && runtime.session.lifecycle.last_sequence == 7,
        "Gateway non-capacity scan errors do not request growth");
    static ZstdStreamDecoder stream{};
    static u8 stream_storage[kZstdMessageSlackBytes + 64 * 1024];
    check(fresh_index() && index_session(counted_growth, &stream, {stream_storage, sizeof(stream_storage)}),
        "Gateway persistent stream fixture initializes");
    bytes = dense_packet(4096, false, true);
    const u32 term_bytes = bytes - 13;
    check(bytes && gateway_session_push(&runtime.session, {output, bytes}), "Gateway one raw block is accepted");
    const auto inflated = gateway_session_next(&runtime.session, 0, GetTickCount64());
    check(inflated.kind == GatewaySessionEventKind::dispatch && index_growth_calls == 3 &&
        runtime.structural_scratch.capacity == 8192 &&
        !stream.failed && stream.position == term_bytes && stream.frame_output == term_bytes &&
        !runtime.session.compressed_bytes &&
        gateway_session_next(&runtime.session, 0, GetTickCount64()).kind == GatewaySessionEventKind::need_input,
        "Gateway index doubles while the transcoder writes it, and the message is not scanned again");
    zstd_stream_clear(&stream);
    check(fresh_index(), "Gateway demand index fixture returns to one-page baseline");
}

// A launch that starts with a stored token fast-connects first, with its own launch ID; every other identify is
// the normal one. One after an interactive sign-in (MaiCordWire password.jsonl:14,21,25: fast-connect, launch ID
// U3 against REST's U1) is the normal one with REST's launch ID. Before the launch's first session opened, the
// presence is the page's unknown.
void identify_sequence(void (*check)(bool, const char*) noexcept) noexcept {
    static GatewayUserRuntime user{};
    GatewayUserClientConfiguration configuration{};
    configuration.properties = GatewayUserProperties{
        utf8_literal("Windows"), utf8_literal("Discord Client"), utf8_literal("stable"), utf8_literal("1.0.9256"),
        utf8_literal("10.0.19045"), utf8_literal("x64"), utf8_literal("x64"), utf8_literal("en-US"),
        utf8_literal("00112233-4455-6677-8899-aabbccddeeff"), utf8_literal("Agent"), utf8_literal("42.9.0"),
        utf8_literal("19045"), 603738};
    store_user_configuration(&user, configuration);
    GatewayUserRuntime* const saved = runtime.user;
    runtime.user = &user;
    fast_connect_taken = 0;
    launch_presence = 0;
    constexpr auto head = utf8_literal(
        R"({"op":2,"d":{"token":"t","capabilities":1734653,"properties":{"os":"Windows","browser":"Discord Client","release_channel":"stable","client_version":"1.0.9256","os_version":"10.0.19045","os_version_is_release":true,"os_sdk_version":"19045","os_arch":"x64","app_arch":"x64","system_locale":"en-US","has_client_mods":false,"client_launch_id":")");
    constexpr auto tail = utf8_literal(
        R"(","browser_user_agent":"Agent","browser_version":"42.9.0","client_build_number":603738,"client_event_source":null,)");
    const auto text = [](u32 offset) noexcept { return reinterpret_cast<const char*>(runtime.gateway_payload) + offset; };
    const auto first = write_user_identify_command(&runtime, utf8_literal("t"));
    constexpr auto fast_end = utf8_literal(R"("is_fast_connect":true},"client_state":{"guild_versions":{}}}})");
    bool launch_id = true;
    for (u32 i = 0; i < 36; ++i) {
        const char c = text(head.bytes)[i];
        launch_id = launch_id && ((i == 8 || i == 13 || i == 18 || i == 23) ? c == '-' : ascii_is_hex_digit(c));
    }
    check(first.ok() && first.bytes == head.bytes + 36 + tail.bytes + fast_end.bytes &&
              bytes_equal(text(0), head.data, head.bytes) && launch_id && text(head.bytes)[14] == '4' &&
              !bytes_equal(text(head.bytes), "00112233-4455-6677-8899-aabbccddeeff", 36) &&
              bytes_equal(text(head.bytes + 36), tail.data, tail.bytes) &&
              bytes_equal(text(head.bytes + 36 + tail.bytes), fast_end.data, fast_end.bytes) &&
              runtime.identify_presence.status == GatewayUserStatus::unknown,
          "Gateway fast-connects a stored-token launch first, with its own launch ID");
    const u8 derived[]{0x0a, 0x03, 'a', 'b', 'c'};
    copy_bytes(user.qos_derived, derived, sizeof(derived));
    user.qos_derived_bytes = sizeof(derived);
    user.has_qos_derived = true;
    runtime.qos.has_upcoming = true;
    runtime.qos.upcoming = gateway_qos_payload(gateway_qos_foregrounded);
    const auto second = write_user_identify_command(&runtime, utf8_literal("t"));
    constexpr auto unknown_end = utf8_literal(
        R"("client_heartbeat_session_id":null,"is_fast_connect":false,"gateway_connect_reasons":"AppSkeleton"},"presence":{"status":"unknown","since":0,"activities":[],"afk":false},"compress":false,"client_state":{"guild_versions":{}},"qos_token":"CgIIARIFCgNhYmM="}})");
    check(second.ok() && second.bytes == head.bytes + 36 + tail.bytes + unknown_end.bytes &&
              bytes_equal(text(head.bytes), "00112233-4455-6677-8899-aabbccddeeff", 36) &&
              bytes_equal(text(head.bytes + 36 + tail.bytes), unknown_end.data, unknown_end.bytes),
          "Gateway later identifies are the normal one with the connect reasons, QoS token and the page's presence");
    // A launch that signed in interactively never fast-connects: its first identify is the normal one, with the
    // launch ID REST's super properties carry.
    fast_connect_taken = 0;
    gateway_user_launch_signed_in();
    const auto signed_in = write_user_identify_command(&runtime, utf8_literal("t"));
    check(signed_in.ok() && signed_in.bytes == second.bytes &&
              bytes_equal(text(head.bytes), "00112233-4455-6677-8899-aabbccddeeff", 36) &&
              bytes_equal(text(head.bytes + 36 + tail.bytes), unknown_end.data, unknown_end.bytes),
          "Gateway identifies a signed-in launch with the normal identify and REST's launch ID");
    // After a READY the page's presence store holds the status it settled on (a sign-out keeps it).
    note_launch_presence(GatewayUserStatus::online);
    const auto settled = write_user_identify_command(&runtime, utf8_literal("t"));
    constexpr auto online_end = utf8_literal(
        R"("client_heartbeat_session_id":null,"is_fast_connect":false,"gateway_connect_reasons":"AppSkeleton"},"presence":{"status":"online","since":0,"activities":[],"afk":false},"compress":false,"client_state":{"guild_versions":{}},"qos_token":"CgIIARIFCgNhYmM="}})");
    check(settled.ok() && bytes_equal(text(head.bytes + 36 + tail.bytes), online_end.data, online_end.bytes),
          "Gateway identifies after a READY of the launch with the presence it settled on");
    // A command write that failed part-way leaves no plaintext (the token) behind in the payload buffer.
    GatewayCommandWriteResult partial = second;
    partial.error = GatewayCommandError::output_too_small;
    const auto refused = send_control_command(&runtime, partial, SendPurpose::self_status);
    bool wiped = true;
    for (const u8 byte : runtime.gateway_payload) wiped = wiped && byte == 0;
    check(refused == OutboundDrive::failed && wiped, "Gateway wipes the payload buffer when a command write fails");
    SecureZeroMemory(runtime.gateway_payload, sizeof(runtime.gateway_payload));
    runtime.qos = {};
    runtime.user = saved;
    launch_presence = 0;
}

// After READY, as the desktop client's connection store commits on CONNECTION_OPEN (OfficialWire live captures):
// op 3 with the identify's presence unless it was plain Online, op 4 idle, op 3 with the settled presence when it
// differs, then (client_session_ready) op 41 and op 40.
GatewayLifecycleAction take_action() noexcept {
    const auto step = gateway_outbound_take(&runtime.outbound, 1);
    return step.state == GatewayOutboundState::action ? step.action : GatewayLifecycleAction::none;
}
void ready_outputs(void (*check)(bool, const char*) noexcept) noexcept {
    using A = GatewayLifecycleAction;
    const auto frame = [](const GatewayPresenceUpdate& presence, bool activities, Utf8View expected) noexcept {
        const auto written = write_self_presence(&runtime, presence, activities);
        return written.ok() && written.bytes == expected.bytes &&
               bytes_equal(runtime.gateway_payload, expected.data, written.bytes);
    };
    reset_value(&runtime.self_status);
    reset_value(&runtime.local_presence);
    gateway_outbound_reset(&runtime.outbound);
    launch_presence = 0;
    runtime.identify_presence = {0, GatewayUserStatus::unknown, false, false};
    queue_ready_outputs(&runtime);
    const A first[]{take_action(), take_action(), take_action(), take_action()};
    check(first[0] == A::send_identify_presence && first[1] == A::send_idle_voice_state &&
              first[2] == A::send_ready_presence && first[3] == A::none &&
              launch_presence_status() == GatewayUserStatus::online &&
              frame(runtime.identify_presence, false,
                    utf8_literal(R"({"op":3,"d":{"status":"unknown","since":0,"activities":[],"afk":false}})")) &&
              frame(ready_presence(&runtime), true,
                    utf8_literal(R"({"op":3,"d":{"status":"online","since":0,"activities":[],"afk":false}})")),
          "Gateway after the launch's first READY sends op 3 unknown, op 4, op 3 online");
    const auto idle = gateway_write_voice_state({0, 0, false, false, false, false}, 0,
                                                {runtime.gateway_payload, sizeof(runtime.gateway_payload)});
    constexpr char idle_voice[] =
        R"({"op":4,"d":{"guild_id":null,"channel_id":null,"self_mute":false,"self_deaf":false,"self_video":false,"flags":0}})";
    check(idle.ok() && idle.bytes == sizeof(idle_voice) - 1 &&
              bytes_equal(runtime.gateway_payload, idle_voice, idle.bytes),
          "Gateway idle voice state matches the desktop client's op 4");
    // An identify that already carried Online (a sign-in after a sign-out in the same launch): op 4 alone.
    runtime.identify_presence = {0, GatewayUserStatus::online, false, false};
    queue_ready_outputs(&runtime);
    check(take_action() == A::send_idle_voice_state && take_action() == A::none,
          "Gateway after a READY whose identify carried Online sends only op 4");
    // A saved Do Not Disturb that the identify already carried: op 3 dnd (not plain Online), op 4, nothing to
    // settle, and the owner's revision counts as held by the server.
    runtime.self_status.authoritative = true;
    runtime.self_status.revision = 3;
    runtime.self_status.desired = {0, GatewayUserStatus::dnd, false, false};
    runtime.identify_presence = runtime.self_status.desired;
    queue_ready_outputs(&runtime);
    check(take_action() == A::send_identify_presence && take_action() == A::send_idle_voice_state &&
              take_action() == A::none && runtime.self_status.transmitted_revision == 3 &&
              launch_presence_status() == GatewayUserStatus::dnd,
          "Gateway after a READY whose identify carried the saved status does not repeat it");
    reset_value(&runtime.self_status);
    gateway_outbound_reset(&runtime.outbound);
    SecureZeroMemory(runtime.gateway_payload, sizeof(runtime.gateway_payload));
    launch_presence = 0;
}

// A status that is not saved (issue 20): as the official client does, after READY the session holds Online,
// publishes Idle while the user is away and Online when the user is back. A local presence change bumps the
// owner's revision, as gateway_client_local_presence does.
void unsaved_presence(void (*check)(bool, const char*) noexcept) noexcept {
    using A = GatewayLifecycleAction;
    const auto frame = [](const GatewayPresenceUpdate& presence, Utf8View expected) noexcept {
        const auto written = write_self_presence(&runtime, presence, true);
        return written.ok() && written.bytes == expected.bytes &&
               bytes_equal(runtime.gateway_payload, expected.data, written.bytes);
    };
    const auto sent = []() noexcept {
        gateway_self_status_admit(&runtime.self_status, runtime.self_status.revision, 1);
        gateway_self_status_complete(&runtime.self_status);
    };
    reset_value(&runtime.self_status);
    reset_value(&runtime.local_presence);
    gateway_outbound_reset(&runtime.outbound);
    launch_presence = 0;
    // The account module's identify configuration seeds Invisible until saved settings arrive.
    gateway_self_status_initialize(&runtime.self_status, 7, {0, GatewayUserStatus::invisible, false, false});
    gateway_self_status_bind(&runtime.self_status, 9);
    runtime.identify_presence = {0, GatewayUserStatus::online, false, false};
    queue_ready_outputs(&runtime);
    check(take_action() == A::send_idle_voice_state && take_action() == A::none && !gateway_self_status_pending(runtime.self_status),
          "Gateway without a saved status holds the Online its identify carried after READY");
    runtime.local_presence.idle = true;
    runtime.local_presence.idle_since_ms = 1234;
    ++runtime.self_status.revision;
    check(gateway_self_status_pending(runtime.self_status) &&
              frame(ready_presence(&runtime),
                    utf8_literal(R"({"op":3,"d":{"status":"idle","since":1234,"activities":[],"afk":true}})")),
          "Gateway without a saved status publishes Idle while the user is away");
    sent();
    const bool held = !gateway_self_status_pending(runtime.self_status);
    reset_value(&runtime.local_presence);
    ++runtime.self_status.revision;
    check(held && gateway_self_status_pending(runtime.self_status) &&
              frame(ready_presence(&runtime),
                    utf8_literal(R"({"op":3,"d":{"status":"online","since":0,"activities":[],"afk":false}})")),
          "Gateway without a saved status publishes Online when the user is back");
    sent();
    // A READY whose identify did not carry Online sends the settled Online and counts it as held once sent.
    gateway_self_status_reset_connection(&runtime.self_status);
    runtime.identify_presence = {0, GatewayUserStatus::unknown, false, false};
    queue_ready_outputs(&runtime);
    const bool settles = take_action() == A::send_identify_presence && take_action() == A::send_idle_voice_state &&
                         take_action() == A::send_ready_presence && gateway_self_status_pending(runtime.self_status);
    sent();
    check(settles && !gateway_self_status_pending(runtime.self_status),
          "Gateway without a saved status counts the settled Online of READY as held once sent");
    reset_value(&runtime.self_status);
    gateway_outbound_reset(&runtime.outbound);
    SecureZeroMemory(runtime.gateway_payload, sizeof(runtime.gateway_payload));
    launch_presence = 0;
}

// The user changes the password: the REST response hands the new token to the account (replace_credential), then the
// old connection closes with 4004. The account keeps the session and restarts the Gateway, whose fresh IDENTIFY
// sends the new token. Only a 4004 for the new token ends the session.
void password_change_close(void (*check)(bool, const char*) noexcept) noexcept {
    static GatewayUserRuntime user{};
    static UserAccountCoordinator account;
    reset_value(&account);
    GatewayUserRuntime* const saved = runtime.user;
    runtime.user = &user;
    account.gateway.runtime = &runtime;
    account.state.phase = UserAccountCoordinatorPhase::running;
    constexpr u8 old_token[] = {'o', 'l', 'd', '.', 't'};
    const bool held = secure_buffer_initialize(&runtime.credential, sizeof(old_token)).ok() &&
                      secure_buffer_assign(&runtime.credential, {old_token, sizeof(old_token)}).ok();
    constexpr Utf8View new_token = utf8_literal("new.token");
    const bool replaced = user_account_coordinator_replace_credential(
        &account, {reinterpret_cast<const u8*>(new_token.data), new_token.bytes});
    // The worker stops on the old connection's 4004 (gateway_classify_close) and reports it.
    account.gateway.close_code = 4004;
    account.gateway.error = static_cast<LONG>(GatewayClientError::session);
    account.gateway.phase = static_cast<LONG>(GatewayClientPhase::failed);
    const UserAccountCoordinatorResult after = user_account_coordinator_pump(&account, 1'000);
    // The restart takes the profile back from the stopped worker, which adopts the replacement first.
    gateway_adopt_replacement_credential(&runtime);
    const auto view = secure_buffer_view(runtime.credential);
    const bool identifies_with_new = view.count == new_token.bytes && bytes_equal(view.data, new_token.data, view.count);
    check(held && replaced && after.ok() && after.phase == UserAccountCoordinatorPhase::running &&
              user_account_coordinator_gateway_restart_due(&account, 1'000) && identifies_with_new,
          "a 4004 for the token a password change replaced restarts the Gateway with the new token, no sign-out");
    SecureBuffer taken{};
    gateway_client_take_refreshed_credential(&account.gateway, &taken);
    secure_buffer_release(&taken);
    secure_buffer_release(&runtime.credential);
    account.gateway.runtime = nullptr;
    runtime.user = saved;
}

// READY's auth_token (AUTH_TOKEN_REFRESH) becomes the worker's credential and waits once for the owner; an
// unchanged or malformed one changes nothing.
void token_refresh(void (*check)(bool, const char*) noexcept) noexcept {
    static GatewayUserRuntime user{};
    GatewayUserRuntime* const saved = runtime.user;
    runtime.user = &user;
    client.runtime = &runtime;
    constexpr u8 old_token[] = {'o', 'l', 'd', '.', 't'};
    const bool held = secure_buffer_initialize(&runtime.credential, sizeof(old_token)).ok() &&
                      secure_buffer_assign(&runtime.credential, {old_token, sizeof(old_token)}).ok();
    const auto token_is = [](const SecureBuffer& buffer, Utf8View expected) noexcept {
        const auto view = secure_buffer_view(buffer);
        return view.count == expected.bytes && bytes_equal(view.data, expected.data, view.count);
    };
    SecureBuffer taken{};
    adopt_refreshed_token(&client, &runtime, {utf8_literal("\"old.t\""), 0, JsonValueKind::string});
    adopt_refreshed_token(&client, &runtime, {utf8_literal("\"bad token\""), 0, JsonValueKind::string});
    adopt_refreshed_token(&client, &runtime, {utf8_literal("12"), 0, JsonValueKind::number});
    adopt_refreshed_token(&client, &runtime, {});
    check(held && token_is(runtime.credential, utf8_literal("old.t")) &&
              !gateway_client_take_refreshed_credential(&client, &taken),
          "Gateway keeps its token when READY carries none, the same one or a malformed one");
    adopt_refreshed_token(&client, &runtime, {utf8_literal("\"new.token\""), 0, JsonValueKind::string});
    const bool first = gateway_client_take_refreshed_credential(&client, &taken);
    SecureBuffer again{};
    check(token_is(runtime.credential, utf8_literal("new.token")) && runtime.credential.data && first &&
              token_is(taken, utf8_literal("new.token")) && !gateway_client_take_refreshed_credential(&client, &again),
          "Gateway adopts READY's refreshed token and hands it to the owner once");
    secure_buffer_release(&taken);
    secure_buffer_release(&runtime.credential);
    client.runtime = nullptr;
    runtime.user = saved;
}

// AUTH_SESSION_CHANGE replaces the session hash READY gave the settings store.
void auth_session_change(void (*check)(bool, const char*) noexcept) noexcept {
    client.runtime = &runtime;
    secure_clear_bytes(&runtime.events, sizeof(runtime.events));
    GatewayEnvelope envelope{};
    envelope.data = {utf8_literal(R"({"auth_session_id_hash":"abc="})"), 0, JsonValueKind::object};
    envelope.sequence = 4;
    envelope.has_sequence = true;
    u32 index[16];
    publish_auth_session_change(&client, &runtime, envelope, {index, 16}, 10);
    GatewayClientEvent event{};
    const auto popped = spsc_mailbox_pop(&runtime.events, &event, {output, sizeof(output)});
    static UserSettingsStore store{};
    const ConstSlice<u8> payload{output, popped.payload_bytes};
    check(popped.ok() && event.dispatch_kind == GatewayClientDispatchKind::user_settings &&
              user_settings_proto_partial(payload) && user_settings_store_apply(&store, payload, true) &&
              store.session_hash_bytes == 4 && bytes_equal(store.session_hash, "abc=", 4),
          "Gateway AUTH_SESSION_CHANGE updates the stored session hash");
    secure_clear_bytes(&runtime.events, sizeof(runtime.events));
    client.runtime = nullptr;
}

// A USER_SETTINGS_PROTO_UPDATE of type 2 reaches the app, which reads the groups it carries, so a change on another
// device costs no GET. On master the update only advanced a counter, and each feature then fetched
// settings-proto/2 whole.
void frecency_settings_update(void (*check)(bool, const char*) noexcept) noexcept {
    client.runtime = &runtime;
    secure_clear_bytes(&runtime.events, sizeof(runtime.events));
    GatewayEnvelope envelope{};
    envelope.sequence = 5;
    envelope.has_sequence = true;
    const auto dispatch = [&](Utf8View text) noexcept {
        SelfSettingsJson parsed{};
        if (self_settings_json(text, &parsed))
            settings_stores_dispatch(&client, &runtime, parsed, envelope, 10);
        GatewayClientEvent event{};
        const auto popped = spsc_mailbox_pop(&runtime.events, &event, {output, sizeof(output)});
        return popped.ok() && event.dispatch_kind == GatewayClientDispatchKind::frecency_settings
                   ? ConstSlice<u8>{output, popped.payload_bytes}
                   : ConstSlice<u8>{};
    };
    // Both land in the same output buffer: each is checked before the next.
    const auto partial = dispatch(utf8_literal(R"({"settings":{"type":2,"proto":"CgIYBxIAGgA="},"partial":true})"));
    const bool partial_ok = partial.count == 13 && bytes_equal(partial.data, "CgIYBxIAGgA=", 12) && partial[12] == 1;
    const auto full = dispatch(utf8_literal(R"({"settings":{"type":2,"proto":"GgA="},"partial":false})"));
    check(partial_ok && full.count == 5 && bytes_equal(full.data, "GgA=", 4) && !full[4],
          "Gateway hands a type 2 settings update to the app: its text and whether it is partial");
    constexpr Utf8View dropped[]{
        utf8_literal(R"({"settings":{"type":2,"proto":7},"partial":true})"),
        utf8_literal(R"({"settings":{"type":2},"partial":true})"),
        utf8_literal(R"({"settings":{"type":2,"type":2,"proto":"EgA="},"partial":true})"),
        utf8_literal(R"({"settings":{"type":"2","proto":"EgA="},"partial":true})"),
        utf8_literal(R"({"settings":{"proto":"EgA="},"partial":true})"),
        utf8_literal(R"({"type":2,"proto":"EgA=","partial":true})"),
        utf8_literal(R"({"settings":{"type":3,"proto":"EgA="},"partial":true})")};
    bool none = true;
    for (const auto text : dropped) none = !dispatch(text).data && none;
    check(none, "Gateway drops malformed settings updates and other types");
    secure_clear_bytes(&runtime.events, sizeof(runtime.events));
    client.runtime = nullptr;
}

// After an invalid session the UI re-requests the subscriptions it already holds: the same request keeps its
// revision, so each is sent once on the new session (MaiCordWire reconnect.jsonl:125-147).
GatewayGuildSubscription viewport_subscription(u64 guild, u64 channel) noexcept {
    GatewayGuildSubscription frame{};
    frame.guild_id = guild;
    frame.channel_id = channel;
    frame.range_count = 1;
    frame.ranges[0] = {0, 99};
    frame.typing = frame.activities = frame.threads = true;
    return frame;
}
void subscription_once(void (*check)(bool, const char*) noexcept) noexcept {
    client.runtime = &runtime;
    client.worker.thread = reinterpret_cast<HANDLE>(1);
    runtime.stopping = runtime.failed = false;
    GatewayGuildSubscription viewport = viewport_subscription(8, 80);
    GatewayGuildSubscription members{};
    members.guild_id = 8;
    members.omit_channel_ranges = members.omit_features = members.members_present = true;
    members.member_count = 1;
    members.members[0] = 13;
    gateway_client_subscribe_guild_members(&client, viewport);
    gateway_client_subscribe_guild_members(&client, members);
    const u32 viewport_revision = runtime.subscription_revision, members_revision = runtime.members_revision;
    gateway_client_subscribe_guild_members(&client, viewport);
    gateway_client_subscribe_guild_members(&client, members);
    const bool kept = runtime.subscription_revision == viewport_revision && runtime.members_revision == members_revision;
    members.member_count = 2;
    members.members[1] = 14;
    gateway_client_subscribe_guild_members(&client, members);
    check(viewport_revision && members_revision && kept && runtime.members_revision != members_revision,
          "Gateway sends a repeated subscription request once and a changed one again");
    // The frames on the wire carry only what changed, as the desktop client's subscription store sends them.
    runtime.sent_guild_count = 0;
    reset_value(&runtime.thread_subscription_owner);
    const auto written = [](GatewayGuildSubscription frame, const char* label, Utf8View expected,
                            void (*check)(bool, const char*) noexcept) noexcept {
        GatewayClientRuntime::SentGuildSubscription* sent = nullptr;
        u64 ranges = 0;
        const bool needed = shape_guild_subscription(&runtime, &frame, &sent, &ranges);
        const auto bytes = needed ? gateway_write_guild_subscriptions_bulk(
                                        frame, {runtime.gateway_payload, sizeof(runtime.gateway_payload)})
                                  : GatewayCommandWriteResult{};
        if (needed) note_guild_subscription(&runtime, sent, frame.guild_id, ranges);
        check(expected.bytes ? bytes.ok() && bytes.bytes == expected.bytes &&
                                   bytes_equal(runtime.gateway_payload, expected.data, expected.bytes) &&
                                   op37_schema_valid(runtime.gateway_payload, bytes.bytes)
                             : !needed,
              label);
    };
    viewport.thread_member_lists_present = true;
    written(viewport, "Gateway op 37 opens a guild with its features and member list ranges, no empty thread list",
            utf8_literal(R"({"op":37,"d":{"subscriptions":{"8":{"typing":true,"activities":true,"threads":true,"channels":{"80":[[0,99]]}}}}})"),
            check);
    written(viewport, "Gateway op 37 does not repeat a guild frame the server already holds", {}, check);
    GatewayGuildSubscription second = viewport;
    second.channel_id = 81;
    second.channel_count = 1;
    second.channels[0] = {80, {{0, 99}}, 1};
    written(second, "Gateway op 37 sends a changed member list without the guild's features again",
            utf8_literal(R"({"op":37,"d":{"subscriptions":{"8":{"channels":{"81":[[0,99]],"80":[[0,99]]}}}}})"),
            check);
    // The server keeps each guild's followed users: a return to a guild with the same users needs no members frame.
    GatewayGuildSubscription followed{};
    followed.guild_id = 8;
    followed.omit_channel_ranges = followed.omit_features = followed.members_present = true;
    followed.member_count = 2;
    followed.members[0] = 13;
    followed.members[1] = 14;
    note_members(&runtime, followed, 1);
    GatewayGuildSubscription other = followed;
    other.guild_id = 9;
    other.member_count = 1;
    note_members(&runtime, other, 2);
    GatewayGuildSubscription back = followed;
    back.members[0] = 14;
    back.members[1] = 13;
    GatewayGuildSubscription more = followed;
    more.member_count = 3;
    more.members[2] = 15;
    check(members_held(&runtime, back) && !members_held(&runtime, more) && !members_held(&runtime, other),
          "Gateway op 37 sends no members frame for a guild the server already follows those users in");
    runtime.sent_guild_count = 0;
    check(!members_held(&runtime, back), "Gateway op 37 sends a guild's members again in a new session");
    client.worker.thread = nullptr;
    client.runtime = nullptr;
}

// A RESUME of an account image's session (another process's): the server still holds that process's member list
// ranges and sends a SYNC only for ranges it does not hold, so the guild's first ranges in this process go after a
// frame that withdraws them. The fake server here holds #70's [0,99] from before the restart.
void inherited_member_lists(void (*check)(bool, const char*) noexcept) noexcept {
    struct FakeServer {
        GatewayChannelSubscription held[kGatewayGuildSubscriptionMaximumChannels];
        u32 count, syncs;
        bool holds(u64 channel, GatewayMemberSubscriptionRange range) const noexcept {
            for (u32 c = 0; c < count; ++c)
                for (u32 r = 0; held[c].channel_id == channel && r < held[c].range_count; ++r)
                    if (held[c].ranges[r].first == range.first && held[c].ranges[r].last == range.last)
                        return true;
            return false;
        }
        // An op 37 channels map replaces the guild's; a range it did not hold gets a SYNC.
        void apply(const GatewayGuildSubscription& frame) noexcept {
            if (frame.omit_channel_ranges) return;
            GatewayChannelSubscription next[kGatewayGuildSubscriptionMaximumChannels]{};
            u32 next_count = 0;
            if (frame.channel_id) {
                next[next_count++] = {frame.channel_id, {}, frame.range_count};
                for (u32 r = 0; r < frame.range_count; ++r) next[0].ranges[r] = frame.ranges[r];
                for (u32 c = 0; c < frame.channel_count; ++c) next[next_count++] = frame.channels[c];
            }
            for (u32 c = 0; c < next_count; ++c)
                for (u32 r = 0; r < next[c].range_count; ++r)
                    syncs += !holds(next[c].channel_id, next[c].ranges[r]);
            count = next_count;
            for (u32 c = 0; c < next_count; ++c) held[c] = next[c];
        }
    };
    // As drive_guild_subscription: shape, the withdraw that goes first, the write, the record. The desired frame
    // stays desired after a withdraw (its revision is not the one sent), so the next drive sends it.
    u8 frames[2][256]{};
    u32 frame_bytes[2]{};
    const auto drive = [&](FakeServer& server, GatewayGuildSubscription desired) noexcept {
        u32 sent_frames = 0;
        for (u32 attempt = 0; attempt < 3; ++attempt) {
            GatewayGuildSubscription frame = desired;
            GatewayClientRuntime::SentGuildSubscription* sent = nullptr;
            u64 ranges = 0;
            if (!shape_guild_subscription(&runtime, &frame, &sent, &ranges)) break;
            const bool withdraw = withdraw_inherited_channels(&runtime, &frame, &ranges);
            const auto bytes =
                gateway_write_guild_subscriptions_bulk(frame, {runtime.gateway_payload, sizeof(runtime.gateway_payload)});
            if (!bytes.ok() || bytes.bytes > sizeof(frames[0])) break;
            if (sent_frames < 2) {
                copy_bytes(frames[sent_frames], runtime.gateway_payload, bytes.bytes);
                frame_bytes[sent_frames] = bytes.bytes;
            }
            ++sent_frames;
            server.apply(frame);
            note_guild_subscription(&runtime, sent, frame.guild_id, ranges);
            if (!withdraw) break;
        }
        return sent_frames;
    };
    const auto frame_is = [&](u32 index, Utf8View expected) noexcept {
        return frame_bytes[index] == expected.bytes && bytes_equal(frames[index], expected.data, expected.bytes) &&
               op37_schema_valid(frames[index], frame_bytes[index]);
    };
    GatewayGuildSubscription viewport = viewport_subscription(7, 70);
    runtime.sent_guild_count = 0;
    reset_value(&runtime.thread_subscription_owner);
    // Before the fix's case: the process's own session (a READY) sends the ranges once; the server already holding
    // them from this very process is the desktop client's normal resume and needs nothing more.
    FakeServer fresh{};
    runtime.inherited_session = false;
    check(drive(fresh, viewport) == 1 && fresh.syncs == 1 &&
              frame_is(0, utf8_literal(R"({"op":37,"d":{"subscriptions":{"7":{"typing":true,"activities":true,"threads":true,"channels":{"70":[[0,99]]}}}}})")),
          "Gateway op 37 of the process's own session sends the member list ranges in one frame");
    // The image's session: one frame withdraws the ranges the old process held (an empty channels map, with the
    // guild's features), the next asks for them again, and the server syncs the list.
    runtime.sent_guild_count = 0;
    runtime.inherited_session = true;
    runtime.withdrawn_guild_count = 0;
    FakeServer inherited{};
    inherited.held[0] = {70, {{0, 99}}, 1};
    inherited.count = 1;
    check(drive(inherited, viewport) == 2 && inherited.syncs == 1 &&
              frame_is(0, utf8_literal(R"({"op":37,"d":{"subscriptions":{"7":{"typing":true,"activities":true,"threads":true,"channels":{}}}}})")) &&
              frame_is(1, utf8_literal(R"({"op":37,"d":{"subscriptions":{"7":{"channels":{"70":[[0,99]]}}}}})")),
          "Gateway op 37 after a RESUME of the image's session withdraws the guild's ranges, then the server syncs them");
    // A reconnect of the same session restates its frames: the guild's ranges were withdrawn once already.
    runtime.sent_guild_count = 0;
    const u32 syncs = inherited.syncs;
    check(drive(inherited, viewport) == 1 && inherited.syncs == syncs &&
              frame_is(0, utf8_literal(R"({"op":37,"d":{"subscriptions":{"7":{"typing":true,"activities":true,"threads":true,"channels":{"70":[[0,99]]}}}}})")),
          "Gateway op 37 withdraws an inherited guild's ranges once a session");
    GatewayGuildSubscription other = viewport;
    other.guild_id = 8;
    other.channel_id = 80;
    FakeServer second{};
    second.held[0] = {80, {{0, 99}}, 1};
    second.count = 1;
    check(drive(second, other) == 2 && second.syncs == 1, "Gateway op 37 withdraws each inherited guild's ranges");
    runtime.inherited_session = false;
    runtime.withdrawn_guild_count = 0;
    runtime.sent_guild_count = 0;
    SecureZeroMemory(runtime.gateway_payload, sizeof(runtime.gateway_payload));
}

// The app in the background (Android: the activity stopped): op 37 frames empty every guild the server may hold
// subscriptions of for the session, and in front again the desired frame goes whole (features and ranges), so the
// server syncs the member list.
void background_subscriptions(void (*check)(bool, const char*) noexcept) noexcept {
    runtime.sent_guild_count = 0;
    runtime.held_guild_count = 0;
    reset_value(&runtime.thread_subscription_owner);
    GatewayGuildSubscription viewport = viewport_subscription(7, 70);
    const auto subscribe = [&](u64 guild) noexcept {
        GatewayGuildSubscription frame = viewport;
        frame.guild_id = guild;
        GatewayClientRuntime::SentGuildSubscription* sent = nullptr;
        u64 ranges = 0;
        shape_guild_subscription(&runtime, &frame, &sent, &ranges);
        note_guild_subscription(&runtime, sent, guild, ranges);
    };
    subscribe(7);
    subscribe(8);
    subscribe(7);
    hold_guild(&runtime, 9); // the followed users' frame
    check(runtime.held_guild_count == 3 && runtime.held_guilds[0] == 7 && runtime.held_guilds[1] == 8 &&
              runtime.held_guilds[2] == 9,
          "Gateway holds each guild an op 37 frame went to once");
    // A reconnect resumes the session: the server keeps its subscriptions, and so does the held list.
    reset_session_outputs(&runtime);
    check(runtime.sent_guild_count == 0 && runtime.held_guild_count == 3,
          "Gateway keeps the held guilds across a RESUME's reset of the sent frames");
    for (u64 guild = 100; guild < 120; ++guild) subscribe(guild);
    check(runtime.sent_guild_count == 16 && runtime.held_guild_count == 23,
          "Gateway holds the guilds past the sent record's 16");
    for (u64 guild = 200; guild < 300; ++guild) hold_guild(&runtime, guild);
    check(runtime.held_guild_count == 64, "Gateway holds at most 64 guilds");
    runtime.sent_members_guild = 9;
    runtime.sent_member_count = 1;
    runtime.thread_subscription_owner.sent_guild_id = 7;
    runtime.sent_subscription_revision = runtime.sent_members_revision = 3;
    // The held guilds are emptied: no frame goes, and the desired frames go whole in front again.
    const GatewayLifecyclePhase phase = runtime.session.lifecycle.phase;
    const SendPurpose purpose = runtime.send_purpose;
    runtime.session.lifecycle.phase = GatewayLifecyclePhase::ready;
    runtime.send_purpose = SendPurpose::none;
    runtime.background_cleared = false;
    runtime.held_guild_count = 0;
    const OutboundDrive emptied = drive_background_subscriptions(&runtime, 0);
    GatewayGuildSubscription frame = viewport;
    GatewayClientRuntime::SentGuildSubscription* sent = nullptr;
    u64 ranges = 0;
    check(emptied == OutboundDrive::idle && runtime.send_purpose == SendPurpose::none && runtime.background_cleared &&
              runtime.sent_subscription_revision == 0 && runtime.sent_members_revision == 0 &&
              runtime.sent_members_guild == 0 && runtime.sent_member_count == 0 &&
              runtime.thread_subscription_owner.sent_guild_id == 0 &&
              shape_guild_subscription(&runtime, &frame, &sent, &ranges) && !sent && !frame.omit_features &&
              !frame.omit_channel_ranges && frame.channel_id == 70,
          "Gateway in front again sends the desired op 37 whole after the background emptied the guilds");
    // One background frame's guilds at the widest snowflakes, one of them parking five channels at the last block,
    // fit the payload.
    u64 widest[kBackgroundFrameGuilds];
    for (u32 i = 0; i < kBackgroundFrameGuilds; ++i) widest[i] = ~0ull - i;
    GatewayParkedList parked{~0ull, 4'294'967'000u, kGatewayGuildSubscriptionMaximumChannels, {}};
    for (u32 i = 0; i < parked.channel_count; ++i) parked.channel_ids[i] = ~0ull - i;
    const auto widest_frame = gateway_write_guild_subscriptions_clear(
        widest, kBackgroundFrameGuilds, parked, {runtime.gateway_payload, sizeof(runtime.gateway_payload)});
    check(widest_frame.ok() && op37_schema_valid(runtime.gateway_payload, widest_frame.bytes),
          "Gateway background op 37 of a frame's most guilds fits its payload");
    runtime.session.lifecycle.phase = phase;
    runtime.send_purpose = purpose;
    runtime.background_cleared = false;
    reset_value(&runtime.thread_subscription_owner);
    runtime.sent_guild_count = 0;
    SecureZeroMemory(runtime.gateway_payload, sizeof(runtime.gateway_payload));
}

// An account switch parks the account it leaves: its stop closes with 4000, which keeps the session resumable
// (Userdoccers, Gateway "Initiating a Disconnect": 1000 and 1001 invalidate it), not with a sign-out's empty close
// frame. Switching back within the image's window offers the image's session to the first HELLO: it sends RESUME (op
// 6) with that session and sequence, marked inherited, so each guild's first op 37 withdraws the old ranges and the
// server syncs the member list again.
void switch_park_and_resume(void (*check)(bool, const char*) noexcept) noexcept {
    client.runtime = &runtime;
    runtime.failed = false;
    InterlockedExchange(&runtime.park, 0);
    const u32 sign_out = shutdown_close_code(&runtime);
    gateway_client_park(&client);
    const u32 parked = shutdown_close_code(&runtime);
    runtime.failed = true;
    const u32 failed = shutdown_close_code(&runtime);
    runtime.failed = false;
    InterlockedExchange(&runtime.park, 0);
    check(sign_out == kCloseWithoutCode && parked == 4000 && failed == kCloseWithoutFrame,
          "Gateway stop closes a switch's session with 4000, a sign-out's with an empty frame, a failed one with none");

    static GatewayUserRuntime user{};
    GatewayUserRuntime* const saved = runtime.user;
    runtime.user = &user;
    user.metadata.profile_id = 88;
    reset_value(&runtime.resume);
    runtime.inherited_session = false;
    runtime.withdrawn_guild_count = 3;
    const u64 saved_self = runtime.self_user_id;
    runtime.self_user_id = 0;
    reset_value(&runtime.session.lifecycle);
    GatewayResumeState session{};
    constexpr Utf8View id = utf8_literal("switch-back"), url = utf8_literal("wss://resume.discord.gg");
    copy_bytes(session.session_id, id.data, id.bytes);
    copy_bytes(session.resume_url, url.data, url.bytes);
    session.session_id_bytes = id.bytes;
    session.resume_url_bytes = url.bytes;
    session.sequence = 4242;
    session.valid = true;
    gateway_user_offer_resume(77, 5, session, 0);
    const bool foreign = adopt_offered_resume(&runtime);
    gateway_user_offer_resume(88, 6, session, 0);
    const bool adopted = adopt_offered_resume(&runtime);
    const GatewayLifecycle& lifecycle = runtime.session.lifecycle;
    check(!foreign && adopted && runtime.resume.valid && runtime.resume_user_id == 6 && runtime.resume_sequence == 4242 &&
              runtime.resume.session_id_bytes == id.bytes && bytes_equal(runtime.resume.session_id, id.data, id.bytes) &&
              lifecycle.attempting_resume && lifecycle.resume_available && lifecycle.last_sequence == 4242 &&
              runtime.inherited_session && runtime.withdrawn_guild_count == 0 && !adopt_offered_resume(&runtime),
          "Gateway's first HELLO after a switch back takes the account's own session, once, as an inherited one");
    check(runtime.self_user_id == 6, "Gateway's session after a switch back names its own user, as voice joins need");
    const auto resume = gateway_write_resume(
        {utf8_literal("t"), {runtime.resume.session_id, runtime.resume.session_id_bytes},
         static_cast<u64>(runtime.resume_sequence)},
        {runtime.gateway_payload, sizeof(runtime.gateway_payload)});
    constexpr auto op6 = utf8_literal(R"({"op":6,"d":{"token":"t","session_id":"switch-back","seq":4242}})");
    check(resume.ok() && resume.bytes == op6.bytes && bytes_equal(runtime.gateway_payload, op6.data, op6.bytes),
          "Gateway RESUME after a switch back carries the parked session and its sequence");
    GatewayGuildSubscription frame = viewport_subscription(7, 70);
    runtime.sent_guild_count = 0;
    reset_value(&runtime.thread_subscription_owner);
    GatewayClientRuntime::SentGuildSubscription* sent = nullptr;
    u64 ranges = 0;
    const bool withdraw = shape_guild_subscription(&runtime, &frame, &sent, &ranges) &&
                          withdraw_inherited_channels(&runtime, &frame, &ranges);
    const auto written =
        gateway_write_guild_subscriptions_bulk(frame, {runtime.gateway_payload, sizeof(runtime.gateway_payload)});
    constexpr auto empty = utf8_literal(
        R"({"op":37,"d":{"subscriptions":{"7":{"typing":true,"activities":true,"threads":true,"channels":{}}}}})");
    check(withdraw && written.ok() && written.bytes == empty.bytes &&
              bytes_equal(runtime.gateway_payload, empty.data, empty.bytes),
          "Gateway op 37 after a switch back withdraws the guild's old ranges so the server syncs the member list");
    runtime.user = saved;
    reset_value(&runtime.resume);
    reset_value(&runtime.session.lifecycle);
    runtime.resume_sequence = 0;
    runtime.resume_user_id = 0;
    runtime.self_user_id = saved_self;
    runtime.inherited_session = false;
    runtime.withdrawn_guild_count = 0;
    runtime.sent_guild_count = 0;
    SecureZeroMemory(runtime.gateway_payload, sizeof(runtime.gateway_payload));
    client.runtime = nullptr;
}

// A user volume from the UI thread changes only the wanted table. The worker step copies it into the playback that
// the render reads, so the audio thread never waits for the UI thread.
void user_audio_through_worker(void (*check)(bool, const char*) noexcept) noexcept {
    client.runtime = &runtime;
    const auto& playback = runtime.voice_receive.playback;
    const bool stored = gateway_client_voice_user_audio(&client, 11, 50, true) &&
                        gateway_client_voice_user_audio(&client, 22, 150, false) &&
                        !gateway_client_voice_user_audio(&client, 33, 201, false);
    const bool waits = stored && read_acquire(&runtime.users_pending) && !playback.user_count;
    apply_user_audio(&runtime);
    const bool applied = playback.user_count == 2 && playback.users[0].user_id == 11 &&
                         playback.users[0].gain_percent == 50 && playback.users[0].muted &&
                         playback.users[1].user_id == 22 && playback.users[1].gain_percent == 150 &&
                         !read_acquire(&runtime.users_pending);
    gateway_client_voice_user_audio(&client, 11, 100, false);
    const bool kept = playback.user_count == 2;
    apply_user_audio(&runtime);
    const bool removed = kept && playback.user_count == 1 && playback.users[0].user_id == 22;
    gateway_client_voice_user_audio(&client, 22, 100, false);
    apply_user_audio(&runtime);
    check(waits && applied && removed && !playback.user_count,
          "Gateway user volume: the UI thread writes the wanted table, the worker step gives it to the playback");
    client.runtime = nullptr;
}
} // namespace ready_probe
void test_gateway_ready_users(void (*check)(bool, const char*) noexcept) noexcept {
    using namespace ready_probe;
    if (!initialize()) { check(false, "ready user probe event"); return; }
    index_storage(check);
    decoded_storage(check);
    const u32 counts[]{0, 1, 63, 64, 65, 129};
    for (u32 count : counts)
        check(batch(ready_with_users(basic, count), count), "ready users preserve batch boundaries and record framing");
    check(batch(ready_with_users(escaped, 65), 65), "ready users preserve escaped identity across batches");
    check(batch(ready_with_users(rich_user(), 64), 64, true),
          "ready rich users retain maximum names and serialized appearance");
    constexpr auto invalid = utf8_literal("{\"id\":\"123\",\"username\":\"first\",\"username\":\"duplicate\"}");
    const auto append = [](Utf8View user, GatewayPayloadWriter* writer) noexcept {
        const auto scan = json_scan_structurals_avx1(user, main_index_view(&runtime));
        return gateway_append_user({user, {main_index_view(&runtime).data, scan.count}},
                                   {user, 0, JsonValueKind::object}, 64, writer);
    };
    char bytes[2048];
    GatewayPayloadWriter writer{{bytes, sizeof(bytes)}, 7};
    auto result = append(invalid, &writer);
    check(!result.ok() && writer.used == 7, "user parse errors do not append partial records");
    writer = {{bytes, 8}, 0};
    result = append(basic, &writer);
    check(result.error == GatewayClientDispatchRouteError::payload_capacity && writer.used == 0,
          "user output capacity failure is atomic");
    writer = {{bytes, sizeof(bytes)}, 0};
    result = gateway_append_user({}, {utf8_literal("\"123\""), 0, JsonValueKind::string}, 64, &writer, true);
    GatewayClientUserRecord record;
    const auto& [id_only, name, avatar, username, appearance] = record;
    u32 cursor = 0;
    check(result.ok() && gateway_client_user_record({reinterpret_cast<const u8*>(bytes), writer.used}, &cursor,
                                                    &record) &&
              id_only.id == 123 && !name.bytes && !username.bytes && !appearance.count && cursor == writer.used,
          "id-only users do not read unused appearance storage");
    worker_projection(check);
    private_call_roster(check);
    oversized_record(check);
    failure_receipt(check);
    mailbox_wakeups(check);
    identify_sequence(check);
    ready_outputs(check);
    unsaved_presence(check);
    token_refresh(check);
    password_change_close(check);
    auth_session_change(check);
    frecency_settings_update(check);
    subscription_once(check);
    inherited_member_lists(check);
    background_subscriptions(check);
    switch_park_and_resume(check);
    user_audio_through_worker(check);
    // As the desktop client: a drop without a close frame keeps the session but resumes against the main Gateway, not
    // the resume URL of READY, until the next READY.
    {
        static GatewayResumeState resume;
        reset_value(&resume);
        constexpr Utf8View session = utf8_literal("session"), url = utf8_literal("wss://resume.discord.gg");
        copy_bytes(resume.session_id, session.data, session.bytes);
        copy_bytes(resume.resume_url, url.data, url.bytes);
        resume.session_id_bytes = session.bytes;
        resume.resume_url_bytes = url.bytes;
        resume.valid = true;
        copy_value(&runtime.resume, resume);
        runtime.follows_resume_url = false;
        const bool parsed = gateway_endpoint_parse_with_policy(utf8_literal("wss://gateway.discord.gg"),
                                                               GatewayEndpointPolicy::user_v9_etf_zstd_stream,
                                                               &runtime.initial_endpoint) == GatewayEndpointError::none;
        const bool resume_host = select_gateway_endpoint(&runtime) && runtime.endpoint.host_wide[0] == L'r';
        client.runtime = &runtime;
        runtime.owner = &client;
        const bool dropped = schedule_backoff_reconnect(&client, &runtime, 1'000);
        const bool main_host = select_gateway_endpoint(&runtime) && runtime.endpoint.host_wide[0] == L'g';
        check(parsed && resume_host && dropped && runtime.resume.valid && main_host,
              "gateway drop without a close frame resumes against the main Gateway");
        GatewayClientEvent drained{};
        while (spsc_mailbox_pop(&runtime.events, &drained, {output, sizeof(output)}).ok()) {
        }
        runtime.reconnecting = false;
        runtime.owner = nullptr;
        client.runtime = nullptr;
    }
    release();
    check(!runtime.structural_scratch.arena.base && !runtime.structural_scratch.capacity &&
        !runtime.structural_scratch.reserved_capacity, "Gateway index teardown releases and clears the owner descriptor");
}
} // namespace maicord
