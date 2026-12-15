#include "maicord/app/gateway/client_dispatch.hpp"
#include "maicord/app/gateway/client_event.hpp"
#include "maicord/app/gateway/voice_control.hpp"
#include "maicord/app/voice/connection.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/protocol/guild/stage_channel.hpp"
#include "maicord/core/win32_kernel.hpp"

// Stage channels: gateway fixtures (stage instances, suppress and
// request_to_speak), moderator permission gating, the call view's stage
// layout and DAVE passthrough for stages only.
namespace maicord {
namespace {
using Check = void (*)(bool, const char*) noexcept;

u32 scratch[8192];
char storage[kGatewayClientDispatchPayloadCapacity];

struct Published {
    GatewayClientEvent events[4];
    u8 payloads[4][4096];
    u32 bytes[4];
    u32 count;
};
bool capture(void* opaque, const GatewayClientEvent& event, ConstSlice<u8> payload) noexcept {
    auto& published = *static_cast<Published*>(opaque);
    if (published.count == 4 || payload.count > sizeof(published.payloads[0])) return false;
    published.events[published.count] = event;
    if (payload.count) copy_bytes(published.payloads[published.count], payload.data, payload.count);
    published.bytes[published.count++] = payload.count;
    return true;
}
JsonValue object(Utf8View text) noexcept { return {text, 0, JsonValueKind::object}; }
// A document of its own, indexed in `scratch`.
JsonIndexedDocument indexed(Utf8View text) noexcept {
    const auto scan = json_scan_structurals_avx1(text, {scratch, 8192});
    return {text, {scratch, scan.count}};
}
GatewayEventDecodeResult voice_row(Utf8View text, GatewayVoiceState* state) noexcept {
    return gateway_decode_voice_state_row(indexed(text), object(text), 32, state);
}
GatewayEventDecodeResult stage_instance(Utf8View text, GatewayStageInstance* instance) noexcept {
    return gateway_decode_stage_instance(indexed(text), object(text), 32, instance);
}
GatewayEnvelope envelope(Utf8View name, Utf8View data) noexcept {
    GatewayEnvelope value{};
    value.opcode = 0;
    value.has_event_name = true;
    value.event_name = {name, 0, false};
    value.data = object(data);
    return value;
}
bool text_is(const char* data, u32 bytes, Utf8View expected) noexcept {
    return utf8_equal({data, bytes}, expected);
}
StageInstance stage_record(const u8* payload, u32 index) noexcept {
    StageInstance record{};
    copy_bytes(&record, payload + index * sizeof(record), sizeof(record));
    return record;
}

void gateway_cases(Check check) noexcept {
    GatewayStageInstance instance{};
    check(stage_instance(utf8_literal(R"({"id":"900","guild_id":"5","channel_id":"7","topic":"Town hall",)"
                                      R"("privacy_level":2,"discoverable_disabled":false,"guild_scheduled_event_id":null})"),
                         &instance)
                  .ok() &&
              instance.id == 900 && instance.guild_id == 5 && instance.channel_id == 7 && instance.privacy_level == 2,
          "stage gateway: an instance decodes its IDs, topic and privacy");
    check(stage_instance(utf8_literal(R"({"id":"900","topic":"x"})"), &instance).error ==
                  GatewayEventDecodeError::missing_required_field &&
              stage_instance(utf8_literal(R"({"id":"1","channel_id":"7","channel_id":"8"})"), &instance).error ==
                  GatewayEventDecodeError::duplicate_field,
          "stage gateway: instances without a channel or with duplicate fields are refused");

    GatewayClientEvent event{};
    ConstSlice<u8> payload{};
    const auto route = [&](Utf8View name, Utf8View data) noexcept {
        event = {};
        payload = {};
        return gateway_client_route_dispatch(envelope(name, data), {scratch, 8192}, 64, {storage, sizeof(storage)}, {},
                                             1, &event, &payload);
    };
    check(route(utf8_literal("STAGE_INSTANCE_CREATE"),
                utf8_literal(R"({"id":"900","guild_id":"5","channel_id":"7","topic":"Café \"AMA\"","privacy_level":2})"))
                  .ok() &&
              event.dispatch_kind == GatewayClientDispatchKind::stage_instance_snapshot &&
              event.voice_states.guild_id == 5 && event.voice_states.record_count == 1 && !event.voice_states.replace &&
              payload.count == sizeof(StageInstance) &&
              event.dispatch_payload_bytes == payload.count,
          "stage gateway: STAGE_INSTANCE_CREATE routes as a one-record stage snapshot");
    auto record = stage_record(payload.data, 0);
    check(record.id == 900 && record.channel_id == 7 && record.privacy_level == 2 &&
              text_is(record.topic, record.topic_bytes, utf8_literal("Caf\xC3\xA9 \"AMA\"")),
          "stage gateway: the topic is unescaped into the record");
    check(route(utf8_literal("STAGE_INSTANCE_DELETE"),
                utf8_literal(R"({"id":"900","guild_id":"5","channel_id":"7","topic":"Town hall","privacy_level":2})"))
                  .ok() &&
              event.dispatch_kind == GatewayClientDispatchKind::stage_instance_snapshot &&
              stage_record(payload.data, 0).id == 0 && stage_record(payload.data, 0).channel_id == 7,
          "stage gateway: STAGE_INSTANCE_DELETE ends the channel's stage");
    check(route(utf8_literal("STAGE_INSTANCE_UPDATE"), utf8_literal(R"({"id":"900","guild_id":"x"})")).ok() &&
              event.dispatch_kind == GatewayClientDispatchKind::unknown && !payload.count,
          "stage gateway: a malformed instance stays an unknown dispatch, never a session failure");

    static Published published;
    published = {};
    constexpr auto guild = utf8_literal(
        R"({"id":"5","name":"g","stage_instances":[{"id":"900","guild_id":"5","channel_id":"7","topic":"A",)"
        R"("privacy_level":2},{"id":"901","channel_id":"8","topic":"B","privacy_level":1},{"id":"x"}]})");
    check(gateway_client_publish_guild_arrays(object(guild), 5, {scratch, 8192}, {storage, sizeof(storage)}, 3, 4,
                                              capture, &published) &&
              published.count == 1 &&
              published.events[0].dispatch_kind == GatewayClientDispatchKind::stage_instance_snapshot &&
              published.events[0].voice_states.replace && published.events[0].voice_states.guild_id == 5 &&
              published.events[0].voice_states.record_count == 2 &&
              stage_record(published.payloads[0], 1).guild_id == 5 &&
              stage_record(published.payloads[0], 1).channel_id == 8,
          "stage gateway: GUILD_CREATE stage_instances replace the guild's stages, skipping malformed rows");
    published = {};
    check(gateway_client_publish_guild_arrays(object(utf8_literal(R"({"id":"5","name":"g"})")), 5, {scratch, 8192},
                                              {storage, sizeof(storage)}, 3, 4, capture, &published) &&
              !published.count,
          "stage gateway: a guild without stage_instances publishes nothing");

    GatewayVoiceState state{};
    check(voice_row(utf8_literal(R"({"channel_id":"7","user_id":"9","suppress":true,)"
                                 R"("request_to_speak_timestamp":"2026-10-07T00:00:05.250000+00:00"})"),
                    &state)
                  .ok() &&
              (state.flags & gateway_voice_suppress) && (state.flags & gateway_voice_request_to_speak) &&
              (state.present_flags & gateway_voice_request_to_speak) && state.request_to_speak_ms == 1'791'331'205'250ull,
          "stage gateway: a raised hand sets the flag and its time");
    check(voice_row(utf8_literal(R"({"channel_id":"7","user_id":"9","suppress":false,"request_to_speak_timestamp":null})"),
                    &state)
                  .ok() &&
              !(state.flags & (gateway_voice_suppress | gateway_voice_request_to_speak)) &&
              (state.present_flags & gateway_voice_request_to_speak) &&
              !voice_row(utf8_literal(R"({"channel_id":"7","user_id":"9","request_to_speak_timestamp":"soon"})"), &state)
                   .ok(),
          "stage gateway: a null timestamp lowers the hand; a malformed one is refused");
    published = {};
    constexpr auto update = utf8_literal(R"({"guild_id":"5","channel_id":"7","user_id":"9","session_id":"s",)"
                                         R"("suppress":true,"request_to_speak_timestamp":"2026-10-07T00:00:05+00:00"})");
    check(gateway_client_publish_voice_states(indexed(update), object(update), GatewayVoiceStateSource::update, 0,
                                              {storage, sizeof(storage)}, 3, 4, capture, &published) &&
              published.count == 1,
          "stage gateway: a stage voice state publishes one row");
    VoiceState row{};
    copy_bytes(&row, published.payloads[0], sizeof(row));
    check(row.flags == (gateway_voice_suppress | gateway_voice_request_to_speak) &&
              row.request_to_speak_s == 1'791'331'205u,
          "stage gateway: the row carries the hand's time in seconds");
}

VoiceConnection* make_connection() noexcept {
    auto* c = static_cast<VoiceConnection*>(
        VirtualAlloc(nullptr, sizeof(VoiceConnection), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (!c) return nullptr;
    c->dave_group_id = 7;
    c->dave_user_id = 3;
    c->socket.setup_generation = 9;
    return c;
}

void dave_cases(Check check) noexcept {
    auto* stage = make_connection();
    auto* voice = make_connection();
    if (!stage || !voice) {
        check(false, "stage DAVE: fixture allocation");
        return;
    }
    stage->dave_optional = true;
    stage->media.dave_protocol_version = 0;
    check(voice_connection_dave_description(stage) && stage->dave_session.initialized &&
              !stage->dave_session.protocol_version && !stage->dave_outbox_count &&
              dave_session_can_encrypt(stage->dave_session),
          "stage DAVE: a stage may negotiate version 0 and sends media at once (no key package)");
    u8 opus[24]{1, 2, 3}, sealed[96], opened[96];
    const auto frame =
        dave_session_encrypt(&stage->dave_session, {opus, sizeof(opus)}, {sealed, sizeof(sealed)});
    check(frame.ok() && frame.bytes == sizeof(opus) && bytes_equal(sealed, opus, sizeof(opus)),
          "stage DAVE: passthrough sends the Opus frame unchanged");
    u32 json_scratch[64];
    const auto json = [&](VoiceConnection* c, VoiceDaveOpcode opcode, Utf8View text) noexcept {
        return voice_connection_dave_json(c, static_cast<u8>(opcode), object(text), {json_scratch, 64}, 100);
    };
    check(json(stage, VoiceDaveOpcode::prepare_transition, utf8_literal(R"({"transition_id":4,"protocol_version":0})")) &&
              stage->dave_close_code == kVoiceCloseDaveDowngradeRefused && !stage->dave_outbox_count,
          "stage DAVE: a later transition to version 0 is refused (close 4804) even on a stage");
    stage->dave_close_code = 0;
    stage->dave_reconnect_requested = false;
    check(json(stage, VoiceDaveOpcode::prepare_epoch, utf8_literal(R"({"epoch":2,"protocol_version":0})")) &&
              stage->dave_close_code == kVoiceCloseDaveDowngradeRefused,
          "stage DAVE: an epoch with version 0 is refused (close 4804)");
    stage->dave_close_code = 0;
    stage->dave_reconnect_requested = false;
    // An announced upgrade from version 0: libdave keeps accepting unencrypted
    // frames for the transition expiry, then refuses them.
    check(json(stage, VoiceDaveOpcode::prepare_epoch, utf8_literal(R"({"epoch":1,"protocol_version":1})")) &&
              stage->dave_outbox_count == 1 && dave_session_can_encrypt(stage->dave_session) &&
              json(stage, VoiceDaveOpcode::prepare_transition,
                   utf8_literal(R"({"transition_id":9,"protocol_version":1})")) &&
              json(stage, VoiceDaveOpcode::execute_transition, utf8_literal(R"({"transition_id":9})")) &&
              !dave_session_can_encrypt(stage->dave_session),
          "stage DAVE: an upgrade to version 1 executes and stops passthrough sending");
    const auto during = dave_session_decrypt(&stage->dave_session, 5, {opus, sizeof(opus)}, 101, {opened, 96});
    const auto after =
        dave_session_decrypt(&stage->dave_session, 5, {opus, sizeof(opus)}, 100 + kDaveEpochGraceMs, {opened, 96});
    check(during.ok() && during.bytes == sizeof(opus) && !after.ok(),
          "stage DAVE: unencrypted frames pass only within the upgrade's transition expiry");
    voice->media.dave_protocol_version = 0;
    check(voice_connection_dave_description(voice) && !voice->dave_session.initialized &&
              voice->dave_close_code == kVoiceCloseDaveDowngradeRefused && voice->dave_reconnect_requested,
          "stage DAVE: a voice channel refuses version 0 at Session Description (close 4804, reconnect)");
    voice->dave_close_code = 0;
    voice->dave_reconnect_requested = false;
    voice->media.dave_protocol_version = 1;
    check(voice_connection_dave_description(voice) && voice->dave_session.protocol_version == 1 &&
              voice->dave_outbox_count == 1 && !dave_session_can_encrypt(voice->dave_session) &&
              json(voice, VoiceDaveOpcode::prepare_transition,
                   utf8_literal(R"({"transition_id":5,"protocol_version":0})")) &&
              voice->dave_close_code == kVoiceCloseDaveDowngradeRefused && voice->dave_outbox_count == 1,
          "stage DAVE: voice channels require DAVE and refuse a downgrade");
    voice_connection_dave_reset(stage);
    voice_connection_dave_reset(voice);
    VirtualFree(stage, 0, MEM_RELEASE);
    VirtualFree(voice, 0, MEM_RELEASE);

    // The stage flag reaches the connection's credentials through the request.
    static GatewayVoiceControl control;
    control = {};
    const JsonString session{utf8_literal("stage-session"), 0, false};
    check(voice_setup_bind_utf8(&control.setup, 3, session.encoded) == VoiceSetupResult::updated,
          "stage DAVE: voice control binds the session");
    gateway_voice_request(&control, {5, 7, false, false, false, true});
    GatewayVoiceStateUpdate command{};
    check(gateway_voice_next(control, &command) && command.stage && gateway_voice_submitted(&control, command, 1000) &&
              control.setup.stage,
          "stage DAVE: a stage join marks the voice setup");
    gateway_voice_state(&control, {5, 7, 3, session, gateway_voice_suppress, gateway_voice_suppress, 0}, 1001);
    gateway_voice_server(&control, {5, 0, {utf8_literal("token"), 0, false}, {utf8_literal("host:443"), 0, false},
                                    false});
    VoiceSetupCredentials credentials{};
    check(voice_setup_credentials(control.setup, &credentials) && credentials.stage && !credentials.stream,
          "stage DAVE: the stage flag is in the connection credentials");
    gateway_voice_request(&control, {5, 7, true, false, false, false});
    check(!control.setup.stage, "stage DAVE: a same-channel request updates the channel kind");
    gateway_voice_request(&control, {5, 8, false, false, false, false});
    check(gateway_voice_next(control, &command) && gateway_voice_submitted(&control, command, 2000) &&
              !control.setup.stage && !(control.setup.flags & gateway_voice_suppress),
          "stage DAVE: moving to a voice channel requires DAVE again");
    gateway_voice_release(&control);
}
} // namespace

void test_stage_channel(Check check) noexcept {
    gateway_cases(check);
    dave_cases(check);
}
} // namespace maicord
