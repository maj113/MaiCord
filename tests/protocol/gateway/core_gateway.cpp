#include "../../support/test_main_shared.hpp"

#include "maicord/model/chat/chat_state.hpp"
#include "maicord/model/guild/member_store.hpp"
#include "../../support/gateway_message_scratch.hpp"
#include "../../support/gateway_message_decode.hpp"
#include "maicord/app/gateway/client_dispatch.hpp"
#include "maicord/app/guild/member_list_channel_binding.hpp"
#include "maicord/protocol/encoding/json_ids.hpp"
#include "maicord/app/chat/messages/history_sync.hpp"
#include "maicord/protocol/gateway/qos_token.hpp"
#include "maicord/protocol/gateway/endpoint.hpp"
#include "maicord/protocol/gateway/reaction_events.hpp"
#include "maicord/protocol/gateway/runtime.hpp"
#include "maicord/protocol/gateway/session.hpp"
#include "maicord/protocol/auth/remote_auth.hpp"
#include "maicord/core/win32_exception.hpp"
#include "maicord/core/time.hpp"
#include "../../support/ui_scene_fixtures.hpp"
#include "../../support/test_user_bank.hpp"

namespace maicord {
namespace {

u32 write_server_frame(WebSocketOpcode opcode, bool final, ConstSlice<u8> payload,
                       Slice<u8> output) noexcept {
    u32 header_bytes = 2;
    if (payload.count >= 126) header_bytes += payload.count <= 0xFFFF ? 2 : 8;
    if (!output.data || header_bytes + payload.count > output.count) return 0;
    u32 offset = 0;
    output[offset++] = static_cast<u8>((final ? 0x80u : 0) | static_cast<u8>(opcode));
    if (payload.count < 126) {
        output[offset++] = static_cast<u8>(payload.count);
    } else if (payload.count <= 0xFFFF) {
        output[offset++] = 126;
        output[offset++] = static_cast<u8>(payload.count >> 8);
        output[offset++] = static_cast<u8>(payload.count);
    } else {
        output[offset++] = 127;
        for (u32 index = 0; index < 8; ++index)
            output[offset++] = static_cast<u8>(static_cast<u64>(payload.count) >> (56 - index * 8));
    }
    for (u32 index = 0; index < payload.count; ++index) output[offset++] = payload[index];
    return offset;
}

} // namespace

namespace {

GatewayDecodeResult decode_gateway(Utf8View input, GatewayEnvelope* envelope) noexcept {
    static u32 structurals[1'024]; // READY reads through the envelope's document, which outlives this call.
    return gateway_decode_envelope(input, Slice<u32>{structurals, 1'024}, 16, envelope);
}

void expect_gateway_error(Utf8View input, GatewayDecodeError error, const char* name) noexcept {
    GatewayEnvelope envelope{};
    const GatewayDecodeResult result = decode_gateway(input, &envelope);
    expect(result.error == error, name);
}

} // namespace

void test_gateway_member_list_update() noexcept {
    // Exercise an initial lazy-list SYNC, not just presence-sized deltas.
    static char sync_json[128 * 1024];
    u32 sync_bytes = 0;
    const auto append_sync = [&](Utf8View text) noexcept {
        if (text.bytes > sizeof(sync_json) - sync_bytes) return false;
        copy_bytes(sync_json + sync_bytes, text.data, text.bytes);
        sync_bytes += text.bytes;
        return true;
    };
    bool sync_written = append_sync(utf8_literal(
        R"({"op":0,"s":1,"t":"GUILD_MEMBER_LIST_UPDATE","d":{"guild_id":"900","id":"everyone","member_count":5000,"online_count":1200,"ops":[{"op":"SYNC","range":[0,99],"items":[)"));
    for (u32 i = 0; sync_written && i < 100; ++i) {
        if (i) sync_written = append_sync(utf8_literal(","));
        char id[]{'1', static_cast<char>('0' + i / 10), static_cast<char>('0' + i % 10)};
        sync_written = sync_written && append_sync(utf8_literal(R"({"member":{"user":{"id":")")) &&
            append_sync(Utf8View{id, 3}) && append_sync(utf8_literal(
                R"(","username":"member","global_name":"Member"},"roles":[],"presence":{"status":"online","activities":[)"));
        const u32 activity_count = i == 0 ? 350 : 15;
        for (u32 activity = 0; sync_written && activity < activity_count; ++activity) {
            if (activity) sync_written = append_sync(utf8_literal(","));
            sync_written = sync_written && append_sync(utf8_literal(R"({"name":"activity","state":"rich"})"));
        }
        sync_written = sync_written && append_sync(utf8_literal("]}}}"));
    }
    sync_written = sync_written && append_sync(utf8_literal("]}]}}"));
    static u32 sync_scratch[32'768];
    static char sync_payload[kMessageEventPumpPayloadCapacity];
    GatewayEnvelope sync_envelope{};
    GatewayClientEvent sync_event{};
    ConstSlice<u8> sync_output{};
    u64 sync_ids[kGatewayBulkDeleteMaximumIds]{};
    const auto heavy_sync_scan = json_scan_structurals_avx1(
        Utf8View{sync_json, sync_bytes}, {sync_scratch, 32'768});
    expect(heavy_sync_scan.ok() && heavy_sync_scan.count > 16'384,
        "member_list_regression_exceeds_old_nested_scratch_without_exceeding_document_limit");
    const bool sync_routed = sync_written &&
        gateway_decode_envelope(Utf8View{sync_json, sync_bytes}, Slice<u32>{sync_scratch, 32'768}, 64,
                                &sync_envelope).ok() &&
        gateway_client_route_dispatch(sync_envelope, Slice<u32>{sync_scratch, 32'768}, 64,
            Slice<char>{sync_payload, kMessageEventPumpPayloadCapacity},
            Slice<u64>{sync_ids, kGatewayBulkDeleteMaximumIds}, 0, &sync_event, &sync_output, gateway_test_message_scratch()).ok();
    expect(sync_routed && sync_event.member_list.list_id == kMemberListEveryone &&
        sync_event.member_list.member_count == 5000 && sync_event.member_list.member_record_count == 100 &&
        sync_event.member_list.record_count == 101,
        "gateway_member_list_everyone_initial_100_member_sync_is_not_dropped");

    ChatStateStore sync_state{};
    GuildRecord sync_guild{};
    ChannelRecord sync_channels[2]{};
    u16 sync_channel_order[]{0, 1};
    sync_state.guilds = &sync_guild;
    sync_state.channels = sync_channels;
    sync_state.channel_order = sync_channel_order;
    sync_state.channel_count = sync_state.channel_capacity = 2;
    for (u32 i = 0; i < 2; ++i) {
        sync_channels[i].id = 901 + i;
        sync_channels[i].guild_id = 900;
        sync_channels[i].occupied = true;
        sync_channels[i].member_list_id = kMemberListEveryone;
    }
    GuildMemberRecord sync_members[100]{};
    u32 sync_member_order[100]{};
    GuildMemberStore sync_member_store{};
    TestUserBank<100, 4096> sync_users_bank;
    UserStore sync_user_store{};
    MessageTimeline sync_timeline{};
    MessageEventPump sync_pump{};
    sync_pump.timeline = &sync_timeline;
    sync_pump.members = &sync_member_store;
    sync_pump.users = &sync_user_store;
    sync_pump.state = &sync_state;
    const bool sync_applied = sync_routed &&
        guild_member_store_initialize(&sync_member_store, {sync_members, 100}, {sync_member_order, 100}) &&
        sync_users_bank.init(&sync_user_store) &&
        message_event_pump_consume(&sync_pump, sync_event, sync_output).ok();
    MemberListRow sync_rows[101]{};
    MemberListSortKey sync_projection_scratch[100]{};
    MemberListView sync_projection{};
    bool sync_visible = sync_applied && member_list_view_initialize(
        &sync_projection, {sync_rows, 101}, {sync_projection_scratch, 100});
    const u64 sync_switches[]{901, 902, 901};
    for (u64 channel_id : sync_switches) {
        sync_visible = sync_visible && member_list_view_rebuild(&sync_projection,
            sync_member_store, sync_user_store, sync_state, 900,
            member_list_channel_id(sync_state, channel_id)).ok() && sync_projection.member_count == 100;
    }
    expect(sync_visible, "member_list_initial_sync_survives_shared_channel_switch_without_presence_updates");

    const Utf8View packet = utf8_literal(
        R"({"op":0,"s":77,"t":"GUILD_MEMBER_LIST_UPDATE","d":{"guild_id":"900","id":"901","member_count":230,"online_count":18,"groups":[{"id":"online","count":18},{"id":"offline","count":212}],"ops":[{"op":"SYNC","range":[0,2],"items":[{"group":{"id":"online","count":18}},{"member":{"user":{"id":"101","username":"alice","global_name":"Alice","avatar":"0123456789abcdef0123456789abcdef"},"nick":"Ali","roles":["10","11"],"presence":{"status":"idle"}}},{"member":{"user":{"id":"102","username":"bob","global_name":null,"avatar":null},"nick":null,"roles":[],"presence":{"status":"offline"}}}]},{"op":"UPDATE","index":2,"item":{"member":{"user":{"id":"102","username":"bob","display_name":"Bobby"},"roles":["12"],"presence":{"status":"dnd"}}}},{"op":"INSERT","index":3,"item":{"member":{"user":{"id":"103","username":"charlie"},"roles":[],"presence":{"status":"online"}}}},{"op":"DELETE","index":1},{"op":"INVALIDATE","range":[100,199]}]}})");
    u32 envelope_scratch[1024]{};
    GatewayEnvelope envelope{};
    const GatewayDecodeResult decoded =
        gateway_decode_envelope(packet, Slice<u32>{envelope_scratch, 1024}, 32, &envelope);
    u32 route_scratch[4096]{};
    char payload_storage[kMessageEventPumpPayloadCapacity]{};
    u64 ids[kGatewayBulkDeleteMaximumIds]{};
    GatewayClientEvent event{};
    ConstSlice<u8> payload{};
    const GatewayClientDispatchRouteResult routed =
        decoded.ok()
            ? gateway_client_route_dispatch(envelope, Slice<u32>{route_scratch, 4096}, 32,
                                            Slice<char>{payload_storage, kMessageEventPumpPayloadCapacity},
                                            Slice<u64>{ids, kGatewayBulkDeleteMaximumIds}, 0, &event,
                                            &payload, gateway_test_message_scratch())
            : GatewayClientDispatchRouteResult{};
    expect(decoded.ok() && routed.ok() &&
               event.dispatch_kind == GatewayClientDispatchKind::guild_member_list_update &&
               event.member_list.guild_id == 900 && event.member_list.list_id == 901 &&
               event.member_list.member_count == 230 && event.member_list.online_count == 18 &&
               event.member_list.record_count == 10 && event.member_list.member_record_count == 4 &&
               event.member_list.groups_known && event.member_list.group_count == 2 &&
               event.member_list.logical_count == 232 &&
               event.dispatch_payload_bytes == payload.count,
           "gateway_member_list_route");
    u32 cursor = 0;
    u32 index = 0;
    bool records_valid = routed.ok();
    GatewayClientMemberListOperation expected_operations[] = {
        GatewayClientMemberListOperation::invalidate, GatewayClientMemberListOperation::sync,
        GatewayClientMemberListOperation::sync,       GatewayClientMemberListOperation::sync,
        GatewayClientMemberListOperation::update,
        GatewayClientMemberListOperation::insert,     GatewayClientMemberListOperation::remove,
        GatewayClientMemberListOperation::invalidate,
        GatewayClientMemberListOperation::group_summary, GatewayClientMemberListOperation::group_summary,
    };
    u32 expected_indices[] = {0, 0, 1, 2, 2, 3, 1, 100, 0, 19};
    for (u32 expected = 0; expected < 10 && records_valid; ++expected) {
        GatewayClientMemberListRecord record;
        records_valid = gateway_client_event_member_list_record(payload, &cursor, &record);
        ++index;
        const auto& [mutation, roles, user_extra, member_extra, nickname, name, avatar_hash, username] = record;
        records_valid = records_valid && mutation.operation == expected_operations[expected] &&
                        mutation.index == expected_indices[expected];
        if (expected == 1) {
            records_valid = records_valid && mutation.kind == GatewayClientMemberListItemKind::group &&
                            mutation.user_id == kMemberListOnlineGroup && mutation.range_end == 18;
        } else if (expected == 2) {
            records_valid = records_valid && mutation.user_id == 101 && mutation.role_count == 2 &&
                            utf8_equal(nickname, utf8_literal("Ali")) &&
                            utf8_equal(name, utf8_literal("Alice")) &&
                            utf8_equal(username, utf8_literal("alice")) &&
                            utf8_equal(avatar_hash, utf8_literal("0123456789abcdef0123456789abcdef"));
        } else if (expected == 3) {
            records_valid = records_valid && mutation.user_id == 102 &&
                            mutation.status == GatewayClientMemberListStatus::offline &&
                            utf8_equal(name, utf8_literal("bob"));
        } else if (expected == 4) {
            records_valid = records_valid && mutation.user_id == 102 && mutation.role_count == 1 &&
                            mutation.status == GatewayClientMemberListStatus::dnd &&
                            utf8_equal(name, utf8_literal("Bobby"));
        } else if (expected == 5) {
            records_valid =
                records_valid && mutation.user_id == 103 && utf8_equal(name, utf8_literal("charlie"));
        } else if (expected == 7) {
            records_valid = records_valid && mutation.range_end == 199;
        } else if (expected >= 8) {
            records_valid = records_valid && mutation.kind == GatewayClientMemberListItemKind::summary &&
                mutation.range_end == (expected == 8 ? 18u : 212u);
        }
    }
    expect(records_valid && cursor == payload.count && index == 10, "gateway_member_list_packed_records");
}

void test_json_reader_and_gateway() noexcept {
    const Utf8View indexed_source = utf8_literal(
        R"({"before":0,"nested":{"items":[{"id":"1"},{"id":"2"}]},"after":true})");
    u32 indexed_offsets[128]{};
    const auto indexed_scan = json_scan_structurals_avx1(indexed_source, {indexed_offsets, 128});
    const JsonIndexedDocument indexed_document{indexed_source, {indexed_offsets, indexed_scan.count}};
    const auto capture_nested = [](void* context, JsonString name, JsonValue value) noexcept {
        if (json_string_equals_ascii(name, utf8_literal("nested")) ||
            json_string_equals_ascii(name, utf8_literal("items")))
            *static_cast<JsonValue*>(context) = value;
        return true;
    };
    JsonValue indexed_value{};
    const auto indexed_root = json_visit_root_object(indexed_source, indexed_document.structurals,
        16, capture_nested, &indexed_value);
    const auto indexed_object = json_visit_indexed_object(indexed_document, indexed_value,
        16, capture_nested, &indexed_value);
    const auto indexed_array = json_visit_indexed_array(indexed_document, indexed_value, 16, nullptr, nullptr);
    expect(indexed_scan.ok() && indexed_root.ok() && indexed_root.member_count == 3 &&
        indexed_object.ok() && indexed_object.member_count == 1 && indexed_array.ok() &&
        indexed_array.member_count == 2 &&
        json_visit_root_object(indexed_source, indexed_document.structurals, 16, nullptr, nullptr).ok(),
        "json_indexed_nested_views_keep_global_offsets_and_parent_index_intact");
    const char bom_object[] = "\xEF\xBB\xBF{\"x\":1}";
    u32 bom_structurals[16]{};
    const Utf8View bom_view{bom_object, static_cast<u32>(sizeof(bom_object) - 1)};
    const JsonScanResult bom_scan = json_scan_structurals_avx1(bom_view, Slice<u32>{bom_structurals, 16});
    const JsonReadResult bom_read =
        bom_scan.ok() ? json_visit_root_object(bom_view, ConstSlice<u32>{bom_structurals, bom_scan.count},
                                               4, nullptr, nullptr)
                      : JsonReadResult{};
    expect(bom_scan.ok() && bom_read.ok() && bom_read.member_count == 1, "json_reader_optional_utf8_bom");

    GatewayEnvelope envelope{};
    const GatewayDecodeResult dispatch = decode_gateway(
        utf8_literal(
            R"({"op":0,"d":{"x":[1,true,null,"\uD83D\uDE00"],"n":-0.1e+2},"s":42,"t":"MESSAGE_CREATE","unknown":{"a":1}})"),
        &envelope);
    expect(dispatch.ok(), "gateway_dispatch_decode");
    expect(envelope.opcode == 0 && envelope.has_sequence && envelope.sequence == 42,
           "gateway_dispatch_numeric_fields");
    expect(envelope.has_event_name &&
               json_string_equals_ascii(envelope.event_name, utf8_literal("MESSAGE_CREATE")),
           "gateway_dispatch_event_name");
    expect(envelope.data.kind == JsonValueKind::object && envelope.data.source.bytes != 0 &&
               envelope.data.source.data[0] == '{' &&
               envelope.data.source.data[envelope.data.source.bytes - 1] == '}',
           "gateway_dispatch_data_view");

    const GatewayDecodeResult escaped_fields = decode_gateway(
        utf8_literal(R"({"\u006f\u0070":10,"\u0064":{"heartbeat_interv\u0061l":45000},"s":null,"t":null})"),
        &envelope);
    expect(escaped_fields.ok() && envelope.opcode == 10, "gateway_escaped_field_names");
    expect(!envelope.has_sequence && !envelope.has_event_name, "gateway_nullable_metadata");
    u32 hello_scratch[64]{};
    GatewayHello hello{};
    const GatewayEventDecodeResult hello_result =
        gateway_decode_hello(envelope.data, Slice<u32>{hello_scratch, 64}, 8, &hello);
    expect(hello_result.ok() && hello.heartbeat_interval_ms == 45000, "gateway_hello_typed_decode");
    using DecodeError = GatewayEventDecodeError;
    struct DecodeCase {
        Utf8View json;
        DecodeError error;
        const char* name;
    };
    const DecodeCase hello_cases[]{
        {utf8_literal(R"({"op":10,"d":{"heartbeat_interval":1,"heartbeat_interval":2}})"), DecodeError::duplicate_field,
         "gateway_hello_duplicate_interval"},
        {utf8_literal(R"({"op":10,"d":{"heartbeat_interval":0}})"), DecodeError::invalid_heartbeat_interval,
         "gateway_hello_zero_interval"},
        {utf8_literal(R"({"op":10,"d":{"heartbeat_interval":1.5}})"), DecodeError::invalid_heartbeat_interval,
         "gateway_hello_fractional_interval"},
        {utf8_literal(R"({"op":10,"d":{"heartbeat_interval":4294967296}})"), DecodeError::invalid_heartbeat_interval,
         "gateway_hello_interval_overflow"},
        {utf8_literal(R"({"op":10,"d":{"trace":[]}})"), DecodeError::missing_heartbeat_interval,
         "gateway_hello_missing_interval"},
        {utf8_literal(R"({"op":10,"d":null})"), DecodeError::invalid_data, "gateway_hello_object_required"},
    };
    for (const DecodeCase& c : hello_cases)
        expect(decode_gateway(c.json, &envelope).ok() &&
                   gateway_decode_hello(envelope.data, Slice<u32>{hello_scratch, 64}, 8, &hello).error == c.error,
               c.name);
    u32 tiny_hello_scratch[1]{};
    expect(decode_gateway(utf8_literal(R"({"op":10,"d":{"heartbeat_interval":45000}})"), &envelope).ok() &&
               gateway_decode_hello(envelope.data, Slice<u32>{tiny_hello_scratch, 1}, 8, &hello).error ==
                   GatewayEventDecodeError::scan_failed,
           "gateway_hello_scratch_bound");

    GatewayReady ready{};
    const GatewayDecodeResult user_ready_envelope = decode_gateway(
        utf8_literal(
            R"({"op":0,"d":{"v":9,"user":{"id":"2"},"guilds":[],"private_channels":[],"session_id":"user-session","resume_gateway_url":"wss://gateway.discord.gg"},"s":8,"t":"READY"})"),
        &envelope);
    const GatewayEventDecodeResult user_ready_result =
        gateway_decode_ready(envelope.document, envelope.data, 16, &ready);
    expect(user_ready_envelope.ok() && user_ready_result.ok() && ready.api_version == 9 &&
               ready.user_id == 2,
           "gateway_ready_normal_user_shape");
    const DecodeCase ready_cases[]{
        {utf8_literal(R"({"op":0,"d":{"v":10,"user":{},"guilds":[],"session_id":"s","resume_gateway_url":"wss://g","application":{}}})"),
         DecodeError::invalid_user, "gateway_ready_user_id_required"},
        {utf8_literal(R"({"op":0,"d":{"v":10,"user":{},"session_id":"s","resume_gateway_url":"wss://g"}})"),
         DecodeError::missing_required_field, "gateway_ready_missing_required"},
        {utf8_literal(R"({"op":0,"d":{"v":"10","user":{},"guilds":[],"session_id":"s","resume_gateway_url":"wss://g","application":{}}})"),
         DecodeError::invalid_api_version, "gateway_ready_api_version_type"},
        {utf8_literal(R"({"op":0,"d":{"v":10,"user":[],"guilds":[],"session_id":"s","resume_gateway_url":"wss://g","application":{}}})"),
         DecodeError::invalid_user, "gateway_ready_user_type"},
        {utf8_literal(R"({"op":0,"d":{"v":10,"user":{},"guilds":{},"session_id":"s","resume_gateway_url":"wss://g","application":{}}})"),
         DecodeError::invalid_guilds, "gateway_ready_guilds_type"},
        {utf8_literal(R"({"op":0,"d":{"v":10,"user":{},"guilds":[],"session_id":"","resume_gateway_url":"wss://g","application":{}}})"),
         DecodeError::invalid_session_id, "gateway_ready_session_id_empty"},
        {utf8_literal(R"({"op":0,"d":{"v":10,"user":{},"guilds":[],"session_id":"s","resume_gateway_url":4,"application":{}}})"),
         DecodeError::invalid_resume_gateway_url, "gateway_ready_resume_url_type"},
    };
    for (const DecodeCase& c : ready_cases)
        expect(decode_gateway(c.json, &envelope).ok() &&
                   gateway_decode_ready(envelope.document, envelope.data, 16, &ready).error == c.error,
               c.name);
    expect(
        decode_gateway(utf8_literal(R"({"op":0,"d":{"_trace":[]},"s":8,"t":"RESUMED"})"), &envelope).ok() &&
            gateway_decode_resumed(envelope.data, Slice<u32>{hello_scratch, 64}, 8).ok(),
        "gateway_resumed_typed_decode");
    expect(
        decode_gateway(utf8_literal(R"({"op":0,"d":{"_trace":4},"s":8,"t":"RESUMED"})"), &envelope).ok() &&
            gateway_decode_resumed(envelope.data, Slice<u32>{hello_scratch, 64}, 8).error ==
                GatewayEventDecodeError::invalid_trace,
        "gateway_resumed_trace_type");

    bool resumable = false;
    expect(decode_gateway(utf8_literal(R"({"op":9,"d":true})"), &envelope).ok() &&
               gateway_decode_invalid_session(envelope.data, &resumable).ok() && resumable,
           "gateway_invalid_session_true");
    expect(decode_gateway(utf8_literal(R"({"op":9,"d":false})"), &envelope).ok() &&
               gateway_decode_invalid_session(envelope.data, &resumable).ok() && !resumable,
           "gateway_invalid_session_false");
    expect(decode_gateway(utf8_literal(R"({"op":9,"d":null})"), &envelope).ok() &&
               gateway_decode_invalid_session(envelope.data, &resumable).error ==
                   GatewayEventDecodeError::invalid_resumable,
           "gateway_invalid_session_type");

    const GatewayDecodeResult escaped_event =
        decode_gateway(utf8_literal(R"({"op":0,"d":{},"s":1,"t":"MESS\u0041GE_CREATE"})"), &envelope);
    expect(escaped_event.ok() &&
               json_string_equals_ascii(envelope.event_name, utf8_literal("MESSAGE_CREATE")),
           "gateway_escaped_event_name");

    const GatewayDecodeResult number_grammar =
        decode_gateway(utf8_literal(R"({"op":1,"d":[-0,0,1,-12,1.0,1e10,1E-2,0.01]})"), &envelope);
    expect(number_grammar.ok() && envelope.data.kind == JsonValueKind::array,
           "json_reader_valid_number_grammar");

    const struct {
        Utf8View json;
        GatewayDecodeError error;
        const char* name;
    } envelope_errors[]{
        {utf8_literal(R"({"d":null})"), GatewayDecodeError::missing_opcode, "gateway_missing_opcode"},
        {utf8_literal(R"({"op":1})"), GatewayDecodeError::missing_data, "gateway_missing_data"},
        {utf8_literal(R"({"op":1,"op":2,"d":null})"), GatewayDecodeError::duplicate_field, "gateway_duplicate_opcode"},
        {utf8_literal(R"({"op":-1,"d":null})"), GatewayDecodeError::invalid_opcode, "gateway_negative_opcode"},
        {utf8_literal(R"({"op":1.0,"d":null})"), GatewayDecodeError::invalid_opcode, "gateway_fractional_opcode"},
        {utf8_literal(R"({"op":4294967296,"d":null})"), GatewayDecodeError::invalid_opcode, "gateway_opcode_overflow"},
        {utf8_literal(R"({"op":1,"d":null,"s":18446744073709551616})"), GatewayDecodeError::invalid_sequence,
         "gateway_sequence_overflow"},
        {utf8_literal(R"({"op":1,"d":null,"t":4})"), GatewayDecodeError::invalid_event_name, "gateway_event_name_type"},
        {utf8_literal(R"({"op":1,"d":null,})"), GatewayDecodeError::invalid_json, "json_reader_trailing_comma"},
        {utf8_literal(R"({"op":01,"d":null})"), GatewayDecodeError::invalid_json, "json_reader_leading_zero"},
        {utf8_literal(R"({"op":1,"d":1.})"), GatewayDecodeError::invalid_json, "json_reader_fraction_requires_digit"},
        {utf8_literal(R"({"op":1,"d":1e+})"), GatewayDecodeError::invalid_json, "json_reader_exponent_requires_digit"},
        {utf8_literal(R"({"op":1,"d":"\q"})"), GatewayDecodeError::invalid_json, "json_reader_invalid_escape"},
        {utf8_literal(R"({"op":1,"d":"\uD800"})"), GatewayDecodeError::invalid_json, "json_reader_lone_surrogate"},
        {utf8_literal(R"({"op":1,"d":null} true)"), GatewayDecodeError::invalid_json, "json_reader_trailing_data"},
        {utf8_literal(R"([1,2,3])"), GatewayDecodeError::invalid_json, "json_reader_root_object_required"},
    };
    for (const auto& c : envelope_errors) expect_gateway_error(c.json, c.error, c.name);

    u32 structurals[64]{};
    const GatewayDecodeResult depth = gateway_decode_envelope(
        utf8_literal(R"({"op":1,"d":{"nested":true}})"), Slice<u32>{structurals, 64}, 1, &envelope);
    expect(depth.error == GatewayDecodeError::invalid_json &&
               depth.read_error == JsonReadError::depth_limit,
           "json_reader_depth_limit");

    u32 tiny_scratch[1]{};
    const GatewayDecodeResult scratch = gateway_decode_envelope(utf8_literal(R"({"op":1,"d":null})"),
                                                                Slice<u32>{tiny_scratch, 1}, 16, &envelope);
    expect(scratch.error == GatewayDecodeError::scan_failed &&
               scratch.scan_error == JsonScanError::output_overflow,
           "gateway_structural_scratch_bound");

    const char invalid_utf8[] = "{\"op\":1,\"d\":\"\xC0\xAF\"}";
    const GatewayDecodeResult bad_utf8 =
        decode_gateway(Utf8View{invalid_utf8, static_cast<u32>(sizeof(invalid_utf8) - 1)}, &envelope);
    expect(bad_utf8.error == GatewayDecodeError::invalid_json &&
               bad_utf8.read_error == JsonReadError::invalid_utf8,
           "json_reader_invalid_utf8");

    constexpr Utf8View complete_payload =
        utf8_literal(R"({"op":0,"d":{"items":[1,{"ok":true}]},"s":9,"t":"READY"})");
    bool truncations_rejected = true;
    for (u32 bytes = 0; bytes < complete_payload.bytes; ++bytes) {
        const GatewayDecodeResult truncated =
            decode_gateway(Utf8View{complete_payload.data, bytes}, &envelope);
        if (truncated.ok()) {
            truncations_rejected = false;
            break;
        }
    }
    expect(truncations_rejected, "json_reader_all_payload_truncations_rejected");
}

void test_gateway_message_events() noexcept {
    u64 timestamp = 0;
    expect(parse_iso_timestamp(JsonString{utf8_literal("2024-08-30T12:34:56.789123+02:30"), 0, false},
                               &timestamp) &&
               timestamp == 1'725'012'296'789ull,
           "gateway_message_timestamp_offset_fraction");
    expect(parse_iso_timestamp(JsonString{utf8_literal("2024-02-29T23:59:59.999999-01:00"), 0, false},
                               &timestamp) &&
               timestamp == 1'709'254'799'999ull &&
               !parse_iso_timestamp(JsonString{utf8_literal("2023-02-29T00:00:00Z"), 0, false},
                                    &timestamp) &&
               !parse_iso_timestamp(JsonString{utf8_literal("2024-01-01T00:00:60Z"), 0, false},
                                    &timestamp),
           "gateway_message_timestamp_calendar_validation");

    u64 decimal = 0;
    expect(json_string_to_u64(JsonString{utf8_literal("12\\u0033"), 0, true}, &decimal) && decimal == 123 &&
               !json_string_to_u64(JsonString{utf8_literal("18446744073709551616"), 0, false}, &decimal) &&
               !json_string_to_u64(JsonString{utf8_literal("12x"), 0, false}, &decimal),
           "json_string_u64_decoded_overflow");

    GatewayEnvelope envelope{};
    u32 scratch[256]{};
    char content[64]{};
    GatewayMessageEvent message{};
    const GatewayDecodeResult create_envelope = decode_gateway(
        utf8_literal(
            R"({"op":0,"d":{"id":"1270000000000000001","channel_id":"1260000000000000001","author":{"id":"1250000000000000001","username":"x","avatar":"0123456789abcdef0123456789abcdef"},"content":"hello €\n","timestamp":"2024-08-30T12:34:56.789123+02:30","edited_timestamp":null,"flags":4,"nonce":"987654321012345678","unknown":{"nested":true}},"s":9,"t":"MESSAGE_CREATE"})"),
        &envelope);
    const GatewayEventDecodeResult created = gateway_decode_message_create(
        envelope.data, Slice<u32>{scratch, 256}, 16, Slice<char>{content, 64}, &message);
    constexpr u32 all_fields = gateway_message_field_id | gateway_message_field_channel_id |
                               gateway_message_field_author_id | gateway_message_field_content |
                               gateway_message_field_timestamp | gateway_message_field_edited_timestamp |
                               gateway_message_field_flags | gateway_message_field_nonce |
                               gateway_message_field_author_policy | gateway_message_field_interaction_metadata;
    expect(
        create_envelope.ok() && created.ok() && message.id == 1'270'000'000'000'000'001ull &&
            message.channel_id == 1'260'000'000'000'000'001ull &&
            message.author_id == 1'250'000'000'000'000'001ull &&
            message.timestamp_ms == 1'725'012'296'789ull && message.edited_timestamp_ms == 0 &&
            message.flags == 4 && message.nonce == 987'654'321'012'345'678ull &&
            message.fields == all_fields && message.content.bytes == 10 &&
            utf8_validate(message.content).valid && message.content.data[6] == '\xE2' &&
            message.content.data[9] == '\n' &&
            utf8_equal(message.author_avatar_hash, utf8_literal("0123456789abcdef0123456789abcdef")),
        "gateway_message_create_typed_decode");
    expect(created.ok()&&message.type==0&&message.author_public_flags==0&&!message.author_bot&&
        !message.activity_instance_present&&!message.application_present&&!message.changelog_present&&
        !message.interaction_metadata_present&&
        (message.fields&(gateway_message_field_author_policy|gateway_message_field_interaction_metadata))==
            (gateway_message_field_author_policy|gateway_message_field_interaction_metadata)&&
        !(message.fields&(gateway_message_field_type|gateway_message_field_activity_instance|
            gateway_message_field_application_id|gateway_message_field_changelog_id)),
        "gateway_message_create_absent_optional_metadata_preserves_presence_and_full_author_defaults");
    GatewayEnvelope default_envelope{};GatewayMessageEvent default_message{};char default_content[8]{};
    const bool default_decoded=decode_gateway(utf8_literal(
        R"({"op":0,"d":{"id":"1","channel_id":"2","author":{"id":"3"},"content":"","timestamp":"2024-08-30T12:34:56Z","type":0,"activity_instance":null,"application_id":null,"changelog_id":null},"t":"MESSAGE_CREATE"})"),
        &default_envelope).ok()&&gateway_decode_message_create(default_envelope.data,{scratch,256},16,{default_content,8},&default_message).ok();
    constexpr u32 policy_fields=gateway_message_field_type|gateway_message_field_author_policy|
        gateway_message_field_activity_instance|gateway_message_field_application_id|
        gateway_message_field_changelog_id|gateway_message_field_interaction_metadata;
    expect(default_decoded&&(default_message.fields&policy_fields)==policy_fields&&default_message.type==0&&
        default_message.author_public_flags==0&&!default_message.author_bot&&!default_message.activity_instance_present&&
        !default_message.application_present&&!default_message.changelog_present&&!default_message.interaction_metadata_present,
        "gateway_message_create_explicit_null_policy_fields_are_known_false");

    char routed_content[64]{};
    u64 routed_ids[kGatewayBulkDeleteMaximumIds]{};
    GatewayClientEvent routed_event{};
    ConstSlice<u8> routed_payload{};
    const GatewayClientDispatchRouteResult routed_create = gateway_client_route_dispatch(
        envelope, Slice<u32>{scratch, 256}, 16, Slice<char>{routed_content, 64},
        Slice<u64>{routed_ids, kGatewayBulkDeleteMaximumIds}, &routed_event, &routed_payload, gateway_test_message_scratch());
    GatewayMessageEvent routed_message{};
    Utf8View routed_author_name{};
    Utf8View routed_avatar_hash{};
    expect(
        routed_create.ok() && routed_event.dispatch_kind == GatewayClientDispatchKind::message_create &&
            routed_event.sequence == 9 && routed_event.has_sequence &&
            routed_event.dispatch_payload_bytes == 43 && routed_payload.count == 43 &&
            routed_event.message.transient_bytes == 43 && routed_event.message.author_name_bytes == 1 &&
            routed_event.message.author_avatar_hash_bytes == 32 &&
            gateway_client_event_as_message(routed_event, routed_payload, &routed_message) &&
            gateway_client_event_message_author_name(routed_event, routed_payload, &routed_author_name) &&
            gateway_client_event_message_author_avatar_hash(routed_event, routed_payload,
                                                            &routed_avatar_hash) &&
            routed_message.id == message.id && routed_message.author_id == message.author_id &&
            routed_message.nonce == message.nonce && routed_event.message.nonce == message.nonce &&
            routed_message.content.bytes == 10 && routed_message.content.data[9] == '\n' &&
            routed_author_name.bytes == 1 && routed_author_name.data[0] == 'x' &&
            utf8_equal(routed_avatar_hash, utf8_literal("0123456789abcdef0123456789abcdef")) &&
            utf8_equal(routed_message.author_avatar_hash, routed_avatar_hash),
        "gateway_client_route_message_create_owned_payload");

    u32 tiny_route_scratch[1]{};
    const GatewayClientDispatchRouteResult overflow_route = gateway_client_route_dispatch(
        envelope, Slice<u32>{tiny_route_scratch, 1}, 16, Slice<char>{routed_content, 64},
        Slice<u64>{routed_ids, kGatewayBulkDeleteMaximumIds}, &routed_event, &routed_payload, gateway_test_message_scratch());
    expect(!overflow_route.ok() && overflow_route.error == GatewayClientDispatchRouteError::decode &&
               overflow_route.event_error == GatewayEventDecodeError::scan_failed &&
               overflow_route.scan_error == JsonScanError::output_overflow &&
               overflow_route.error_offset != 0,
           "gateway_client_route_preserves_message_decode_diagnostics");

    // Decodes a fixture (which must decode) and routes it into routed_event and routed_payload.
    const auto route_json = [&](Utf8View json) noexcept {
        GatewayEnvelope routed_envelope{};
        const bool decoded = decode_gateway(json, &routed_envelope).ok();
        expect(decoded, "gateway_routed_fixture_decodes");
        return decoded ? gateway_client_route_dispatch(routed_envelope, {scratch, 256}, 16, {routed_content, 64},
                                                       {routed_ids, kGatewayBulkDeleteMaximumIds}, &routed_event,
                                                       &routed_payload, gateway_test_message_scratch())
                       : GatewayClientDispatchRouteResult{{}, GatewayClientDispatchRouteError::invalid_input};
    };
    GatewayMessageReactionEvent routed_reaction{};
    expect(
        route_json(utf8_literal(
                R"({"op":0,"d":{"message_id":"77","channel_id":"42","user_id":"9","message_author_id":"5","emoji":{"id":"123","name":"wave","animated":true},"type":1,"burst":true},"s":10,"t":"MESSAGE_REACTION_ADD"})"))
                .ok() &&
            routed_event.dispatch_kind == GatewayClientDispatchKind::message_reaction_add &&
            routed_event.dispatch_payload_bytes == 4 &&
            gateway_client_event_as_message_reaction(routed_event, routed_payload, &routed_reaction) &&
            routed_reaction.message_id == 77 && routed_reaction.channel_id == 42 &&
            routed_reaction.user_id == 9 && routed_reaction.message_author_id == 5 && routed_reaction.emoji_id == 123 &&
            routed_reaction.animated &&
            routed_reaction.type == MessageReactionType::burst &&
            utf8_equal(routed_reaction.name, utf8_literal("wave")),
        "gateway_client_routes_typed_reaction_add_with_owned_name");
    expect(
        route_json(utf8_literal(
                R"({"op":0,"d":{"message_id":"77","channel_id":"42"},"s":11,"t":"MESSAGE_REACTION_REMOVE_ALL"})"))
                .ok() &&
            routed_event.dispatch_kind == GatewayClientDispatchKind::message_reaction_remove_all &&
            routed_payload.count == 0 &&
            gateway_client_event_as_message_reaction(routed_event, routed_payload, &routed_reaction) &&
            routed_reaction.kind == GatewayMessageReactionEventKind::remove_all &&
            routed_reaction.name.bytes == 0,
        "gateway_client_routes_reaction_remove_all_without_emoji_payload");
    expect(
        route_json(utf8_literal(
                R"({"op":0,"d":{"message_id":"77","channel_id":"42","emoji":{"id":null,"name":"👍"}},"s":12,"t":"MESSAGE_REACTION_REMOVE"})"))
                    .event_error == GatewayEventDecodeError::missing_required_field,
        "gateway_client_rejects_reaction_remove_without_user");

    constexpr Utf8View deleted_custom_reactions[] = {
        utf8_literal(R"({"op":0,"d":{"message_id":"77","channel_id":"42","user_id":"9","emoji":{"id":"123","name":null,"animated":true},"type":0},"s":14,"t":"MESSAGE_REACTION_ADD"})"),
        utf8_literal(R"({"op":0,"d":{"message_id":"77","channel_id":"42","user_id":"9","emoji":{"name":null,"id":"123"},"type":1,"burst":true},"s":15,"t":"MESSAGE_REACTION_REMOVE"})"),
        utf8_literal(R"({"op":0,"d":{"message_id":"77","channel_id":"42","emoji":{"id":"123","name":null}},"s":16,"t":"MESSAGE_REACTION_REMOVE_EMOJI"})"),
    };
    for (u32 index = 0; index < 3; ++index) {
        routed_reaction.name = utf8_literal("stale name");
        expect(route_json(deleted_custom_reactions[index]).ok() &&
            routed_payload.count == 0 && routed_event.reaction.name_bytes == 0 &&
            gateway_client_event_as_message_reaction(routed_event, routed_payload, &routed_reaction) &&
            routed_reaction.emoji_id == 123 && routed_reaction.name.bytes == 0 &&
            routed_reaction.message_id == 77 && routed_reaction.channel_id == 42 &&
            routed_reaction.kind == (index == 0 ? GatewayMessageReactionEventKind::add :
                index == 1 ? GatewayMessageReactionEventKind::remove :
                             GatewayMessageReactionEventKind::remove_emoji) &&
            routed_reaction.type == (index == 1 ? MessageReactionType::burst :
                                                 MessageReactionType::normal),
            "gateway_deleted_custom_reaction_null_name_preserves_id_through_dispatch");
    }
    constexpr Utf8View invalid_deleted_custom_reactions[] = {
        utf8_literal(R"({"op":0,"d":{"message_id":"77","channel_id":"42","user_id":"9","emoji":{"id":null,"name":null}},"t":"MESSAGE_REACTION_REMOVE"})"),
        utf8_literal(R"({"op":0,"d":{"message_id":"77","channel_id":"42","user_id":"9","emoji":{"id":null,"name":""}},"t":"MESSAGE_REACTION_REMOVE"})"),
        utf8_literal(R"({"op":0,"d":{"message_id":"77","channel_id":"42","user_id":"9","emoji":{"name":null}},"t":"MESSAGE_REACTION_REMOVE"})"),
        utf8_literal(R"({"op":0,"d":{"message_id":"77","channel_id":"42","user_id":"9","emoji":{"id":"0","name":null}},"t":"MESSAGE_REACTION_REMOVE"})"),
        utf8_literal(R"({"op":0,"d":{"message_id":"77","channel_id":"42","user_id":"9","emoji":{"id":"bad","name":null}},"t":"MESSAGE_REACTION_REMOVE"})"),
        utf8_literal(R"({"op":0,"d":{"message_id":"77","channel_id":"42","user_id":"9","emoji":{"id":"123"}},"t":"MESSAGE_REACTION_REMOVE"})"),
        utf8_literal(R"({"op":0,"d":{"message_id":"77","channel_id":"42","user_id":"9","emoji":{"id":"123","name":""}},"t":"MESSAGE_REACTION_REMOVE"})"),
        utf8_literal(R"({"op":0,"d":{"message_id":"77","channel_id":"42","user_id":"9","emoji":{"id":"123","name":false}},"t":"MESSAGE_REACTION_REMOVE"})"),
        utf8_literal(R"({"op":0,"d":{"message_id":"77","channel_id":"42","user_id":"9","emoji":{"id":"123","name":null,"name":"wave"}},"t":"MESSAGE_REACTION_REMOVE"})"),
        utf8_literal(R"({"op":0,"d":{"message_id":"77","channel_id":"42","user_id":"9","emoji":{"id":"123","name":null},"type":3},"t":"MESSAGE_REACTION_REMOVE"})"),
        utf8_literal(R"({"op":0,"d":{"message_id":"77","channel_id":"42","emoji":{"id":"123","name":null}},"t":"MESSAGE_REACTION_REMOVE"})"),
    };
    for (Utf8View invalid : invalid_deleted_custom_reactions) {
        expect(!route_json(invalid).ok(),
            "gateway_deleted_custom_null_name_does_not_weaken_identity_type_or_required_fields");
    }

    GatewayTypingStartEvent routed_typing{};
    expect(
        route_json(utf8_literal(
                R"({"op":0,"d":{"channel_id":"42","guild_id":"7","user_id":"9","timestamp":1725000000},"s":13,"t":"TYPING_START"})"))
                .ok() &&
            routed_event.dispatch_kind == GatewayClientDispatchKind::typing_start &&
            routed_payload.count == 0 &&
            gateway_client_event_as_typing_start(routed_event, routed_payload, &routed_typing) &&
            routed_typing.channel_id == 42 && routed_typing.guild_id == 7 && routed_typing.user_id == 9 &&
            routed_typing.timestamp_seconds == 1'725'000'000,
        "gateway_client_routes_typed_typing_start_without_transient_payload");

    expect(
        decode_gateway(
            utf8_literal(
                R"({"op":0,"d":{"id":"1","channel_id":"2","author":{"id":"3"},"content":"x","timestamp":"2024-01-01T00:00:00Z","nonce":42},"s":1,"t":"MESSAGE_CREATE"})"),
            &envelope)
                .ok() &&
            gateway_decode_message_create(envelope.data, Slice<u32>{scratch, 256}, 8,
                                          Slice<char>{content, 64}, &message)
                .ok() &&
            message.nonce == 42 && (message.fields & gateway_message_field_nonce) != 0 &&
            decode_gateway(
                utf8_literal(
                    R"({"op":0,"d":{"id":"1","channel_id":"2","author":{"id":"3"},"content":"x","timestamp":"2024-01-01T00:00:00Z","nonce":null},"s":1,"t":"MESSAGE_CREATE"})"),
                &envelope)
                .ok() &&
            gateway_decode_message_create(envelope.data, Slice<u32>{scratch, 256}, 8,
                                          Slice<char>{content, 64}, &message)
                .ok() &&
            message.nonce == 0 && (message.fields & gateway_message_field_nonce) != 0,
        "gateway_message_numeric_and_null_nonce_decode");
    expect(
        decode_gateway(
            utf8_literal(
                R"({"op":0,"d":{"id":"1","channel_id":"2","author":{"id":"3"},"content":"x","timestamp":"2024-01-01T00:00:00Z","nonce":true},"s":1,"t":"MESSAGE_CREATE"})"),
            &envelope)
                .ok() &&
            gateway_decode_message_create(envelope.data, Slice<u32>{scratch, 256}, 8,
                                          Slice<char>{content, 64}, &message)
                    .error == GatewayEventDecodeError::invalid_message_nonce,
        "gateway_message_invalid_nonce_rejected");

    u64 mention_roles[kGatewayMessageMentionRoleMaximumIds]{};
    expect(
        decode_gateway(
            utf8_literal(
                R"({"op":0,"d":{"id":"1270000000000000002","channel_id":"1260000000000000001","author":{"id":"1250000000000000001"},"content":"ping","timestamp":"2024-08-30T12:34:56Z","mention_everyone":true,"mentions":[{"id":"42","username":"self"},{"id":"77","username":"other"}],"mention_roles":["55","66"]},"s":10,"t":"MESSAGE_CREATE"})"),
            &envelope)
                .ok() &&
            gateway_decode_message_create(
                envelope.data, Slice<u32>{scratch, 256}, 16, Slice<char>{content, 64},
                Slice<u64>{mention_roles, kGatewayMessageMentionRoleMaximumIds}, Slice<GatewayMessageNamedUser>{},
                42, &message)
                .ok() &&
            message.mention_everyone && message.mentions_current_user && message.mention_roles.count == 2 &&
            message.mention_roles[0] == 55 && message.mention_roles[1] == 66,
        "gateway_message_mentions_typed_decode");
    u64 routed_role_0 = 0;
    u64 routed_role_1 = 0;
    u64 routed_user_0 = 0;
    u64 routed_user_1 = 0;
    Utf8View routed_user_name_0{};
    Utf8View routed_user_name_1{};
    expect(
        gateway_client_route_dispatch(
            envelope, Slice<u32>{scratch, 256}, 16, Slice<char>{routed_content, 64},
            Slice<u64>{routed_ids, kGatewayBulkDeleteMaximumIds}, 42, &routed_event, &routed_payload, gateway_test_message_scratch())
                .ok() &&
            routed_event.dispatch_kind == GatewayClientDispatchKind::message_create &&
            routed_event.message.content_bytes == 4 && routed_event.message.transient_bytes == 13 &&
            routed_event.message.mention_role_count == 2 && routed_event.message.mention_user_count == 2 &&
            routed_payload.count == 61 &&
            (routed_event.message.mention_flags & gateway_client_message_mention_everyone) != 0 &&
            (routed_event.message.mention_flags & gateway_client_message_mention_current_user) != 0 &&
            gateway_client_event_as_message(routed_event, routed_payload, &routed_message) &&
            routed_message.content.bytes == 4 &&
            gateway_client_event_message_mention_role_at(routed_event, routed_payload, 0, &routed_role_0) &&
            gateway_client_event_message_mention_role_at(routed_event, routed_payload, 1, &routed_role_1) &&
            gateway_client_event_message_mention_user_at(routed_event, routed_payload, 0, &routed_user_0,
                                                         &routed_user_name_0) &&
            gateway_client_event_message_mention_user_at(routed_event, routed_payload, 1, &routed_user_1,
                                                         &routed_user_name_1) &&
            routed_role_0 == 55 && routed_role_1 == 66 && routed_user_0 == 42 &&
            routed_user_name_0.bytes == 4 && routed_user_1 == 77 && routed_user_name_1.bytes == 5,
        "gateway_client_route_mentions_owned_payload");
    expect(gateway_decode_message_create(envelope.data, Slice<u32>{scratch, 256}, 16,
                                         Slice<char>{content, 64}, &message)
                   .ok() &&
               message.mention_roles.count == 0,
           "gateway_message_legacy_decoder_discards_role_storage_safely");

    GatewayEnvelope duplicate_mentions{};
    expect(
        decode_gateway(
            utf8_literal(
                R"({"op":0,"d":{"id":"1","channel_id":"2","author":{"id":"3"},"content":"x","timestamp":"2024-01-01T00:00:00Z","mention_roles":["55","55"]},"s":1,"t":"MESSAGE_CREATE"})"),
            &duplicate_mentions)
                .ok() &&
            gateway_decode_message_create(
                duplicate_mentions.data, Slice<u32>{scratch, 256}, 16, Slice<char>{content, 64},
                Slice<u64>{mention_roles, kGatewayMessageMentionRoleMaximumIds}, Slice<GatewayMessageNamedUser>{},
                42, &message)
                    .error == GatewayEventDecodeError::duplicate_field,
        "gateway_message_duplicate_mention_role_rejected");
    GatewayMessageNamedUser kept_user[1]{};
    expect(gateway_decode_message_create(envelope.data, Slice<u32>{scratch, 256}, 16,
                                         Slice<char>{content, 64}, Slice<u64>{mention_roles, 1},
                                         Slice<GatewayMessageNamedUser>{kept_user, 1}, 77, &message)
                   .ok() &&
               message.mention_roles.count == 1 && message.mention_roles[0] == 55 &&
               message.mention_users.count == 1 && message.mention_users[0].id == 42 &&
               message.mentions_current_user,
           "gateway_message_mentions_past_capacity_truncate_and_still_mention_self");

    expect(decode_gateway(
               utf8_literal(
                   R"({"op":0,"d":{"id":"1","channel_id":"2","content":""},"s":10,"t":"MESSAGE_UPDATE"})"),
               &envelope)
                   .ok() &&
               gateway_decode_message_update(envelope.data, Slice<u32>{scratch, 256}, 8,
                                             Slice<char>{nullptr, 0}, &message)
                   .ok() &&
               message.fields == (gateway_message_field_id | gateway_message_field_channel_id |
                                  gateway_message_field_content) &&
               message.content.bytes == 0 && message.author_id == 0 && message.timestamp_ms == 0,
           "gateway_message_update_absent_vs_empty");
    expect(gateway_client_route_dispatch(
               envelope, Slice<u32>{scratch, 256}, 8, Slice<char>{routed_content, 64},
               Slice<u64>{routed_ids, kGatewayBulkDeleteMaximumIds}, &routed_event, &routed_payload, gateway_test_message_scratch())
                   .ok() &&
               routed_event.dispatch_kind == GatewayClientDispatchKind::message_update &&
               routed_event.dispatch_payload_bytes == 0 &&
               gateway_client_event_as_message(routed_event, routed_payload, &routed_message) &&
               (routed_message.fields & gateway_message_field_content) != 0 &&
               routed_message.content.bytes == 0,
           "gateway_client_route_empty_update_payload");

    struct MessageCase {
        Utf8View json;
        u32 content_capacity;
        GatewayEventDecodeError error;
        const char* name;
    };
    const MessageCase message_cases[]{
        {utf8_literal(R"({"op":0,"d":{"id":"1","channel_id":"2","author":{"id":"3"},"content":"abcd","timestamp":"2024-01-01T00:00:00Z"},"s":1,"t":"MESSAGE_CREATE"})"),
         3, GatewayEventDecodeError::message_content_capacity, "gateway_message_content_capacity"},
        {utf8_literal(R"({"op":0,"d":{"id":1,"channel_id":"2","author":{"id":"3"},"content":"x","timestamp":"2024-01-01T00:00:00Z"},"s":1,"t":"MESSAGE_CREATE"})"),
         64, GatewayEventDecodeError::invalid_message_id, "gateway_message_id_string_required"},
        {utf8_literal(R"({"op":0,"d":{"id":"1","channel_id":"2","author":{},"content":"x","timestamp":"2024-01-01T00:00:00Z"},"s":1,"t":"MESSAGE_CREATE"})"),
         64, GatewayEventDecodeError::invalid_author_id, "gateway_message_author_id_required"},
        {utf8_literal(R"({"op":0,"d":{"id":"1","channel_id":"2","author":{"id":"3"},"content":"x","timestamp":"2023-02-29T00:00:00Z"},"s":1,"t":"MESSAGE_CREATE"})"),
         64, GatewayEventDecodeError::invalid_message_timestamp, "gateway_message_timestamp_reject"},
        {utf8_literal(R"({"op":0,"d":{"id":"1","channel_id":"2"},"s":1,"t":"MESSAGE_CREATE"})"), 64,
         GatewayEventDecodeError::missing_required_field, "gateway_message_create_required_fields"},
    };
    for (const MessageCase& c : message_cases)
        expect(decode_gateway(c.json, &envelope).ok() &&
                   gateway_decode_message_create(envelope.data, Slice<u32>{scratch, 256}, 8,
                                                 Slice<char>{content, c.content_capacity}, &message)
                           .error == c.error,
               c.name);

    u32 rich_structurals[2'048]{};
    char rich_text[32 * 1024]{};
    u64 rich_roles[kGatewayMessageMentionRoleMaximumIds]{};
    u64 rich_member_roles[kGatewayMessageMemberRoleMaximumIds]{};
    GatewayMessageNamedUser rich_users[kGatewayMessageMentionUserMaximum]{};
    GatewayMessageReaction rich_reactions[kGatewayMessageReactionMaximum]{};
    GatewayMessageAttachment rich_attachments[kGatewayMessageAttachmentMaximum]{};
    GatewayMessageEmbed rich_embeds[kGatewayMessageEmbedMaximum]{};
    GatewayMessageEmbedField rich_embed_fields[kGatewayMessageEmbedFieldMaximum]{};
    GatewayMessageSticker rich_stickers[kGatewayMessageStickerMaximum]{};
    GatewayMessageComponent rich_components[kGatewayMessageComponentMaximum]{};
    const GatewayMessageRichScratch rich_scratch{
        Slice<GatewayMessageReaction>{rich_reactions, kGatewayMessageReactionMaximum},
        Slice<GatewayMessageAttachment>{rich_attachments, kGatewayMessageAttachmentMaximum},
        Slice<GatewayMessageEmbed>{rich_embeds, kGatewayMessageEmbedMaximum},
        Slice<GatewayMessageEmbedField>{rich_embed_fields, kGatewayMessageEmbedFieldMaximum},
        Slice<GatewayMessageSticker>{rich_stickers, kGatewayMessageStickerMaximum},
        Slice<GatewayMessageComponent>{rich_components, kGatewayMessageComponentMaximum},
    };
    const Utf8View rich_payload = utf8_literal(
        R"({"op":0,"d":{"id":"900","channel_id":"7","author":{"id":"11","username":"Writer"},"member":{"nick":"Ink","roles":["99","100"]},"mentions":[{"id":"13","username":"Pal"}],"content":"rich","timestamp":"2024-08-30T12:34:56Z","message_reference":{"type":0,"message_id":"800","channel_id":"7","guild_id":"5"},"referenced_message":{"id":"800","channel_id":"7","author":{"id":"12","username":"Source","global_name":"Source Display","avatar":"fedcba9876543210fedcba9876543210"},"content":"the referenced text"},"reactions":[{"count":4,"count_details":{"normal":3,"burst":1},"me":true,"me_burst":false,"emoji":{"id":"44","name":"party","animated":true}},{"count":1,"me":false,"emoji":{"id":null,"name":"🔥"}}],"attachments":[{"id":"70","filename":"clip.mp4","title":"Clip","description":"alt text","content_type":"video/mp4","size":12345,"url":"https://cdn.discordapp.com/attachments/7/70/clip.mp4","width":1280,"height":720,"flags":1,"ephemeral":false}],"embeds":[{"title":"Build","type":"rich","description":"green","url":"https://example.com/build","color":65280,"author":{"name":"CI"},"footer":{"text":"done"},"image":{"url":"https://example.com/original.png","proxy_url":"https://media.discordapp.net/external/fixture/image.png","content_type":"image/png","description":"preview alt","width":640,"height":360,"flags":32},"fields":[{"name":"Target","value":"Release","inline":true}]}],"sticker_items":[{"id":"88","name":"Wave","format_type":2}],"components":[{"type":17,"id":1,"components":[{"type":10,"id":2,"content":"Component markdown"},{"type":1,"id":3,"components":[{"type":2,"id":4,"style":5,"label":"Open","url":"https://example.com"}]}]}]},"s":90,"t":"MESSAGE_CREATE"})");
    const bool rich_envelope_decoded =
        gateway_decode_envelope(rich_payload, Slice<u32>{rich_structurals, 2'048}, 32, &envelope).ok();
    const GatewayEventDecodeResult rich_decoded =
        rich_envelope_decoded
            ? gateway_decode_message_create(
                  envelope.data, Slice<u32>{rich_structurals, 2'048}, 32, Slice<char>{rich_text, 32 * 1024},
                  Slice<u64>{rich_roles, kGatewayMessageMentionRoleMaximumIds},
                  Slice<u64>{rich_member_roles, kGatewayMessageMemberRoleMaximumIds},
                  Slice<GatewayMessageNamedUser>{rich_users, kGatewayMessageMentionUserMaximum},
                  rich_scratch, 11, &message)
            : GatewayEventDecodeResult{};
    expect(rich_decoded.ok() && message.reference.state == GatewayMessageReferenceState::available &&
               message.reference.message_id == 800 && message.reference.author_id == 12 &&
               utf8_equal(message.reference.author_name, utf8_literal("Source Display")) &&
               utf8_equal(message.reference.author_avatar_hash,
                          utf8_literal("fedcba9876543210fedcba9876543210")) &&
               utf8_equal(message.reference.content, utf8_literal("the referenced text")) &&
               message.reactions.count == 2 && message.reactions[0].emoji_id == 44 &&
               message.reactions[0].normal_count == 3 && message.reactions[0].burst_count == 1 &&
               message.reactions[0].me && message.reactions[0].animated && message.attachments.count == 1 &&
               message.attachments[0].size == 12'345 && message.attachments[0].width == 1'280 &&
               message.attachments[0].height == 720 &&
               utf8_equal(message.attachments[0].filename, utf8_literal("clip.mp4")) &&
               message.embeds.count == 1 && message.embeds[0].type == GatewayMessageEmbedType::rich &&
               message.embeds[0].field_count == 1 && message.embed_fields.count == 1 &&
               message.embeds[0].image.width == 640 && message.embeds[0].image.height == 360 &&
               message.embeds[0].image.flags == 32 && message.embeds[0].image.has_width &&
               message.embeds[0].image.has_height &&
               utf8_equal(message.embeds[0].image.proxy_url,
                          utf8_literal("https://media.discordapp.net/external/fixture/image.png")) &&
               utf8_equal(message.embeds[0].image.description, utf8_literal("preview alt")) &&
               utf8_equal(message.embed_fields[0].value, utf8_literal("Release")) &&
               message.embed_fields[0].inline_field && message.stickers.count == 1 &&
               message.stickers[0].format_type == 2 && message.components.count == 4 &&
               message.components[0].parent == 0xFFFFu && message.components[1].parent == 0 &&
               message.components[2].parent == 0 && message.components[3].parent == 2 &&
               message.rich_truncations == 0 && message.member_roles.count == 2 &&
               message.member_roles[0] == 99 && message.member_roles[1] == 100 &&
               (message.fields & gateway_message_field_member) != 0,
           "gateway_message_rich_resource_fields");
    expect(rich_decoded.ok() && utf8_equal(message.member_nick, utf8_literal("Ink")) &&
               message.member_nick.data == message.author_name.data + message.author_name.bytes &&
               message.mention_users.count == 1 &&
               utf8_equal(message.mention_users[0].name, utf8_literal("Pal")),
           "gateway_message_member_nick_follows_the_author_name");

    char rich_owned_payload[32 * 1024]{};
    ConstSlice<u8> packed_rich_payload{};
    // The standalone decode above rescanned the shared index; the route needs the frame's own.
    gateway_decode_envelope(rich_payload, Slice<u32>{rich_structurals, 2'048}, 32, &envelope);
    const GatewayClientDispatchRouteResult rich_routed = gateway_client_route_dispatch(
        envelope, Slice<u32>{rich_structurals, 2'048}, 32, Slice<char>{rich_text, 32 * 1024},
        Slice<u64>{routed_ids, kGatewayBulkDeleteMaximumIds}, 11, &routed_event, &packed_rich_payload, gateway_test_message_scratch());
    bool rich_payload_copied = rich_routed.ok() && packed_rich_payload.count <= sizeof(rich_owned_payload);
    if (rich_payload_copied) {
        for (u32 byte = 0; byte < packed_rich_payload.count; ++byte) {
            rich_owned_payload[byte] = static_cast<char>(packed_rich_payload[byte]);
            rich_text[byte] = 0;
        }
    }
    const ConstSlice<u8> owned_rich_payload{reinterpret_cast<const u8*>(rich_owned_payload),
                                            rich_payload_copied ? packed_rich_payload.count : 0};
    memset(rich_reactions, 0xA5, sizeof(rich_reactions));
    memset(rich_attachments, 0xA5, sizeof(rich_attachments));
    memset(rich_embeds, 0xA5, sizeof(rich_embeds));
    memset(rich_embed_fields, 0xA5, sizeof(rich_embed_fields));
    memset(rich_stickers, 0xA5, sizeof(rich_stickers));
    memset(rich_components, 0xA5, sizeof(rich_components));
    const bool rich_unpacked =
        rich_payload_copied &&
        gateway_client_event_as_message(routed_event, owned_rich_payload, rich_scratch, &routed_message);
    u64 routed_member_role_0 = 0;
    u64 routed_member_role_1 = 0;
    expect(
        rich_unpacked && routed_event.message.rich_payload_bytes > sizeof(GatewayClientMessageRichHeader) &&
            routed_event.message.member_role_count == 2 &&
            gateway_client_event_message_member_role_at(routed_event, owned_rich_payload, 0,
                                                        &routed_member_role_0) &&
            gateway_client_event_message_member_role_at(routed_event, owned_rich_payload, 1,
                                                        &routed_member_role_1) &&
            routed_member_role_0 == 99 && routed_member_role_1 == 100 &&
            routed_message.reference.state == GatewayMessageReferenceState::available &&
            routed_message.reference.message_id == 800 &&
            utf8_equal(routed_message.reference.author_name, utf8_literal("Source Display")) &&
            utf8_equal(routed_message.reference.author_avatar_hash,
                       utf8_literal("fedcba9876543210fedcba9876543210")) &&
            routed_message.reactions.count == 2 && routed_message.reactions[0].emoji_id == 44 &&
            routed_message.reactions[0].me &&
            utf8_equal(routed_message.reactions[1].name, utf8_literal("🔥")) &&
            routed_message.attachments.count == 1 &&
            utf8_equal(routed_message.attachments[0].filename, utf8_literal("clip.mp4")) &&
            routed_message.embeds.count == 1 && routed_message.embed_fields.count == 1 &&
            routed_message.embeds[0].image.width == 640 && routed_message.embeds[0].image.height == 360 &&
            utf8_equal(routed_message.embeds[0].image.proxy_url,
                       utf8_literal("https://media.discordapp.net/external/fixture/image.png")) &&
            utf8_equal(routed_message.embed_fields[0].value, utf8_literal("Release")) &&
            routed_message.stickers.count == 1 && routed_message.components.count == 4 &&
            routed_message.components[3].parent == 2,
        "gateway_client_route_rich_pointer_free_payload");
    Utf8View routed_nick{};
    u64 routed_mention_id = 0;
    Utf8View routed_mention_name{};
    expect(rich_unpacked && routed_event.message.member_nick_bytes == 3 &&
               gateway_client_event_message_member_nick(routed_event, owned_rich_payload, &routed_nick) &&
               utf8_equal(routed_nick, utf8_literal("Ink")) &&
               utf8_equal(routed_message.member_nick, utf8_literal("Ink")) &&
               gateway_client_event_message_mention_user_at(routed_event, owned_rich_payload, 0,
                                                            &routed_mention_id, &routed_mention_name) &&
               routed_mention_id == 13 && utf8_equal(routed_mention_name, utf8_literal("Pal")),
           "gateway_client_route_carries_the_member_nick");
    const auto scratch_poisoned = [](const void* pointer, u32 bytes) noexcept {
        const auto* data = static_cast<const u8*>(pointer);
        for (u32 index = 0; index < bytes; ++index) {
            if (data[index] != 0xA5) return false;
        }
        return true;
    };
    expect(rich_unpacked && !rich_reactions[0].me_burst && !rich_reactions[1].animated &&
               !rich_attachments[0].ephemeral && !rich_embeds[0].thumbnail.has_width &&
               !rich_embeds[0].video.has_height && rich_embed_fields[0].embed_index == 0 &&
               rich_stickers[0].format_type == 2 && !rich_components[3].has_accent_color &&
               scratch_poisoned(rich_reactions + 2, sizeof(rich_reactions) - 2 * sizeof(*rich_reactions)) &&
               scratch_poisoned(rich_attachments + 1, sizeof(rich_attachments) - sizeof(*rich_attachments)) &&
               scratch_poisoned(rich_embeds + 1, sizeof(rich_embeds) - sizeof(*rich_embeds)) &&
               scratch_poisoned(rich_embed_fields + 1, sizeof(rich_embed_fields) - sizeof(*rich_embed_fields)) &&
               scratch_poisoned(rich_stickers + 1, sizeof(rich_stickers) - sizeof(*rich_stickers)) &&
               scratch_poisoned(rich_components + 4, sizeof(rich_components) - 4 * sizeof(*rich_components)),
           "gateway_client_rich_decode_clears_used_fields_and_preserves_poisoned_tails");

    constexpr Utf8View deleted_custom_snapshot_payloads[] = {
        utf8_literal(R"({"op":0,"d":{"id":"900","channel_id":"7","author":{"id":"11"},"content":"","timestamp":"2024-08-30T12:34:56Z","reactions":[{"count":4,"count_details":{"normal":3,"burst":1},"me":true,"me_burst":true,"emoji":{"id":"44","name":null,"animated":true}}]},"s":92,"t":"MESSAGE_CREATE"})"),
        utf8_literal(R"({"op":0,"d":{"id":"900","channel_id":"7","reactions":[{"count":4,"count_details":{"normal":3,"burst":1},"me":true,"me_burst":true,"emoji":{"name":null,"id":"44","animated":true}}]},"s":93,"t":"MESSAGE_UPDATE"})"),
    };
    for (Utf8View snapshot_payload : deleted_custom_snapshot_payloads) {
        bool snapshot_ok = gateway_decode_envelope(snapshot_payload,
            {rich_structurals, 2'048}, 32, &envelope).ok() &&
            gateway_client_route_dispatch(envelope, {rich_structurals, 2'048}, 32,
                {rich_text, 32 * 1024}, {routed_ids, kGatewayBulkDeleteMaximumIds},
                11, &routed_event, &packed_rich_payload, gateway_test_message_scratch()).ok() &&
            packed_rich_payload.count <= sizeof(rich_owned_payload);
        if (snapshot_ok) {
            for (u32 byte = 0; byte < packed_rich_payload.count; ++byte) {
                rich_owned_payload[byte] = static_cast<char>(packed_rich_payload[byte]);
                rich_text[byte] = 0;
            }
        }
        const ConstSlice<u8> snapshot_owned{
            reinterpret_cast<const u8*>(rich_owned_payload),
            snapshot_ok ? packed_rich_payload.count : 0};
        memset(rich_reactions, 0xA5, sizeof(rich_reactions));
        snapshot_ok = snapshot_ok && gateway_client_event_as_message(
            routed_event, snapshot_owned, rich_scratch, &routed_message);
        expect(snapshot_ok && (routed_message.fields & gateway_message_field_reactions) &&
            routed_message.reactions.count == 1 && routed_message.reactions[0].emoji_id == 44 &&
            routed_message.reactions[0].name.bytes == 0 &&
            routed_message.reactions[0].count == 4 && routed_message.reactions[0].normal_count == 3 &&
            routed_message.reactions[0].burst_count == 1 && routed_message.reactions[0].me &&
            routed_message.reactions[0].me_burst && routed_message.reactions[0].animated,
            "gateway_custom_null_name_full_snapshot_create_update_survives_owned_transport");
    }
    constexpr Utf8View invalid_deleted_custom_snapshots[] = {
        utf8_literal(R"({"op":0,"d":{"id":"900","channel_id":"7","reactions":[{"count":1,"me":false,"emoji":{"id":null,"name":null}}]},"t":"MESSAGE_UPDATE"})"),
        utf8_literal(R"({"op":0,"d":{"id":"900","channel_id":"7","reactions":[{"count":1,"me":false,"emoji":{"id":null,"name":""}}]},"t":"MESSAGE_UPDATE"})"),
        utf8_literal(R"({"op":0,"d":{"id":"900","channel_id":"7","reactions":[{"count":1,"me":false,"emoji":{"id":"44","name":""}}]},"t":"MESSAGE_UPDATE"})"),
        utf8_literal(R"({"op":0,"d":{"id":"900","channel_id":"7","reactions":[{"count":1,"me":false,"emoji":{"id":"44"}}]},"t":"MESSAGE_UPDATE"})"),
        utf8_literal(R"({"op":0,"d":{"id":"900","channel_id":"7","reactions":[{"count":1,"me":false,"emoji":{"id":"0","name":null}}]},"t":"MESSAGE_UPDATE"})"),
        utf8_literal(R"({"op":0,"d":{"id":"900","channel_id":"7","reactions":[{"count":1,"me":false,"emoji":{"id":"bad","name":null}}]},"t":"MESSAGE_UPDATE"})"),
        utf8_literal(R"({"op":0,"d":{"id":"900","channel_id":"7","reactions":[{"count":1,"me":false,"emoji":{"id":"44","name":false}}]},"t":"MESSAGE_UPDATE"})"),
        utf8_literal(R"({"op":0,"d":{"id":"900","channel_id":"7","reactions":[{"count":1,"me":false,"emoji":{"id":"44","name":null,"name":"wave"}}]},"t":"MESSAGE_UPDATE"})"),
        utf8_literal(R"({"op":0,"d":{"id":"900","channel_id":"7","reactions":[{"count":1,"count_details":{"normal":2,"burst":0},"me":false,"emoji":{"id":"44","name":null}}]},"t":"MESSAGE_UPDATE"})"),
    };
    for (Utf8View invalid_snapshot : invalid_deleted_custom_snapshots) {
        expect(gateway_decode_envelope(invalid_snapshot, {rich_structurals, 2'048}, 32,
            &envelope).ok() && !gateway_client_route_dispatch(envelope,
                {rich_structurals, 2'048}, 32, {rich_text, 32 * 1024},
                {routed_ids, kGatewayBulkDeleteMaximumIds}, 11,
                &routed_event, &packed_rich_payload, gateway_test_message_scratch()).ok(),
            "gateway_full_snapshot_null_custom_does_not_allow_empty_missing_or_malformed_identity");
    }

    const Utf8View deleted_reference_payload = utf8_literal(
        R"({"op":0,"d":{"id":"901","channel_id":"7","author":{"id":"11"},"content":"reply","timestamp":"2024-08-30T12:34:56Z","message_reference":{"message_id":"801","channel_id":"7"},"referenced_message":null,"reactions":[],"attachments":[],"embeds":[],"sticker_items":[],"components":[]},"s":91,"t":"MESSAGE_CREATE"})");
    expect(decode_gateway(deleted_reference_payload, &envelope).ok() &&
               gateway_decode_message_create(
                   envelope.data, Slice<u32>{rich_structurals, 2'048}, 32,
                   Slice<char>{rich_text, 32 * 1024},
                   Slice<u64>{rich_roles, kGatewayMessageMentionRoleMaximumIds},
                   Slice<u64>{rich_member_roles, kGatewayMessageMemberRoleMaximumIds},
                   Slice<GatewayMessageNamedUser>{rich_users, kGatewayMessageMentionUserMaximum},
                   rich_scratch, 11, &message)
                   .ok() &&
               message.reference.state == GatewayMessageReferenceState::deleted &&
               message.reactions.count == 0 && message.attachments.count == 0 &&
               message.embeds.count == 0 && message.stickers.count == 0 && message.components.count == 0,
           "gateway_message_rich_empty_and_deleted_reference");

    GatewayMessageDeleteEvent deleted{};
    expect(
        decode_gateway(
            utf8_literal(
                R"({"op":0,"d":{"id":"123","channel_id":"456","guild_id":"789"},"s":1,"t":"MESSAGE_DELETE"})"),
            &envelope)
                .ok() &&
            gateway_decode_message_delete(envelope.document, envelope.data, 8, &deleted).ok() &&
            deleted.id == 123 && deleted.channel_id == 456,
        "gateway_message_delete_typed_decode");

    u64 ids[3]{};
    GatewayMessageBulkDeleteEvent bulk{};
    // The routed payload and its unpacking below hold the decoded IDs, the escaped third one included.
    expect(decode_gateway(utf8_literal(
                              R"({"op":0,"d":{"ids":["1","2","\u0033"],"channel_id":"456"},"s":1,"t":"MESSAGE_DELETE_BULK"})"),
                          &envelope)
                   .ok() &&
               gateway_client_route_dispatch(
                   envelope, Slice<u32>{scratch, 256}, 8, Slice<char>{routed_content, 64},
                   Slice<u64>{routed_ids, kGatewayBulkDeleteMaximumIds}, &routed_event, &routed_payload,
                   gateway_test_message_scratch())
                   .ok() &&
               routed_event.dispatch_kind == GatewayClientDispatchKind::message_bulk_delete &&
               routed_event.dispatch_payload_bytes == 3 * sizeof(u64),
           "gateway_client_route_bulk_owned_payload");
    u64 unpacked_ids[3]{};
    GatewayMessageBulkDeleteEvent unpacked_bulk{};
    expect(gateway_client_event_as_message_bulk_delete(routed_event, routed_payload,
                                                       Slice<u64>{unpacked_ids, 3}, &unpacked_bulk) &&
               unpacked_bulk.channel_id == 456 && unpacked_bulk.id_count == 3 && unpacked_ids[0] == 1 &&
               unpacked_ids[1] == 2 && unpacked_ids[2] == 3,
           "gateway_client_unpack_bulk_payload");
    expect(gateway_decode_message_bulk_delete(envelope.document, envelope.data, 8, Slice<u64>{ids, 2}, &bulk)
                   .error == GatewayEventDecodeError::message_id_capacity,
           "gateway_message_bulk_delete_capacity");
    expect(
        decode_gateway(
            utf8_literal(R"({"op":0,"d":{"ids":[],"channel_id":"456"},"s":1,"t":"MESSAGE_DELETE_BULK"})"),
            &envelope)
                .ok() &&
            gateway_decode_message_bulk_delete(envelope.document, envelope.data, 8, Slice<u64>{ids, 3}, &bulk)
                    .error == GatewayEventDecodeError::invalid_message_ids,
        "gateway_message_bulk_delete_nonempty");

    u32 array_structurals[16]{};
    const Utf8View array_input = utf8_literal("[1,{\"x\":2},3]");
    const JsonScanResult array_scan =
        json_scan_structurals_avx1(array_input, Slice<u32>{array_structurals, 16});
    const JsonReadResult array_read = json_visit_root_array(
        array_input, ConstSlice<u32>{array_structurals, array_scan.count}, 8, nullptr, nullptr);
    expect(array_scan.ok() && array_read.ok() && array_read.member_count == 3, "json_root_array_visit");

    expect(
        decode_gateway(utf8_literal(R"({"op":0,"d":{"future":true},"s":11,"t":"FUTURE_EVENT"})"), &envelope)
                .ok() &&
            gateway_client_route_dispatch(
                envelope, Slice<u32>{scratch, 256}, 8, Slice<char>{routed_content, 64},
                Slice<u64>{routed_ids, kGatewayBulkDeleteMaximumIds}, &routed_event, &routed_payload, gateway_test_message_scratch())
                .ok() &&
            routed_event.dispatch_kind == GatewayClientDispatchKind::unknown &&
            routed_event.event_name_bytes == 12 && routed_payload.count == 0,
        "gateway_client_route_unknown_metadata_only");

    MessageRecord records[4]{};
    u32 order[4]{};
    u8 text[128]{};
    MessageStore store{};
    message_store_initialize(&store, Slice<MessageRecord>{records, 4}, Slice<u32>{order, 4},
                             Slice<u8>{text, 128});
    constexpr u32 reconcile_create_fields = gateway_message_field_id | gateway_message_field_channel_id |
                                            gateway_message_field_author_id |
                                            gateway_message_field_content | gateway_message_field_timestamp;
    const GatewayMessageEvent create_event{
        1, 2,
        3, 1'725'012'296'789ull,
        0, utf8_literal("first"),
        1, reconcile_create_fields | gateway_message_field_edited_timestamp | gateway_message_field_flags,
    };
    const MessageReconcileResult inserted = message_reconcile_create(&store, create_event);
    const GatewayMessageEvent partial_update{
        1,
        2,
        0,
        0,
        0,
        Utf8View{},
        9,
        gateway_message_field_id | gateway_message_field_channel_id | gateway_message_field_flags |
            gateway_message_field_edited_timestamp,
    };
    const MessageReconcileResult updated = message_reconcile_update(&store, partial_update);
    const MessageRecord* updated_record = message_store_resolve(store, updated.handle);
    expect(inserted.ok() && inserted.inserted && updated.ok() && !updated.inserted && updated_record &&
               updated_record->author_id == 3 && updated_record->timestamp_ms == 1'725'012'296'789ull &&
               updated_record->edited_timestamp_ms == 0 && updated_record->flags == 9 &&
               utf8_equal(message_store_content(store, updated.handle), utf8_literal("first")),
           "gateway_message_reconcile_partial_merge");
    expect(message_reconcile_update(
               &store, GatewayMessageEvent{1, 99, 0, 0, 0, Utf8View{}, 0,
                                           gateway_message_field_id | gateway_message_field_channel_id})
                       .error == MessageReconcileError::channel_mismatch &&
               message_reconcile_update(
                   &store, GatewayMessageEvent{999, 2, 0, 0, 0, Utf8View{}, 0,
                                               gateway_message_field_id | gateway_message_field_channel_id})
                       .error == MessageReconcileError::not_found,
           "gateway_message_reconcile_update_guards");
    expect(message_reconcile_create(&store, GatewayMessageEvent{2, 2, 4, 2, 0, utf8_literal("second"), 0,
                                                                reconcile_create_fields})
                   .ok() &&
               message_reconcile_create(&store, GatewayMessageEvent{3, 8, 5, 3, 0, utf8_literal("third"), 0,
                                                                    reconcile_create_fields})
                   .ok(),
           "gateway_message_reconcile_more_creates");
    expect(message_reconcile_delete(&store, GatewayMessageDeleteEvent{1, 8}).error ==
               MessageReconcileError::channel_mismatch,
           "gateway_message_reconcile_delete_channel_guard");
}

void test_gateway_lifecycle() noexcept {
    GatewayLifecycle lifecycle{};
    gateway_lifecycle_initialize(&lifecycle);
    expect(gateway_lifecycle_connected(&lifecycle, false).ok() &&
               lifecycle.phase == GatewayLifecyclePhase::awaiting_hello,
           "gateway_lifecycle_connected");
    GatewayLifecycle pre_hello = lifecycle;
    expect(gateway_lifecycle_reconnect_requested(&pre_hello).action ==
               GatewayLifecycleAction::reconnect_identify,
           "gateway_reconnect_before_hello");

    const GatewayLifecycleStep hello = gateway_lifecycle_hello(&lifecycle, GatewayHello{45000}, 0, 1000);
    expect(hello.ok() && hello.action == GatewayLifecycleAction::send_identify &&
               lifecycle.next_heartbeat_ms == 1000 && lifecycle.phase == GatewayLifecyclePhase::awaiting_session,
           "gateway_lifecycle_hello_identify");
    expect(gateway_lifecycle_hello(&lifecycle, GatewayHello{45000}, 0, 1000).error ==
               GatewayLifecycleError::invalid_state,
           "gateway_lifecycle_duplicate_hello");

    u8 heartbeat[128]{};
    const GatewayQosPayload both = gateway_qos_payload(gateway_qos_foregrounded | gateway_qos_rtc_connected);
    GatewayWriteResult written =
        gateway_write_heartbeat(lifecycle, &both, Slice<u8>{heartbeat, static_cast<u32>(sizeof(heartbeat))});
    expect(written.ok() &&
               bytes_equal(ConstSlice<u8>{heartbeat, written.bytes},
                           byte_literal(R"({"op":40,"d":{"seq":0,"qos":{"active":true,"ver":31,"reasons":["foregrounded","rtc_connected"]}}})")),
           "gateway_qos_heartbeat_before_any_event");
    expect(gateway_write_heartbeat(lifecycle, &both, Slice<u8>{heartbeat, written.bytes - 1}).error ==
               GatewayLifecycleError::output_too_small,
           "gateway_heartbeat_output_bound");
    const GatewayQosPayload idle = gateway_qos_payload(0);
    const GatewayQosPayload calling = gateway_qos_payload(gateway_qos_rtc_connected);
    const auto heartbeat_equal = [&](const GatewayQosPayload* qos, ConstSlice<u8> expected) noexcept {
        const GatewayWriteResult result =
            gateway_write_heartbeat(lifecycle, qos, Slice<u8>{heartbeat, static_cast<u32>(sizeof(heartbeat))});
        return result.ok() && bytes_equal(ConstSlice<u8>{heartbeat, result.bytes}, expected);
    };
    expect(heartbeat_equal(&idle, byte_literal(R"({"op":40,"d":{"seq":0,"qos":{"active":false,"ver":31,"reasons":[]}}})")) &&
               heartbeat_equal(&calling, byte_literal(R"({"op":40,"d":{"seq":0,"qos":{"active":true,"ver":31,"reasons":["rtc_connected"]}}})")) &&
               heartbeat_equal(nullptr, byte_literal(R"({"op":40,"d":{"seq":0,"qos":null}})")),
           "gateway_qos_heartbeat_payloads");

    // The QoS payload follows the desktop client: activity anywhere in an
    // interval is reported, becoming active sends at once in a session.
    GatewayQosState qos{};
    GatewayQosPayload taken{};
    const GatewayQosPayload focused = gateway_qos_payload(gateway_qos_foregrounded);
    expect(!gateway_qos_take(&qos, &taken) && !gateway_qos_update(&qos, idle, true) &&
               gateway_qos_take(&qos, &taken) && taken == idle,
           "gateway_qos_initial_inactive_state");
    expect(gateway_qos_update(&qos, focused, true) && gateway_qos_take(&qos, &taken) && taken == focused &&
               gateway_qos_take(&qos, &taken) && taken == focused,
           "gateway_qos_becoming_active_sends_now");
    expect(!gateway_qos_update(&qos, calling, true) && gateway_qos_take(&qos, &taken) && taken == both &&
               gateway_qos_take(&qos, &taken) && taken == calling,
           "gateway_qos_merges_reasons_for_the_interval");
    expect(!gateway_qos_update(&qos, idle, true) && gateway_qos_take(&qos, &taken) && taken == calling &&
               gateway_qos_take(&qos, &taken) && taken == idle,
           "gateway_qos_inactive_reported_after_the_active_interval");
    expect(!gateway_qos_update(&qos, focused, false) && gateway_qos_take(&qos, &taken) && taken == focused,
           "gateway_qos_no_immediate_heartbeat_without_session");
    GatewayQosState pending{};
    gateway_qos_update(&pending, idle, false);
    expect(gateway_qos_update(&pending, focused, true) && (gateway_qos_send_now(&pending), true) &&
               gateway_qos_take(&pending, &taken) && taken == focused && gateway_qos_take(&pending, &taken) &&
               taken == idle && gateway_qos_take(&pending, &taken) && taken == focused,
           "gateway_qos_second_immediate_heartbeat_consumes_when_written");
    char time_spent[256]{};
    const GatewayCommandWriteResult announced = gateway_write_time_spent_session(
        1'700'000'000'123ull, utf8_literal("0123abcd-4567-4890-a123-456789abcdef"),
        utf8_literal("00112233-4455-6677-8899-aabbccddeeff"),
        Slice<u8>{reinterpret_cast<u8*>(time_spent), static_cast<u32>(sizeof(time_spent))});
    expect(announced.ok() &&
               utf8_equal({time_spent, announced.bytes},
                          utf8_literal(R"({"op":41,"d":{"initialization_timestamp":1700000000123,"session_id":"0123abcd-4567-4890-a123-456789abcdef","client_launch_id":"00112233-4455-6677-8899-aabbccddeeff"}})")) &&
               gateway_write_time_spent_session(1, utf8_literal("x"), utf8_literal("00112233-4455-6677-8899-aabbccddeeff"),
                                                Slice<u8>{reinterpret_cast<u8*>(time_spent), 256})
                       .error == GatewayCommandError::invalid_input &&
               gateway_write_time_spent_session(1'700'000'000'123ull, utf8_literal("0123abcd-4567-4890-a123-456789abcdef"),
                                                utf8_literal("00112233-4455-6677-8899-aabbccddeeff"),
                                                Slice<u8>{reinterpret_cast<u8*>(time_spent), announced.bytes - 1})
                       .error == GatewayCommandError::output_too_small,
           "gateway_time_spent_session_write");

    expect(gateway_lifecycle_tick(&lifecycle, 999).action == GatewayLifecycleAction::none,
           "gateway_heartbeat_before_deadline");
    const GatewayLifecycleStep first_heartbeat = gateway_lifecycle_tick(&lifecycle, 1000);
    expect(first_heartbeat.action == GatewayLifecycleAction::send_heartbeat &&
               lifecycle.next_heartbeat_ms == 46000 && lifecycle.awaiting_heartbeat_ack,
           "gateway_first_heartbeat");
    expect(gateway_lifecycle_heartbeat_acknowledged(&lifecycle).ok() && !lifecycle.awaiting_heartbeat_ack,
           "gateway_heartbeat_ack");
    expect(gateway_lifecycle_dispatch(&lifecycle, ~0ull).ok() && lifecycle.has_sequence,
           "gateway_dispatch_sequence_tracking");
    written = gateway_write_heartbeat(lifecycle, &idle, Slice<u8>{heartbeat, static_cast<u32>(sizeof(heartbeat))});
    expect(written.ok() &&
               bytes_equal(ConstSlice<u8>{heartbeat, written.bytes},
                           byte_literal(R"({"op":40,"d":{"seq":18446744073709551615,"qos":{"active":false,"ver":31,"reasons":[]}}})")),
           "gateway_heartbeat_u64_sequence");

    const u64 regular_deadline = lifecycle.next_heartbeat_ms;
    expect(gateway_lifecycle_heartbeat_requested(&lifecycle).action ==
                   GatewayLifecycleAction::send_heartbeat &&
               lifecycle.next_heartbeat_ms == regular_deadline,
           "gateway_server_heartbeat_request");
    expect(gateway_lifecycle_heartbeat_acknowledged(&lifecycle).ok(), "gateway_server_heartbeat_ack");
    expect(gateway_lifecycle_session_ready(&lifecycle).ok() &&
               lifecycle.phase == GatewayLifecyclePhase::ready && lifecycle.resume_available,
           "gateway_session_ready");
    expect(gateway_lifecycle_tick(&lifecycle, regular_deadline).action ==
               GatewayLifecycleAction::send_heartbeat,
           "gateway_regular_heartbeat");
    expect(gateway_lifecycle_tick(&lifecycle, lifecycle.next_heartbeat_ms).action ==
                   GatewayLifecycleAction::reconnect_resume &&
               lifecycle.phase == GatewayLifecyclePhase::reconnecting,
           "gateway_missing_ack_resume");

    expect(gateway_lifecycle_connected(&lifecycle, true).ok(), "gateway_resume_reconnected");
    const GatewayLifecycleStep resume_hello =
        gateway_lifecycle_hello(&lifecycle, GatewayHello{45000}, 0xFFFFFFFFu, 5000);
    expect(resume_hello.action == GatewayLifecycleAction::send_resume &&
               lifecycle.next_heartbeat_ms == 49999,
           "gateway_resume_and_full_jitter");
    expect(gateway_lifecycle_invalid_session(&lifecycle, true).action ==
               GatewayLifecycleAction::reconnect_resume,
           "gateway_invalid_session_resumable");
    expect(gateway_lifecycle_connected(&lifecycle, true).ok() &&
               gateway_lifecycle_hello(&lifecycle, GatewayHello{45000}, 0, 6000).action ==
                   GatewayLifecycleAction::send_resume,
           "gateway_second_resume_attempt");
    expect(gateway_lifecycle_invalid_session(&lifecycle, false).action ==
                   GatewayLifecycleAction::reconnect_identify &&
               !lifecycle.resume_available && !lifecycle.has_sequence,
           "gateway_invalid_session_reidentify");

    // 4000 and 4008 resume, 4007 and 4009 need a new session, a server going away (1000, 1001, 1006) reconnects,
    // and the fatal codes stop.
    using Close = GatewayCloseDisposition;
    const struct {
        u16 code;
        Close disposition;
    } closes[]{{4000, Close::resume},     {4008, Close::resume}, {4007, Close::reidentify}, {4009, Close::reidentify},
               {1000, Close::resume},     {1001, Close::resume}, {1006, Close::resume},     {4004, Close::stop},
               {4010, Close::stop},       {4011, Close::stop},   {4012, Close::stop},       {4013, Close::stop},
               {4014, Close::stop}};
    bool classified = true;
    for (const auto& row : closes)
        classified = classified && gateway_classify_close(row.code) == row.disposition;
    expect(classified, "gateway_close_codes_resume_reidentify_reconnect_or_stop");
    expect(!gateway_resume_expired(0, 1'000'000) && !gateway_resume_expired(1'000, 181'000) &&
               gateway_resume_expired(1'000, 181'001) && !gateway_resume_expired(5'000, 1'000),
           "gateway_resume_expires_after_three_minutes");

    GatewayLifecycle close_state{};
    gateway_lifecycle_initialize(&close_state);
    expect(gateway_lifecycle_connected(&close_state, false).ok() &&
               gateway_lifecycle_closed(&close_state, 4004).action == GatewayLifecycleAction::stop &&
               close_state.phase == GatewayLifecyclePhase::idle,
           "gateway_close_fatal_stops");
}

void test_gateway_runtime() noexcept {
    GatewayReady ready{};
    ready.session_id = JsonString{utf8_literal("session\\u0031"), 0, true};
    ready.resume_gateway_url = JsonString{utf8_literal("wss:\\/\\/gateway.discord.gg"), 0, true};
    GatewayResumeState resume{};
    const GatewayResumeCaptureError captured = gateway_resume_capture(&resume, ready, 0x123456789ull);
    expect(captured == GatewayResumeCaptureError::none && resume.valid && resume.session_id_bytes == 8 &&
               resume.resume_url_bytes == 24 && resume.session_id[7] == '1' &&
               resume.resume_url[3] == ':' && resume.sequence == 0x123456789ull &&
               gateway_resume_validate(resume),
           "gateway_resume_capture");

    GatewayResumeState invalid_resume = resume;
    invalid_resume.resume_url[0] = 'h';
    expect(!gateway_resume_validate(invalid_resume), "gateway_resume_validate_scheme");
    invalid_resume = resume;
    invalid_resume.session_id_bytes = kGatewaySessionIdCapacity;
    expect(!gateway_resume_validate(invalid_resume), "gateway_resume_validate_bounds");

    char oversized_id[kGatewaySessionIdCapacity];
    memset(oversized_id, 'x', sizeof(oversized_id));
    GatewayReady oversized = ready;
    oversized.session_id = JsonString{Utf8View{oversized_id, kGatewaySessionIdCapacity}, 0, false};
    const u64 preserved_sequence = resume.sequence;
    expect(gateway_resume_capture(&resume, oversized, 7) ==
                   GatewayResumeCaptureError::session_id_too_large &&
               resume.valid && resume.sequence == preserved_sequence,
           "gateway_resume_capture_atomic_bound");
    gateway_resume_clear(&resume);
    bool resume_zero = true;
    for (u32 index = 0; index < sizeof(resume); ++index)
        resume_zero = resume_zero && reinterpret_cast<const u8*>(&resume)[index] == 0;
    expect(resume_zero, "gateway_resume_clear");

    // HELLO's interval is held to 1 s .. 10 min.
    {
        GatewayLifecycle slow{}, fast{};
        gateway_lifecycle_connected(&slow, false);
        gateway_lifecycle_connected(&fast, false);
        gateway_lifecycle_hello(&slow, GatewayHello{4'000'000'000u}, 0, 1'000);
        gateway_lifecycle_hello(&fast, GatewayHello{1}, 0, 1'000);
        expect(slow.heartbeat_interval_ms == 600'000 && fast.heartbeat_interval_ms == 1'000,
               "gateway_hello_interval_is_clamped_to_one_second_through_ten_minutes");
    }
    // As the desktop client's _sendHeartbeatIfDue: a frame that arrives more than 5 s after a heartbeat fell due
    // (the timer was starved) sends it at once and starts the next interval.
    {
        GatewayLifecycle starved{};
        gateway_lifecycle_connected(&starved, false);
        gateway_lifecycle_hello(&starved, GatewayHello{45'000}, 0, 1'000);
        const GatewayLifecycleStep on_time = gateway_lifecycle_frame_received(&starved, 6'000);
        const GatewayLifecycleStep late = gateway_lifecycle_frame_received(&starved, 6'001);
        expect(on_time.action == GatewayLifecycleAction::none && late.action == GatewayLifecycleAction::send_heartbeat &&
                   starved.awaiting_heartbeat_ack && starved.next_heartbeat_ms == 51'001 &&
                   gateway_lifecycle_frame_received(&starved, 7'000).action == GatewayLifecycleAction::none,
               "gateway_overdue_heartbeat_goes_with_the_next_frame");
    }
    GatewayReconnectBackoff backoff{};
    const GatewayReconnectDelay first = gateway_reconnect_next(&backoff, 0);
    const GatewayReconnectDelay second = gateway_reconnect_next(&backoff, ~0u);
    expect(first.delay_ms == 1'000 && second.delay_ms == 3'000 && backoff.delay_ms == 3'000,
           "gateway_reconnect_backoff_grows_from_one_second");
    GatewayReconnectBackoff steady{};
    expect(gateway_reconnect_next(&steady, 0).delay_ms == 1'000 && gateway_reconnect_next(&steady, 0).delay_ms == 1'000,
           "gateway_reconnect_backoff_never_shrinks");
    GatewayReconnectDelay capped{};
    for (u32 index = 0; index < 8; ++index) capped = gateway_reconnect_next(&backoff, ~0u);
    expect(capped.delay_ms == 60'000, "gateway_reconnect_backoff_cap");
    gateway_reconnect_reset(&backoff);
    expect(backoff.delay_ms == 0, "gateway_reconnect_reset");
    // As the desktop client: the fifth reconnect in a row without READY/RESUMED identifies afresh, and so does every
    // later one; READY/RESUMED (the reset) starts the count again.
    {
        GatewayReconnectBackoff closes{};
        bool resumes = true;
        for (u32 index = 0; index < 4; ++index)
            resumes = resumes && !gateway_reconnect_next(&closes, 0).reidentify;
        const bool fifth = gateway_reconnect_next(&closes, 0).reidentify;
        const bool sixth = gateway_reconnect_next(&closes, 0).reidentify;
        gateway_reconnect_reset(&closes);
        expect(resumes && fifth && sixth && !gateway_reconnect_next(&closes, 0).reidentify,
               "gateway_fifth_reconnect_without_ready_identifies_afresh");
    }
    // A READY that cannot be projected re-identifies on the floor plus the reconnect jitter. Even on the
    // shortest schedule (zero jitter randomness) it never comes back within 5 s, nor makes more than four
    // sessions in any minute, where the desktop client's dispatch-error reset retries at once and then from 1 s.
    {
        GatewayReconnectBackoff ready_backoff{};
        u64 identified_at[17]{};
        bool spaced = true;
        for (u32 failures = 1; failures <= 16; ++failures) {
            const u32 delay =
                gateway_ready_failure_delay(failures) + gateway_reconnect_next(&ready_backoff, 0).delay_ms;
            spaced = spaced && delay >= 6'000;
            identified_at[failures] = identified_at[failures - 1] + delay;
        }
        bool bounded = true;
        for (u32 index = 0; index + 4 <= 16; ++index)
            bounded = bounded && identified_at[index + 4] - identified_at[index] > 60'000;
        expect(spaced && bounded && gateway_ready_failure_delay(16) == 600'000,
               "gateway_ready_failure_reidentify_at_most_four_sessions_a_minute");
    }
    // An invalid session is retried on the same socket at once: identify, or resume when it is resumable.
    {
        GatewayLifecycle retry{};
        gateway_lifecycle_initialize(&retry);
        gateway_lifecycle_connected(&retry, false);
        gateway_lifecycle_hello(&retry, GatewayHello{41'250}, 0, 1'000);
        gateway_lifecycle_session_ready(&retry);
        gateway_lifecycle_dispatch(&retry, 7);
        const GatewayLifecycleStep invalid = gateway_lifecycle_invalid_session(&retry, false);
        const GatewayLifecycleStep again = gateway_lifecycle_session_retry(&retry);
        expect(invalid.action == GatewayLifecycleAction::reconnect_identify &&
                   again.action == GatewayLifecycleAction::send_identify &&
                   retry.phase == GatewayLifecyclePhase::awaiting_session && retry.heartbeat_interval_ms == 41'250 &&
                   !retry.has_sequence && gateway_lifecycle_session_retry(&retry).error ==
                                              GatewayLifecycleError::invalid_state,
               "gateway_invalid_session_identifies_again_on_the_same_socket");
        gateway_lifecycle_dispatch(&retry, 9);
        gateway_lifecycle_session_ready(&retry);
        gateway_lifecycle_invalid_session(&retry, true);
        expect(gateway_lifecycle_session_retry(&retry).action == GatewayLifecycleAction::send_resume &&
                   retry.last_sequence == 9,
               "gateway_resumable_invalid_session_resumes_on_the_same_socket");
    }

    GatewayRateLimiter limiter{};
    bool admitted = true;
    for (u32 index = 0; index < kGatewayCommandLimit; ++index)
        admitted = admitted && gateway_rate_limit_acquire(&limiter, 10'000).acquired;
    const GatewayRateLimitStep limited = gateway_rate_limit_acquire(&limiter, 69'999);
    const GatewayRateLimitStep reopened = gateway_rate_limit_acquire(&limiter, 70'000);
    expect(admitted && limiter.count == 1 && !limited.acquired && limited.next_allowed_ms == 70'000 &&
               reopened.acquired && reopened.next_allowed_ms == 70'000,
           "gateway_rate_limit_sliding_window");
    // Commands stop at 110 a minute; the heartbeats, IDENTIFY and RESUME keep the last 10 of the server's 120.
    {
        GatewayRateLimiter budget{};
        for (u32 index = 0; index < kGatewayCommandLimit; ++index)
            gateway_rate_limit_acquire(&budget, 1'000);
        const bool command_refused = !gateway_rate_limit_acquire(&budget, 2'000).acquired;
        for (u32 index = 0; index < kGatewaySendLimit - kGatewayCommandLimit; ++index)
            gateway_rate_limit_record_control(&budget, 3'000);
        expect(command_refused && budget.count == kGatewaySendLimit &&
                   !gateway_rate_limit_acquire(&budget, 4'000).acquired,
               "gateway_command_budget_leaves_room_for_control_frames");
    }

    GatewayOutboundQueue outbound{};
    expect(gateway_outbound_enqueue(&outbound, GatewayLifecycleAction::send_identify) &&
               gateway_outbound_enqueue(&outbound, GatewayLifecycleAction::send_heartbeat) &&
               gateway_outbound_enqueue(&outbound, GatewayLifecycleAction::send_resume),
           "gateway_outbound_enqueue");
    const GatewayOutboundStep identify = gateway_outbound_take(&outbound, 100);
    const GatewayOutboundStep heartbeat = gateway_outbound_take(&outbound, 101);
    const GatewayOutboundStep resume_action = gateway_outbound_take(&outbound, 102);
    expect(identify.state == GatewayOutboundState::action &&
               identify.action == GatewayLifecycleAction::send_identify &&
               heartbeat.action == GatewayLifecycleAction::send_heartbeat &&
               resume_action.action == GatewayLifecycleAction::send_resume && outbound.count == 0,
           "gateway_outbound_fifo");
    bool outbound_full = true;
    for (u32 index = 0; index < kGatewayOutboundActionCapacity; ++index)
        outbound_full = outbound_full && gateway_outbound_enqueue(&outbound, GatewayLifecycleAction::send_heartbeat);
    expect(outbound_full && !gateway_outbound_enqueue(&outbound, GatewayLifecycleAction::send_heartbeat),
           "gateway_outbound_bound");
    gateway_outbound_reset(&outbound);
    for (u32 index = 0; index < kGatewaySendLimit; ++index)
        gateway_rate_limit_acquire(&outbound.limiter, 5'000);
    gateway_outbound_enqueue(&outbound, GatewayLifecycleAction::send_ready_presence);
    const GatewayOutboundStep outbound_limited = gateway_outbound_take(&outbound, 64'999);
    expect(outbound_limited.state == GatewayOutboundState::rate_limited &&
               outbound_limited.next_allowed_ms == 65'000 && outbound.count == 1,
           "gateway_outbound_rate_wait");
    // A heartbeat queued behind a command that waits for the budget goes at once; the command keeps its place.
    gateway_outbound_enqueue(&outbound, GatewayLifecycleAction::send_idle_voice_state);
    gateway_outbound_enqueue(&outbound, GatewayLifecycleAction::send_heartbeat);
    const GatewayOutboundStep beat = gateway_outbound_take(&outbound, 64'999);
    const GatewayOutboundStep still_waiting = gateway_outbound_take(&outbound, 64'999);
    const GatewayOutboundStep presence = gateway_outbound_take(&outbound, 65'000);
    const GatewayOutboundStep voice = gateway_outbound_take(&outbound, 65'000);
    expect(beat.state == GatewayOutboundState::action && beat.action == GatewayLifecycleAction::send_heartbeat &&
               still_waiting.state == GatewayOutboundState::rate_limited &&
               presence.action == GatewayLifecycleAction::send_ready_presence &&
               voice.action == GatewayLifecycleAction::send_idle_voice_state && outbound.count == 0,
           "gateway_outbound_heartbeat_never_waits_for_the_command_budget");
}

void test_gateway_endpoint() noexcept {
    GatewayEndpoint endpoint{};
    expect(
        gateway_endpoint_parse_with_policy(utf8_literal("wss://gateway.discord.gg"), GatewayEndpointPolicy::application_v10_json, &endpoint) ==
                GatewayEndpointError::none &&
            endpoint.port == 443 && endpoint.host_bytes == 18 && endpoint.host_wide[0] == L'g' &&
            endpoint.service_wide[0] == L'4' &&
            endpoint.policy == GatewayEndpointPolicy::application_v10_json &&
            bytes_equal(ConstSlice<u8>{reinterpret_cast<const u8*>(endpoint.target), endpoint.target_bytes},
                        byte_literal("/?v=10&encoding=json")),
        "gateway_endpoint_default");

    expect(
        gateway_endpoint_parse_with_policy(utf8_literal("wss://edge.example:8443/socket?old=1"), GatewayEndpointPolicy::application_v10_json, &endpoint) ==
                GatewayEndpointError::none &&
            endpoint.port == 8443 && endpoint.service_wide[3] == L'3' &&
            bytes_equal(
                ConstSlice<u8>{reinterpret_cast<const u8*>(endpoint.authority), endpoint.authority_bytes},
                byte_literal("edge.example:8443")) &&
            bytes_equal(ConstSlice<u8>{reinterpret_cast<const u8*>(endpoint.target), endpoint.target_bytes},
                        byte_literal("/socket?v=10&encoding=json")),
        "gateway_endpoint_port_path");

    expect(
        gateway_endpoint_parse_with_policy(utf8_literal("wss://gateway.discord.gg/socket?old=1"),
                                           GatewayEndpointPolicy::user_v9_etf_zstd_stream,
                                           &endpoint) == GatewayEndpointError::none &&
            endpoint.policy == GatewayEndpointPolicy::user_v9_etf_zstd_stream &&
            bytes_equal(ConstSlice<u8>{reinterpret_cast<const u8*>(endpoint.target), endpoint.target_bytes},
                        byte_literal("/socket?encoding=etf&v=9&compress=zstd-stream")) &&
            gateway_endpoint_validate(endpoint),
        "gateway_endpoint_user_v9_etf_zstd_policy_path");
    expect(gateway_endpoint_parse_with_policy(utf8_literal("wss://gateway-us-east1-b.discord.gg"),
                                              GatewayEndpointPolicy::user_v9_etf_zstd_stream,
                                              &endpoint) == GatewayEndpointError::none &&
               bytes_equal(ConstSlice<u8>{reinterpret_cast<const u8*>(endpoint.target), endpoint.target_bytes},
                           byte_literal("/?encoding=etf&v=9&compress=zstd-stream")) &&
               gateway_endpoint_validate(endpoint),
           "gateway_endpoint_user_v9_etf_zstd_policy");
    GatewayEndpoint mismatched_policy = endpoint;
    mismatched_policy.policy = GatewayEndpointPolicy::application_v10_json;
    expect(!gateway_endpoint_validate(mismatched_policy), "gateway_endpoint_reject_policy_target_mismatch");

    expect(gateway_endpoint_parse_with_policy(utf8_literal("wss://[2001:db8::1]:444/"), GatewayEndpointPolicy::application_v10_json, &endpoint) ==
                   GatewayEndpointError::none &&
               endpoint.port == 444 && endpoint.host_wide[0] == L'2' && endpoint.host_wide[10] == L'1',
           "gateway_endpoint_ipv6");
    const struct {
        Utf8View url;
        GatewayEndpointError error;
    } rejected[]{
        {utf8_literal("https://gateway.discord.gg"), GatewayEndpointError::invalid_scheme},
        {utf8_literal("wss://user@gateway.discord.gg"), GatewayEndpointError::invalid_authority},
        {utf8_literal("wss://gateway.discord.gg:0"), GatewayEndpointError::invalid_port},
        {utf8_literal("wss://gateway.discord.gg:70000"), GatewayEndpointError::invalid_port},
        {utf8_literal("wss://gateway.discord.gg:999999999999999999999999"), GatewayEndpointError::invalid_port},
        {utf8_literal("wss://bad..example"), GatewayEndpointError::invalid_host},
        {utf8_literal("wss://gateway.discord.gg/path#fragment"), GatewayEndpointError::invalid_target},
    };
    bool all_rejected = true;
    for (const auto& row : rejected)
        all_rejected = all_rejected && gateway_endpoint_parse_with_policy(
                                           row.url, GatewayEndpointPolicy::application_v10_json, &endpoint) == row.error;
    expect(all_rejected, "gateway_endpoint_rejects_scheme_userinfo_ports_empty_labels_and_fragments");
    GatewayEndpoint validated{};
    expect(gateway_endpoint_parse_with_policy(utf8_literal("wss://edge.example:8443/socket"), GatewayEndpointPolicy::application_v10_json, &validated) ==
                   GatewayEndpointError::none &&
               gateway_endpoint_validate(validated),
           "gateway_endpoint_canonical_validation");
    validated.authority[0] = 'x';
    expect(!gateway_endpoint_validate(validated), "gateway_endpoint_reject_inconsistent_copy");
}

void test_gateway_commands() noexcept {
    u8 output[2048]{};
    u8 guarded[2048]{};
    guard_fill(guarded, sizeof(guarded));
    bool unchanged = true;
    const char invalid_utf8[] = {static_cast<char>(0xC0), static_cast<char>(0xAF)};

    const GatewayUserIdentify user_identify{
        utf8_literal("user\"\n-token"),
        GatewayUserProperties{
            utf8_literal("Windows"), utf8_literal("Discord Client"), utf8_literal("stable"),
            utf8_literal("1.0.9256"), utf8_literal("10.0.19045"), utf8_literal("x64"), utf8_literal("x64"),
            utf8_literal("en-US"), utf8_literal("00112233-4455-6677-8899-aabbccddeeff"),
            utf8_literal("Agent\\1.0\nNative"), utf8_literal("42.9.0"), utf8_literal("19045"), 603738},
        0,
        GatewayUserStatus::online,
        false,
        false};
    const ConstSlice<u8> expected_user_properties = byte_literal(
        R"({"os":"Windows","browser":"Discord Client","release_channel":"stable","client_version":"1.0.9256","os_version":"10.0.19045","os_version_is_release":true,"os_sdk_version":"19045","os_arch":"x64","app_arch":"x64","system_locale":"en-US","has_client_mods":false,"client_launch_id":"00112233-4455-6677-8899-aabbccddeeff","browser_user_agent":"Agent\\1.0\nNative","browser_version":"42.9.0","client_build_number":603738,"client_event_source":null})");
    const ConstSlice<u8> expected_user_identify = byte_literal(
        R"({"op":2,"d":{"token":"user\"\n-token","capabilities":1734653,"properties":{"os":"Windows","browser":"Discord Client","release_channel":"stable","client_version":"1.0.9256","os_version":"10.0.19045","os_version_is_release":true,"os_sdk_version":"19045","os_arch":"x64","app_arch":"x64","system_locale":"en-US","has_client_mods":false,"client_launch_id":"00112233-4455-6677-8899-aabbccddeeff","browser_user_agent":"Agent\\1.0\nNative","browser_version":"42.9.0","client_build_number":603738,"client_event_source":null,"client_heartbeat_session_id":null,"is_fast_connect":false,"gateway_connect_reasons":"COLD_START"},"presence":{"status":"online","since":0,"activities":[],"afk":false},"compress":false,"client_state":{"guild_versions":{}}}})");
    const GatewayCommandWriteResult user_identified =
        gateway_write_user_identify(user_identify, Slice<u8>{output, expected_user_identify.count});
    expect(user_identified.ok() && user_identified.bytes == expected_user_identify.count &&
               bytes_equal(ConstSlice<u8>{output, user_identified.bytes}, expected_user_identify),
           "gateway_user_identify_fresh_write");
    // The capabilities are the desktop client's with channel obfuscation off, AUTH_TOKEN_REFRESH (bit 8) included:
    // READY's replacement auth_token is adopted by the Gateway, REST and the saved profile.

    // The X-Super-Properties header carries the same object: measured without
    // an output, written whole or not at all.
    const GatewayCommandWriteResult properties_measured =
        gateway_write_user_properties(user_identify.properties, {});
    const GatewayCommandWriteResult properties_written = gateway_write_user_properties(
        user_identify.properties, Slice<u8>{output, expected_user_properties.count});
    expect(properties_measured.ok() && properties_measured.bytes == expected_user_properties.count &&
               properties_written.ok() && properties_written.bytes == expected_user_properties.count &&
               bytes_equal(ConstSlice<u8>{output, properties_written.bytes}, expected_user_properties),
           "gateway_user_properties_write");
    guard_fill(guarded, sizeof(guarded), 0x5A);
    unchanged = gateway_write_user_properties(user_identify.properties,
                                              Slice<u8>{guarded, expected_user_properties.count - 1})
                        .error == GatewayCommandError::output_too_small &&
                guard_intact(guarded, sizeof(guarded), 0x5A);
    expect(unchanged, "gateway_user_properties_output_bound");

#define MAICORD_TEST_PROPERTIES_HEAD \
    R"({"os":"Windows","browser":"Discord Client","release_channel":"stable","client_version":"1.0.9256","os_version":"10.0.19045","os_version_is_release":true,"os_sdk_version":"19045","os_arch":"x64","app_arch":"x64","system_locale":"en-US","has_client_mods":false,"client_launch_id":"00112233-4455-6677-8899-aabbccddeeff","browser_user_agent":"Agent\\1.0\nNative","browser_version":"42.9.0","client_build_number":603738,"native_build_number":96160,"client_event_source":null,"launch_signature":"10203040-5060-4708-9090-a0b0c0d0e0f0")"
    // The desktop client's later properties: native build, launch signature,
    // then the request-time heartbeat session and app state. Identify replaces
    // the app state in place or appends it.
    GatewayUserProperties live_properties = user_identify.properties;
    live_properties.native_build_number = 96160;
    live_properties.launch_signature = utf8_literal("10203040-5060-4708-9090-a0b0c0d0e0f0");
    live_properties.client_heartbeat_session_id = utf8_literal("ffeeddcc-bbaa-4998-8776-655443322110");
    live_properties.client_app_state = utf8_literal("unfocused");
    const auto properties_equal = [&](const GatewayUserProperties& properties, ConstSlice<u8> expected) noexcept {
        const GatewayCommandWriteResult written =
            gateway_write_user_properties(properties, Slice<u8>{output, static_cast<u32>(sizeof(output))});
        return written.ok() && bytes_equal(ConstSlice<u8>{output, written.bytes}, expected);
    };
    expect(properties_equal(live_properties,
                            byte_literal(MAICORD_TEST_PROPERTIES_HEAD
                                         R"(,"client_heartbeat_session_id":"ffeeddcc-bbaa-4998-8776-655443322110","client_app_state":"unfocused"})")),
           "gateway_user_properties_desktop_tail_order");
    // Windows reports its update build revision after browser_version.
    GatewayUserProperties revision_properties = user_identify.properties;
    revision_properties.os_build_revision = utf8_literal("1000");
    expect(properties_equal(revision_properties,
                            byte_literal(R"({"os":"Windows","browser":"Discord Client","release_channel":"stable","client_version":"1.0.9256","os_version":"10.0.19045","os_version_is_release":true,"os_sdk_version":"19045","os_arch":"x64","app_arch":"x64","system_locale":"en-US","has_client_mods":false,"client_launch_id":"00112233-4455-6677-8899-aabbccddeeff","browser_user_agent":"Agent\\1.0\nNative","browser_version":"42.9.0","os_build_revision":"1000","client_build_number":603738,"client_event_source":null})")),
           "gateway_user_properties_windows_build_revision");
    GatewayUserIdentify live_identify = user_identify;
    live_identify.token = utf8_literal("t");
    live_identify.properties = live_properties;
    live_identify.client_app_state = utf8_literal("focused");
    const auto identify_equal = [&](const GatewayUserIdentify& identify, ConstSlice<u8> expected) noexcept {
        const GatewayCommandWriteResult written =
            gateway_write_user_identify(identify, Slice<u8>{output, static_cast<u32>(sizeof(output))});
        return written.ok() && bytes_equal(ConstSlice<u8>{output, written.bytes}, expected);
    };
    expect(identify_equal(live_identify,
                          byte_literal(R"({"op":2,"d":{"token":"t","capabilities":1734653,"properties":)"
                                       MAICORD_TEST_PROPERTIES_HEAD
                                       R"(,"client_heartbeat_session_id":"ffeeddcc-bbaa-4998-8776-655443322110","client_app_state":"focused","is_fast_connect":false,"gateway_connect_reasons":"COLD_START"},"presence":{"status":"online","since":0,"activities":[],"afk":false},"compress":false,"client_state":{"guild_versions":{}}}})")),
           "gateway_user_identify_replaces_app_state_in_place");
    live_identify.properties.client_app_state = {};
    live_identify.properties.client_heartbeat_session_id = {};
    // The page's properties carry the heartbeat session key as null while there is none.
    expect(identify_equal(live_identify,
                          byte_literal(R"({"op":2,"d":{"token":"t","capabilities":1734653,"properties":)"
                                       MAICORD_TEST_PROPERTIES_HEAD
                                       R"(,"client_heartbeat_session_id":null,"client_app_state":"focused","is_fast_connect":false,"gateway_connect_reasons":"COLD_START"},"presence":{"status":"online","since":0,"activities":[],"afk":false},"compress":false,"client_state":{"guild_versions":{}}}})")),
           "gateway_user_identify_appends_absent_app_state");
    // Later identifies: the connect reasons the client counted and its QoS token.
    live_identify.connect_reasons = utf8_literal("AppSkeleton");
    live_identify.qos_token = utf8_literal("CgIIAQ==");
    expect(identify_equal(live_identify,
                          byte_literal(R"({"op":2,"d":{"token":"t","capabilities":1734653,"properties":)"
                                       MAICORD_TEST_PROPERTIES_HEAD
                                       R"(,"client_heartbeat_session_id":null,"client_app_state":"focused","is_fast_connect":false,"gateway_connect_reasons":"AppSkeleton"},"presence":{"status":"online","since":0,"activities":[],"afk":false},"compress":false,"client_state":{"guild_versions":{}},"qos_token":"CgIIAQ=="}})")),
           "gateway_user_identify_connect_reasons_and_qos_token");
    // Before the launch's first session opens the page's presence is unknown.
    live_identify.status = GatewayUserStatus::unknown;
    expect(identify_equal(live_identify,
                          byte_literal(R"({"op":2,"d":{"token":"t","capabilities":1734653,"properties":)"
                                       MAICORD_TEST_PROPERTIES_HEAD
                                       R"(,"client_heartbeat_session_id":null,"client_app_state":"focused","is_fast_connect":false,"gateway_connect_reasons":"AppSkeleton"},"presence":{"status":"unknown","since":0,"activities":[],"afk":false},"compress":false,"client_state":{"guild_versions":{}},"qos_token":"CgIIAQ=="}})")),
           "gateway_user_identify_unknown_presence");
    live_identify.status = GatewayUserStatus::online;
    // The fast-connect identify: the page's reduced properties (no launch
    // signature, heartbeat session or app state), no presence, compress or
    // QoS token.
    live_identify.properties.client_heartbeat_session_id = utf8_literal("ffeeddcc-bbaa-4998-8776-655443322110");
    live_identify.properties.client_app_state = utf8_literal("unfocused");
    live_identify.properties.os_build_revision = utf8_literal("1000");
    live_identify.properties.client_launch_id = utf8_literal("99887766-5544-4332-a110-ffeeddccbbaa");
    live_identify.fast_connect = true;
    live_identify.has_since = true;
    live_identify.since_ms = 1759800000000ull;
    live_identify.qos_token = utf8_literal("CgIIAQ==");
    expect(identify_equal(live_identify,
                          byte_literal(R"({"op":2,"d":{"token":"t","capabilities":1734653,"properties":{"os":"Windows","browser":"Discord Client","release_channel":"stable","client_version":"1.0.9256","os_version":"10.0.19045","os_version_is_release":true,"os_sdk_version":"19045","os_arch":"x64","app_arch":"x64","system_locale":"en-US","has_client_mods":false,"client_launch_id":"99887766-5544-4332-a110-ffeeddccbbaa","browser_user_agent":"Agent\\1.0\nNative","browser_version":"42.9.0","os_build_revision":"1000","client_build_number":603738,"native_build_number":96160,"client_event_source":null,"is_fast_connect":true},"client_state":{"guild_versions":{}}}})")),
           "gateway_user_identify_fast_connect");
    {
        u8 measured[2048];
        const auto fast = gateway_write_user_identify(live_identify, Slice<u8>{measured, sizeof(measured)});
        expect(fast.ok() && gateway_write_user_identify(live_identify, Slice<u8>{measured, fast.bytes - 1}).error ==
                                GatewayCommandError::output_too_small,
               "gateway_user_identify_fast_connect_output_bound");
    }
    {
        // The desktop client ends the properties with installation_id once it has one.
        const auto ends_with = [&](const GatewayUserIdentify& identify, Utf8View tail) noexcept {
            const GatewayCommandWriteResult written =
                gateway_write_user_identify(identify, Slice<u8>{output, static_cast<u32>(sizeof(output))});
            return written.ok() && written.bytes >= tail.bytes &&
                   bytes_equal(output + written.bytes - tail.bytes, tail.data, tail.bytes);
        };
        GatewayUserIdentify installed = live_identify;
        installed.installation_id = utf8_literal("1436551184213917697.QmV0dGVyVGhhbkFGaW5nZXJwcmludA");
        expect(ends_with(installed, utf8_literal(R"("is_fast_connect":true,"installation_id":"1436551184213917697.QmV0dGVyVGhhbkFGaW5nZXJwcmludA"},"client_state":{"guild_versions":{}}}})")),
               "gateway_user_identify_fast_connect_installation_id");
        installed.fast_connect = false;
        installed.qos_token = {};
        installed.has_since = false;
        expect(ends_with(installed, utf8_literal(R"("is_fast_connect":false,"gateway_connect_reasons":"AppSkeleton","installation_id":"1436551184213917697.QmV0dGVyVGhhbkFGaW5nZXJwcmludA"},"presence":{"status":"online","since":0,"activities":[],"afk":false},"compress":false,"client_state":{"guild_versions":{}}}})")),
               "gateway_user_identify_installation_id_after_connect_reasons");
    }
    // QoS tokens: client_provided {is_active}, then the READY data re-encoded
    // in field order with unknown fields last.
    {
        char token[kGatewayQosTokenMaximumBytes];
        u8 derived[kGatewayQosDerivedMaximumBytes];
        const u32 idle = gateway_qos_token_write(false, false, {}, {token, sizeof(token)});
        expect(idle == 4 && maicord::bytes_equal(token, "CgA=", 4), "gateway_qos_token_idle");
        const u32 active = gateway_qos_token_write(true, false, {}, {token, sizeof(token)});
        expect(active == 8 && maicord::bytes_equal(token, "CgIIAQ==", 8), "gateway_qos_token_active");
        const u8 canonical[] = {0x0a, 0x03, 'a', 'b', 'c', 0x12, 0x02, 'x', 'y', 0x18, 0x07, 0x20, 0x05};
        u32 reordered = 0;
        expect(gateway_qos_derived_from_ready(utf8_literal("GAcgBQoDYWJjEgJ4eQ=="), {derived, sizeof(derived)},
                                              &reordered) &&
                   reordered == sizeof(canonical) && maicord::bytes_equal(derived, canonical, sizeof(canonical)),
               "gateway_qos_derived_reencoded");
        const u32 with_derived = gateway_qos_token_write(true, true, {derived, reordered}, {token, sizeof(token)});
        expect(with_derived == 28 && maicord::bytes_equal(token, "CgIIARINCgNhYmMSAnh5GAcgBQ==", 28),
               "gateway_qos_token_with_derived");
        // An empty message is still sent (as an empty derived field).
        u32 empty = 1, key_only = 0, unused = 0;
        expect(gateway_qos_derived_from_ready(utf8_literal("CgA="), {derived, sizeof(derived)}, &empty) && empty == 0 &&
                   gateway_qos_token_write(false, true, {derived, 0}, {token, sizeof(token)}) == 8 &&
                   maicord::bytes_equal(token, "CgASAA==", 8),
               "gateway_qos_token_empty_derived");
        expect(!gateway_qos_derived_from_ready(utf8_literal("CgNhYmMSAnh5GAc"), {derived, sizeof(derived)}, &unused) &&
                   gateway_qos_derived_from_ready(utf8_literal("GAo="), {derived, sizeof(derived)}, &key_only) &&
                   key_only == 2 &&
                   !gateway_qos_derived_from_ready(utf8_literal("Cg=="), {derived, sizeof(derived)}, &unused) &&
                   !gateway_qos_derived_from_ready(utf8_literal("EgB4"), {derived, sizeof(derived)}, &unused),
               "gateway_qos_token_invalid_inputs");
    }
#undef MAICORD_TEST_PROPERTIES_HEAD
    char header[1024]{};
    const Base64Result header_expected =
        base64_encode(expected_user_properties, Slice<char>{header, static_cast<u32>(sizeof(header))});
    const RestUserPropertiesResult header_written = write_rest_user_super_properties(
        user_identify.properties, Slice<u8>{guarded, static_cast<u32>(sizeof(guarded))},
        Slice<u8>{output, static_cast<u32>(sizeof(output))});
    expect(header_expected.ok() && header_written.ok() && header_written.bytes == header_expected.bytes &&
               bytes_equal(ConstSlice<u8>{output, header_written.bytes},
                           ConstSlice<u8>{reinterpret_cast<const u8*>(header), header_expected.bytes}),
           "rest_user_super_properties_match_identify");

    guard_fill(guarded, sizeof(guarded), 0x5A);
    expect(gateway_write_user_identify(user_identify, Slice<u8>{guarded, expected_user_identify.count - 1})
                   .error == GatewayCommandError::output_too_small,
           "gateway_user_identify_output_bound");
    unchanged = guard_intact(guarded, sizeof(guarded), 0x5A);
    expect(unchanged, "gateway_user_identify_no_partial_secret");

    GatewayUserIdentify invalid_user_identify = user_identify;
    invalid_user_identify.properties.browser_user_agent =
        Utf8View{invalid_utf8, static_cast<u32>(sizeof(invalid_utf8))};
    expect(gateway_write_user_identify(invalid_user_identify,
                                       Slice<u8>{output, static_cast<u32>(sizeof(output))})
                   .error == GatewayCommandError::invalid_utf8,
           "gateway_user_identify_utf8_validation");
    char oversized_user_token[kGatewayUserMaximumTokenBytes + 1]{};
    guard_fill(reinterpret_cast<u8*>(oversized_user_token), sizeof(oversized_user_token), 'x');
    invalid_user_identify = user_identify;
    invalid_user_identify.token =
        Utf8View{oversized_user_token, static_cast<u32>(sizeof(oversized_user_token))};
    expect(gateway_write_user_identify(invalid_user_identify,
                                       Slice<u8>{output, static_cast<u32>(sizeof(output))})
                   .error == GatewayCommandError::value_too_large,
           "gateway_user_identify_token_bound");
    char maximum_escaped_user_token[kGatewayUserMaximumTokenBytes]{};
    guard_fill(reinterpret_cast<u8*>(maximum_escaped_user_token), sizeof(maximum_escaped_user_token), '\n');
    invalid_user_identify = user_identify;
    invalid_user_identify.token =
        Utf8View{maximum_escaped_user_token, static_cast<u32>(sizeof(maximum_escaped_user_token))};
    expect(gateway_write_user_identify(invalid_user_identify,
                                       Slice<u8>{guarded, static_cast<u32>(sizeof(guarded))})
                   .error == GatewayCommandError::value_too_large,
           "gateway_user_identify_command_bound");
    unchanged = guard_intact(guarded, sizeof(guarded), 0x5A);
    expect(unchanged, "gateway_user_identify_command_bound_atomic");

    GatewayUserIdentify idle_user_identify = user_identify;
    idle_user_identify.since_ms = 987654321;
    idle_user_identify.status = GatewayUserStatus::idle;
    idle_user_identify.has_since = true;
    idle_user_identify.afk = true;
    const ConstSlice<u8> expected_idle_user_identify = byte_literal(
        R"({"op":2,"d":{"token":"user\"\n-token","capabilities":1734653,"properties":{"os":"Windows","browser":"Discord Client","release_channel":"stable","client_version":"1.0.9256","os_version":"10.0.19045","os_version_is_release":true,"os_sdk_version":"19045","os_arch":"x64","app_arch":"x64","system_locale":"en-US","has_client_mods":false,"client_launch_id":"00112233-4455-6677-8899-aabbccddeeff","browser_user_agent":"Agent\\1.0\nNative","browser_version":"42.9.0","client_build_number":603738,"client_event_source":null,"client_heartbeat_session_id":null,"is_fast_connect":false,"gateway_connect_reasons":"COLD_START"},"presence":{"status":"idle","since":987654321,"activities":[],"afk":true},"compress":false,"client_state":{"guild_versions":{}}}})");
    const GatewayCommandWriteResult idle_user_identified = gateway_write_user_identify(
        idle_user_identify, Slice<u8>{output, expected_idle_user_identify.count});
    expect(idle_user_identified.ok() && idle_user_identified.bytes == expected_idle_user_identify.count &&
               bytes_equal(ConstSlice<u8>{output, idle_user_identified.bytes}, expected_idle_user_identify),
           "gateway_user_identify_presence_write");

    const GatewayResume resume{utf8_literal("t\\"), utf8_literal("s\"\n"), ~0ull};
    const ConstSlice<u8> expected_resume =
        byte_literal(R"({"op":6,"d":{"token":"t\\","session_id":"s\"\n","seq":18446744073709551615}})");
    const GatewayCommandWriteResult resumed =
        gateway_write_resume(resume, Slice<u8>{output, expected_resume.count});
    expect(resumed.ok() && resumed.bytes == expected_resume.count &&
               bytes_equal(ConstSlice<u8>{output, resumed.bytes}, expected_resume),
           "gateway_resume_write");
    expect(gateway_write_resume(resume, Slice<u8>{output, expected_resume.count - 1}).error ==
               GatewayCommandError::output_too_small,
           "gateway_resume_output_bound");
}

void test_gateway_session() noexcept {
    u8 input_storage[8192]{};
    u8 message_storage[4096]{};
    u32 structural_scratch[512]{};
    const ConstSlice<u8> key = byte_literal("dGhlIHNhbXBsZSBub25jZQ==");
    GatewaySession session{};
    expect(gateway_session_initialize(
               &session, Slice<u8>{input_storage, static_cast<u32>(sizeof(input_storage))},
               Slice<u8>{message_storage, static_cast<u32>(sizeof(message_storage))},
               Slice<u32>{structural_scratch,
                          static_cast<u32>(sizeof(structural_scratch) / sizeof(structural_scratch[0]))},
               key, 4096, 4096, false, false, 0),
           "gateway_session_initialize");
    static CookieJar gateway_cookies;
    session.cookies = &gateway_cookies;
    session.cookie_request = {utf8_literal("gateway.discord.gg"), utf8_literal("/?encoding=json&v=9"), false};
    expect(gateway_session_next(&session, 0, 1000).kind == GatewaySessionEventKind::need_input,
           "gateway_session_handshake_need_input");

    const ConstSlice<u8> response =
        byte_literal("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                     "Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n"
                     "Set-Cookie: __cf_bm=bot; HttpOnly; SameSite=None; Secure; Path=/; Domain=discord.gg; "
                     "Max-Age=1800\r\n\r\n");
    bool handshake_prefixes_wait = true;
    GatewaySessionEvent opened{};
    for (u32 index = 0; index < response.count; ++index) {
        if (!gateway_session_push(&session, ConstSlice<u8>{response.data + index, 1})) {
            handshake_prefixes_wait = false;
            break;
        }
        opened = gateway_session_next(&session, 0, 1000);
        if (index + 1 < response.count && opened.kind != GatewaySessionEventKind::need_input) {
            handshake_prefixes_wait = false;
            break;
        }
    }
    expect(handshake_prefixes_wait && opened.kind == GatewaySessionEventKind::opened && session.opened &&
               session.lifecycle.phase == GatewayLifecyclePhase::awaiting_hello,
           "gateway_session_fragmented_opening");
    u8 gateway_cookie[kCookieHeaderMaximumBytes];
    const u32 gateway_cookie_bytes =
        cookie_jar_header(&gateway_cookies, session.cookie_request, clock_unix_milliseconds(),
                          Slice<u8>{gateway_cookie, static_cast<u32>(sizeof(gateway_cookie))});
    expect(gateway_cookies.count == 1 &&
               bytes_equal(ConstSlice<u8>{gateway_cookie, gateway_cookie_bytes}, byte_literal("__cf_bm=bot")),
           "gateway_session_opening_stores_cookies");
    reset_value(&gateway_cookies);

    const ConstSlice<u8> hello_payload = byte_literal(R"({"op":10,"d":{"heartbeat_interval":45000}})");
    u8 frames[512]{};
    u32 frames_bytes =
        write_server_frame(WebSocketOpcode::text, false, ConstSlice<u8>{hello_payload.data, 12},
                           Slice<u8>{frames, static_cast<u32>(sizeof(frames))});
    frames_bytes += write_server_frame(
        WebSocketOpcode::ping, true, byte_literal("p"),
        Slice<u8>{frames + frames_bytes, static_cast<u32>(sizeof(frames)) - frames_bytes});
    frames_bytes += write_server_frame(
        WebSocketOpcode::continuation, true,
        ConstSlice<u8>{hello_payload.data + 12, hello_payload.count - 12},
        Slice<u8>{frames + frames_bytes, static_cast<u32>(sizeof(frames)) - frames_bytes});
    expect(gateway_session_push(&session, ConstSlice<u8>{frames, frames_bytes}),
           "gateway_session_push_fragmented_hello");
    const GatewaySessionEvent ping = gateway_session_next(&session, 0, 1000);
    expect(ping.kind == GatewaySessionEventKind::ping && ping.control_payload.count == 1 &&
               ping.control_payload[0] == 'p',
           "gateway_session_interleaved_ping");
    const GatewaySessionEvent hello = gateway_session_next(&session, 0, 1000);
    expect(hello.kind == GatewaySessionEventKind::hello && hello.hello.heartbeat_interval_ms == 45000 &&
               hello.lifecycle_step.action == GatewayLifecycleAction::send_identify,
           "gateway_session_fragmented_hello");

    // Pushes one final server frame of `payload` and returns the session's next event.
    const auto receive = [&](WebSocketOpcode opcode, ConstSlice<u8> payload) noexcept {
        u8 frame[1024];
        const u32 bytes = write_server_frame(opcode, true, payload, {frame, sizeof(frame)});
        return gateway_session_push(&session, {frame, bytes}) ? gateway_session_next(&session, 0, 1000)
                                                              : GatewaySessionEvent{};
    };
    expect(receive(WebSocketOpcode::text, byte_literal(R"({"op":11,"d":null})")).kind ==
               GatewaySessionEventKind::heartbeat_acknowledged,
           "gateway_session_heartbeat_ack");
    const GatewaySessionEvent ready = receive(
        WebSocketOpcode::text,
        byte_literal(
            R"({"op":0,"d":{"v":10,"user":{"id":"1"},"guilds":[],"session_id":"session","resume_gateway_url":"wss://gateway.discord.gg","application":{}},"s":7,"t":"READY"})"));
    expect(ready.kind == GatewaySessionEventKind::ready && ready.ready.api_version == 10 &&
               session.lifecycle.phase == GatewayLifecyclePhase::ready &&
               session.lifecycle.last_sequence == 7 && session.lifecycle.resume_available,
           "gateway_session_ready");
    const GatewaySessionEvent reconnect = receive(WebSocketOpcode::text, byte_literal(R"({"op":7,"d":null})"));
    expect(reconnect.kind == GatewaySessionEventKind::reconnect_requested &&
               reconnect.lifecycle_step.action == GatewayLifecycleAction::reconnect_resume,
           "gateway_session_reconnect_resume");
    const u8 close_payload[] = {0x0F, 0xA9};
    const GatewaySessionEvent closed = receive(WebSocketOpcode::close, {close_payload, 2});
    expect(closed.kind == GatewaySessionEventKind::closed && closed.close_code == 4009 &&
               closed.lifecycle_step.action == GatewayLifecycleAction::reconnect_identify,
           "gateway_session_close_policy");

    // zstd-stream sessions: tests/protocol/gateway/etf_session.cpp covers framing and errors.
    u8 compressed_input[8192]{};
    u8 compressed_accumulation[4096]{};
    u32 compressed_scratch[512]{};
    static ZstdStreamDecoder compressed_stream{};
    static u8 compressed_stream_storage[kZstdMessageSlackBytes + 64 * 1024];
    GatewaySession compressed_session{};

    // A compressed payload larger than the initial compressed storage and the
    // input queue: binary frames stream into an owner spill (one large frame,
    // or fragments around a ping) and the session returns to its own storage.
    {
        static u8 spill_storage[24 * 1024];
        static u8 large_payload[16 * 1024];
        static u8 large_frames[20 * 1024];
        static u8 large_output[16 * 1024];
        struct Spill {
            u32 grows, releases, committed;
        };
        static Spill spill{};
        const auto grow = [](void* context, u32 required, Slice<u8>* backed) noexcept {
            auto& owner = *static_cast<Spill*>(context);
            if (!required) {
                ++owner.releases;
                owner.committed = 0;
                return true;
            }
            if (required > sizeof(spill_storage)) return false;
            ++owner.grows;
            owner.committed = required;
            *backed = {spill_storage, required};
            return true;
        };
        // {"op":10,"d":{"heartbeat_interval":41250},"pad":"aaaa..."} as ETF in raw zstd blocks.
        u8 json[10 * 1024];
        u32 json_bytes = 0;
        const auto put = [&](const char* text) noexcept { while (*text) json[json_bytes++] = static_cast<u8>(*text++); };
        put("{\"op\":10,\"d\":{\"heartbeat_interval\":41250},\"pad\":\"");
        while (json_bytes < 9000) json[json_bytes++] = 'a';
        put("\"}");
        static u8 term[10 * 1024];
        const EtfResult packed = etf_from_json({reinterpret_cast<const char*>(json), json_bytes}, {term, sizeof(term)});
        constexpr u8 frame_header[]{0x28, 0xB5, 0x2F, 0xFD, 0x00, 0x30};
        u32 payload_bytes = sizeof(frame_header);
        copy_bytes(large_payload, frame_header, sizeof(frame_header));
        for (u32 offset = 0; packed.ok() && offset < packed.bytes;) {
            const u32 block = minimum(packed.bytes - offset, 4000u);
            const u32 header = block << 3; // raw, not the frame's last
            large_payload[payload_bytes++] = static_cast<u8>(header);
            large_payload[payload_bytes++] = static_cast<u8>(header >> 8);
            large_payload[payload_bytes++] = static_cast<u8>(header >> 16);
            copy_bytes(large_payload + payload_bytes, term + offset, block);
            payload_bytes += block;
            offset += block;
        }

        bool streamed = true;
        for (u32 layout = 0; layout < 2 && streamed; ++layout) {
            spill = {};
            SecureZeroMemory(compressed_accumulation, sizeof(compressed_accumulation));
            streamed = gateway_session_initialize(
                           &compressed_session, Slice<u8>{compressed_input, static_cast<u32>(sizeof(compressed_input))},
                           Slice<u8>{large_output, static_cast<u32>(sizeof(large_output))},
                           Slice<u32>{compressed_scratch,
                                      static_cast<u32>(sizeof(compressed_scratch) / sizeof(compressed_scratch[0]))},
                           key, 4096, 4096, false, false, 0) &&
                       zstd_stream_initialize(&compressed_stream,
                                              {compressed_stream_storage, sizeof(compressed_stream_storage)},
                                              sizeof(compressed_stream_storage), nullptr, nullptr) &&
                       gateway_session_enable_zstd_etf(
                           &compressed_session, &compressed_stream,
                           Slice<u8>{compressed_accumulation, static_cast<u32>(sizeof(compressed_accumulation))}) &&
                       gateway_session_enable_compressed_growth(&compressed_session, sizeof(spill_storage), grow,
                                                                &spill) &&
                       gateway_session_push(&compressed_session, response) &&
                       gateway_session_next(&compressed_session, 0, 2'000).kind == GatewaySessionEventKind::opened;
            u32 wire_bytes = 0;
            if (layout == 0) {
                wire_bytes = write_server_frame(WebSocketOpcode::binary, true, ConstSlice<u8>{large_payload, payload_bytes},
                                            Slice<u8>{large_frames, static_cast<u32>(sizeof(large_frames))});
            } else {
                const u32 split = 3000;
                constexpr u8 ping_payload[]{'h', 'i'};
                wire_bytes = write_server_frame(WebSocketOpcode::binary, false, ConstSlice<u8>{large_payload, split},
                                            Slice<u8>{large_frames, static_cast<u32>(sizeof(large_frames))});
                wire_bytes += write_server_frame(WebSocketOpcode::ping, true, ConstSlice<u8>{ping_payload, 2},
                                             Slice<u8>{large_frames + wire_bytes, static_cast<u32>(sizeof(large_frames)) - wire_bytes});
                wire_bytes += write_server_frame(WebSocketOpcode::continuation, true,
                                             ConstSlice<u8>{large_payload + split, payload_bytes - split},
                                             Slice<u8>{large_frames + wire_bytes, static_cast<u32>(sizeof(large_frames)) - wire_bytes});
            }
            u32 pings = 0, hellos = 0, errors = 0;
            for (u32 offset = 0; offset < wire_bytes && streamed;) {
                const u32 piece = minimum(wire_bytes - offset, 1000u);
                streamed = gateway_session_push(&compressed_session, ConstSlice<u8>{large_frames + offset, piece});
                offset += piece;
                for (;;) {
                    const GatewaySessionEvent next = gateway_session_next(&compressed_session, 0, 2'001);
                    if (next.kind == GatewaySessionEventKind::need_input) break;
                    pings += next.kind == GatewaySessionEventKind::ping;
                    hellos += next.kind == GatewaySessionEventKind::hello &&
                              next.hello.heartbeat_interval_ms == 41'250;
                    errors += next.kind == GatewaySessionEventKind::error;
                    if (next.kind == GatewaySessionEventKind::error) break;
                }
            }
            streamed = streamed && wire_bytes > sizeof(compressed_input) && pings == layout && hellos == 1 && !errors &&
                       spill.grows && spill.releases == 1 && !spill.committed &&
                       compressed_session.compressed_bytes == 0 &&
                       compressed_session.compressed_storage.data == compressed_accumulation;
        }
        expect(packed.ok() && streamed, "gateway_session_compressed_payload_streams_beyond_input_and_spills");
        zstd_stream_clear(&compressed_stream);
    }

    GatewaySession bad_handshake{};
    u8 bad_input[512]{};
    u8 bad_message[128]{};
    u32 bad_scratch[64]{};
    expect(gateway_session_initialize(
               &bad_handshake, Slice<u8>{bad_input, static_cast<u32>(sizeof(bad_input))},
               Slice<u8>{bad_message, static_cast<u32>(sizeof(bad_message))},
               Slice<u32>{bad_scratch, static_cast<u32>(sizeof(bad_scratch) / sizeof(bad_scratch[0]))}, key,
               128, 128, false, false, 0),
           "gateway_session_bad_handshake_initialize");
    const ConstSlice<u8> rejected_response =
        byte_literal("HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\n\r\n");
    expect(gateway_session_push(&bad_handshake, rejected_response),
           "gateway_session_push_rejected_handshake");
    const GatewaySessionEvent rejected = gateway_session_next(&bad_handshake, 0, 0);
    expect(rejected.kind == GatewaySessionEventKind::error &&
               rejected.error == GatewaySessionError::handshake &&
               rejected.handshake_error == WebSocketHandshakeError::invalid_status,
           "gateway_session_rejected_handshake");
}

} // namespace maicord
