#include "maicord/protocol/voice/gateway.hpp"
#include "maicord/protocol/http/websocket_handshake.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/sys/crt.hpp"
#include "maicord/protocol/voice/heartbeat.hpp"
#include "maicord/protocol/gateway/events.hpp"
#include "maicord/protocol/voice/session.hpp"

namespace maicord {
namespace {
template <typename Write>
void wire_case(void (*check)(bool, const char*) noexcept, Write write, Utf8View expected) noexcept {
    u8 output[512];
    const auto measure = write({});
    check(measure.error == GatewayCommandError::output_too_small && measure.bytes == expected.bytes,
          "voice command size query matches its independent wire fixture");
    for (u32 capacity = 0; capacity < expected.bytes; ++capacity) {
        memset(output, 0xCC, sizeof(output));
        const auto short_write = write({output, capacity});
        bool unchanged = true;
        for (u8 byte : output) unchanged &= byte == 0xCC;
        check(short_write.error == GatewayCommandError::output_too_small && unchanged &&
                  short_write.bytes == expected.bytes,
              "every short voice output capacity preserves all caller bytes");
    }
    memset(output, 0xCC, sizeof(output));
    const auto written = write({output, expected.bytes});
    check(written.ok() && written.bytes == expected.bytes &&
              bytes_equal(output, expected.data, expected.bytes) && output[expected.bytes] == 0xCC,
          "voice command has exact expected bytes and no trailing write");
    u32 scratch[256]{};
    VoiceGatewayEnvelope envelope{};
    check(voice_gateway_decode_json({reinterpret_cast<const char*>(output), written.bytes}, {scratch, 256},
                                    24, &envelope)
              .ok(),
          "outgoing voice JSON is a valid complete envelope");
}
} // namespace

void test_voice_gateway(void (*check)(bool, const char*) noexcept) noexcept {
    struct EndpointCase {
        Utf8View source, authority, host, target;
        u16 port;
    };
    constexpr auto root = utf8_literal("/?v=9");
    // Issue #48: some calls get a voice server with a routing path, and each join there failed.
    const EndpointCase endpoints[] = {
        {utf8_literal("voice.example.test"), utf8_literal("voice.example.test"),
         utf8_literal("voice.example.test"), root, 443},
        {utf8_literal("voice.example.test:80"), utf8_literal("voice.example.test"),
         utf8_literal("voice.example.test"), root, 443},
        {utf8_literal("voice.example.test:443"), utf8_literal("voice.example.test"),
         utf8_literal("voice.example.test"), root, 443},
        {utf8_literal("voice.example.test:2048"), utf8_literal("voice.example.test:2048"),
         utf8_literal("voice.example.test"), root, 2048},
        {utf8_literal("[::1]:443"), utf8_literal("[::1]"), utf8_literal("::1"), root, 443},
        {utf8_literal("[2001:db8::1]:65535"), utf8_literal("[2001:db8::1]:65535"),
         utf8_literal("2001:db8::1"), root, 65535},
        {utf8_literal("voice.example.test/"), utf8_literal("voice.example.test"),
         utf8_literal("voice.example.test"), root, 443},
        {utf8_literal("weu.voice.example.test:443/1491847521411006829"),
         utf8_literal("weu.voice.example.test"), utf8_literal("weu.voice.example.test"),
         utf8_literal("/1491847521411006829?v=9"), 443},
        {utf8_literal("voice.example.test:2048/route/a"), utf8_literal("voice.example.test:2048"),
         utf8_literal("voice.example.test"), utf8_literal("/route/a?v=9"), 2048}};
    for (const auto& c : endpoints) {
        GatewayEndpoint endpoint{};
        bool valid = voice_gateway_endpoint(c.source, &endpoint) == GatewayEndpointError::none &&
                     gateway_endpoint_validate(endpoint) && endpoint.port == c.port &&
                     endpoint.policy == GatewayEndpointPolicy::voice_v9_json &&
                     utf8_equal({endpoint.authority, endpoint.authority_bytes}, c.authority) &&
                     endpoint.host_bytes == c.host.bytes &&
                     utf8_equal({endpoint.target, endpoint.target_bytes}, c.target);
        for (u32 i = 0; valid && i < c.host.bytes; ++i) valid &= endpoint.host_wide[i] == c.host.data[i];
        check(valid, "voice authority produces canonical v9 resolver TLS and WebSocket fields");
        u8 request[1024]{};
        constexpr auto key = utf8_literal("dGhlIHNhbXBsZSBub25jZQ==");
        const auto opening = websocket_write_opening_request(
            {reinterpret_cast<const u8*>(endpoint.target), endpoint.target_bytes},
            {reinterpret_cast<const u8*>(endpoint.authority), endpoint.authority_bytes},
            {reinterpret_cast<const u8*>(key.data), key.bytes}, {request, sizeof(request)});
        check(opening.ok() && bytes_equal(request, "GET ", 4) &&
                  bytes_equal(request + 4, c.target.data, c.target.bytes) &&
                  bytes_equal(request + 4 + c.target.bytes, " HTTP/1.1\r\n", 11),
              "voice endpoint feeds the shared HTTP WebSocket handshake with its routing path and without "
              "main-Gateway compression parameters");
    }
    const Utf8View invalid_endpoints[] = {{},
                                          utf8_literal("wss://voice.example.test"),
                                          utf8_literal("voice.example.test?v=8"),
                                          utf8_literal("voice.example.test/route?v=8"),
                                          utf8_literal("voice.example.test#fragment"),
                                          utf8_literal("voice.example.test/route#fragment"),
                                          utf8_literal("user@voice.example.test"),
                                          utf8_literal("voice.example.test\r\nX:1"),
                                          utf8_literal("voice.example.test/route\r\nX:1"),
                                          utf8_literal("voice.example.test/a b"),
                                          utf8_literal("/route"),
                                          utf8_literal("voice.example.test:0"),
                                          utf8_literal("voice.example.test:65536"),
                                          utf8_literal("voice.example.test:"),
                                          utf8_literal("voice.example.test:/route"),
                                          utf8_literal("[::1"),
                                          utf8_literal("host..test")};
    for (const auto input : invalid_endpoints) {
        GatewayEndpoint endpoint{};
        endpoint.port = 123;
        check(voice_gateway_endpoint(input, &endpoint) != GatewayEndpointError::none &&
                  endpoint.port == 123,
              "invalid voice authorities preserve output and cannot inject a URL target or header");
    }
    GatewayEndpoint main{};
    check(gateway_endpoint_parse_with_policy(utf8_literal("wss://gateway.discord.gg"),
                                             GatewayEndpointPolicy::user_v9_etf_zstd_stream,
                                             &main) == GatewayEndpointError::none &&
              utf8_equal({main.target, main.target_bytes},
                    utf8_literal("/?encoding=etf&v=9&compress=zstd-stream")),
          "voice endpoint policy does not change the authenticated main Gateway policy");

    u32 scratch[128]{};
    VoiceGatewayEnvelope envelope{};
    check(voice_gateway_decode_json(utf8_literal(R"({"op":5,"d":{"speaking":1},"seq":65535})"),
                                    {scratch, 128}, 16, &envelope)
                  .ok() &&
              envelope.has_sequence && envelope.sequence == 65535 && envelope.opcode == 5,
          "voice JSON decodes its sequence field");
    check(voice_gateway_decode_json(utf8_literal(R"({"op":5,"d":{},"seq":0,"s":100})"), {scratch, 128}, 16,
                                    &envelope)
                  .ok() &&
              envelope.has_sequence && !envelope.sequence,
          "wrapped sequence zero remains significant and is not replaced by the main Gateway field");
    check(voice_gateway_decode_json(utf8_literal(R"({"op":9,"d":null,"seq":null})"), {scratch, 128}, 16,
                                    &envelope)
                  .ok() &&
              !envelope.has_sequence && envelope.data.kind == JsonValueKind::null_value,
          "unsequenced voice control events remain distinguishable");
    const Utf8View invalid_envelopes[] = {utf8_literal(R"({"d":{}})"),
                                          utf8_literal(R"({"op":8})"),
                                          utf8_literal(R"({"op":8,"op":8,"d":{}})"),
                                          utf8_literal(R"({"op":8,"d":{},"d":{}})"),
                                          utf8_literal(R"({"op":8,"d":{},"seq":0,"s\u0065q":1})"),
                                          utf8_literal(R"({"op":256,"d":{}})"),
                                          utf8_literal(R"({"op":8,"d":{},"seq":65536})"),
                                          utf8_literal(R"({"op":8,"d":{},"seq":-1})"),
                                          utf8_literal(R"({"op":8,"d":{},"seq":"1"})"),
                                          utf8_literal(R"({"op":8,"d":{},"unknown":[1,]})")};
    for (const auto input : invalid_envelopes) {
        const auto previous = envelope;
        check(!voice_gateway_decode_json(input, {scratch, 128}, 16, &envelope).ok() &&
                  envelope.opcode == previous.opcode &&
                  envelope.data.source.data == previous.data.source.data,
              "invalid voice JSON never publishes a partial envelope");
    }
    check(!voice_gateway_decode_json(utf8_literal(R"({"op":8,"d":{}})"), {scratch, 1}, 16, &envelope).ok(),
          "voice structural scratch exhaustion is reported");
    const u8 server_binary[] = {0x12, 0x34, 25, 1, 2, 3};
    VoiceGatewayBinary binary{};
    check(voice_gateway_decode_binary({server_binary, sizeof(server_binary)}, &binary) &&
              binary.sequence == 0x1234 && binary.opcode == 25 && binary.data.data == server_binary + 3 &&
              binary.data.count == 3,
          "server binary framing decodes big-endian sequence and borrows MLS bytes");
    for (u32 i = 0; i < 3; ++i)
        check(!voice_gateway_decode_binary({server_binary, i}, &binary) && binary.sequence == 0x1234,
              "truncated binary header does not alter the prior event");

    VoiceGatewayIdentify identify{{10, 20, utf8_literal("session"), utf8_literal("token")}, 30, 1, false};
    wire_case(
        check, [&](Slice<u8> output) noexcept { return voice_gateway_write_identify(identify, output); },
        utf8_literal(
            R"({"op":0,"d":{"server_id":"10","channel_id":"20","session_id":"session","token":"token","user_id":"30","max_dave_protocol_version":1,"video":false,"streams":[]}})"));
    wire_case(
        check,
        [&](Slice<u8> output) noexcept { return voice_gateway_write_resume(identify.session, -1, output); },
        utf8_literal(
            R"({"op":7,"d":{"server_id":"10","channel_id":"20","session_id":"session","token":"token","seq_ack":-1}})"));
    wire_case(
        check, [&](Slice<u8> output) noexcept { return voice_gateway_write_heartbeat(~u64{0}, 0, output); },
        utf8_literal(R"({"op":3,"d":{"t":18446744073709551615,"seq_ack":0}})"));
    wire_case(
        check, [&](Slice<u8> output) noexcept { return voice_gateway_write_heartbeat(123, 65535, output); },
        utf8_literal(R"({"op":3,"d":{"t":123,"seq_ack":65535}})"));
    identify.session.session_id = utf8_literal("s\"\\\n-é");
    identify.session.token = utf8_literal("t\r\t");
    identify.video = true;
    identify.user_id = ~u64{0};
    const VoiceIdentifyStream camera[]{{VoiceStreamType::video, 100, 100}, {VoiceStreamType::video, 50, 50}};
    identify.streams = {camera, 2};
    wire_case(
        check, [&](Slice<u8> output) noexcept { return voice_gateway_write_identify(identify, output); },
        utf8_literal(
            R"({"op":0,"d":{"server_id":"10","channel_id":"20","session_id":"s\"\\\n-é","token":"t\r\t","user_id":"18446744073709551615","max_dave_protocol_version":1,"video":true,"streams":[{"type":"video","rid":"100","quality":100},{"type":"video","rid":"50","quality":50}]}})"));
    const VoiceIdentifyStream screen[]{{VoiceStreamType::screen, 100, 100}};
    identify.streams = {screen, 1};
    identify.session.session_id = utf8_literal("s");
    identify.session.token = utf8_literal("t");
    wire_case(
        check, [&](Slice<u8> output) noexcept { return voice_gateway_write_identify(identify, output); },
        utf8_literal(
            R"({"op":0,"d":{"server_id":"10","channel_id":"20","session_id":"s","token":"t","user_id":"18446744073709551615","max_dave_protocol_version":1,"video":true,"streams":[{"type":"screen","rid":"100","quality":100}]}})"));
    const VoiceIdentifyStream invalid_streams[]{{VoiceStreamType::video, 0, 100},
                                                {VoiceStreamType::video, 100, 101},
                                                {static_cast<VoiceStreamType>(2), 100, 100}};
    for (const auto& stream : invalid_streams) {
        u8 rejected[8]{0xAB};
        identify.streams = {&stream, 1};
        check(!voice_gateway_write_identify(identify, {rejected, sizeof(rejected)}).ok() && rejected[0] == 0xAB,
              "Identify rejects a stream without rid, above quality 100 or of an unknown type");
    }
    identify.streams = {};
    identify.session.session_id = utf8_literal("s\"\\\n-é");
    u8 output[256];
    memset(output, 0xAA, sizeof(output));
    identify.session.token = {"\xFF", 1};
    check(!voice_gateway_write_identify(identify, {output, sizeof(output)}).ok() && output[0] == 0xAA &&
              output[255] == 0xAA,
          "invalid credential UTF-8 is rejected before writing");
    check(!voice_gateway_write_heartbeat(1, -2, {output, sizeof(output)}).ok() &&
              !voice_gateway_write_heartbeat(1, 65536, {output, sizeof(output)}).ok() && output[0] == 0xAA,
          "heartbeat acknowledgement rejects values outside the voice counter and unknown sentinel");
}

void test_voice_heartbeat(void (*check)(bool, const char*) noexcept) noexcept {
    VoiceHeartbeat heartbeat{};
    check(!voice_heartbeat_deadline(heartbeat) &&
              voice_heartbeat_poll(&heartbeat, 0).action == VoiceHeartbeatAction::none,
          "idle heartbeat has no timers or work");
    u64 generation = voice_heartbeat_start(&heartbeat, 100, false);
    check(generation && voice_heartbeat_deadline(heartbeat) == 20100 &&
              !voice_heartbeat_request(&heartbeat, generation),
          "socket attempt waits for Hello before heartbeating");
    u32 scratch[128]{};
    VoiceGatewayEnvelope envelope{};
    GatewayHello hello{};
    check(voice_gateway_decode_json(utf8_literal(R"({"op":8,"d":{"heartbeat_interval":41250,"v":9}})"),
                                    {scratch, 128}, 16, &envelope)
                  .ok() &&
              gateway_decode_hello(envelope.data, {scratch, 128}, 16, &hello).ok() &&
              voice_heartbeat_hello(&heartbeat, generation, hello.heartbeat_interval_ms, 200) &&
              heartbeat.interval_ms == 41250 && voice_heartbeat_deadline(heartbeat) == 41450,
          "v9 Hello sets the server's heartbeat interval, as the official desktop clients");
    // The cases below run on a 5 s interval.
    generation = voice_heartbeat_start(&heartbeat, 100, false);
    voice_heartbeat_hello(&heartbeat, generation, 5000, 200);
    check(!voice_heartbeat_hello(&heartbeat, generation, 1000, 300),
          "duplicate Hello cannot reset active ACK tracking");
    check(voice_heartbeat_poll(&heartbeat, 5199).action == VoiceHeartbeatAction::none,
          "first heartbeat waits for its scheduled interval");
    auto send = voice_heartbeat_poll(&heartbeat, 5200);
    check(send.action == VoiceHeartbeatAction::send && send.sequence_ack == -1 && send.nonce == 1 &&
              !heartbeat.awaiting_ack && !voice_heartbeat_deadline(heartbeat),
          "due send removes its timer but does not await an ACK before transport accepts it");
    check(voice_heartbeat_poll(&heartbeat, 9000).nonce == send.nonce && !heartbeat.last_nonce,
          "output backpressure neither consumes a nonce nor spins an expired timer");
    check(voice_heartbeat_submitted(&heartbeat, send, 9000) && heartbeat.next_send_ms == 14000 &&
              heartbeat.ack_deadline_ms == 14000 && !voice_heartbeat_submitted(&heartbeat, send, 9001),
          "accepted delayed send starts one new interval and rejects duplicate submission");
    check(!voice_heartbeat_ack(&heartbeat, generation, 0, 9050) &&
              !voice_heartbeat_ack(&heartbeat, generation, 2, 9050) && heartbeat.awaiting_ack,
          "unsent nonces cannot satisfy liveness");
    u64 nonce = 99;
    check(voice_gateway_decode_json(utf8_literal(R"({"op":6,"d":{"t":1}})"), {scratch, 128}, 16, &envelope)
                  .ok() &&
              voice_gateway_decode_heartbeat_ack(envelope.data, {scratch, 128}, 16, &nonce).ok() &&
              voice_heartbeat_ack(&heartbeat, generation, nonce, 9100) && heartbeat.round_trip_ms == 100 &&
              heartbeat.has_round_trip && !heartbeat.ack_deadline_ms && heartbeat.next_send_ms == 14000,
          "typed ACK feeds monotonic RTT and clears the independent ACK deadline");
    check(!voice_heartbeat_ack(&heartbeat, generation, nonce, 9200), "duplicate ACK is ignored");
    voice_heartbeat_sequence(&heartbeat, generation, 65535);
    voice_heartbeat_sequence(&heartbeat, generation, 0);
    send = voice_heartbeat_poll(&heartbeat, 14000);
    check(send.sequence_ack == 0 && voice_heartbeat_submitted(&heartbeat, send, 14000),
          "heartbeat includes wrapped sequence zero");
    // Many urgent server requests need no ring/cache of nonces and cannot
    // keep extending the original ACK deadline when the peer is silent.
    for (u32 i = 0; i < 32; ++i) {
        voice_heartbeat_request(&heartbeat, generation);
        const auto urgent = voice_heartbeat_poll(&heartbeat, 14001 + i);
        check(urgent.action == VoiceHeartbeatAction::send &&
                  voice_heartbeat_submitted(&heartbeat, urgent, 14001 + i) &&
                  heartbeat.ack_deadline_ms == 19000 && heartbeat.next_send_ms == 19000,
              "urgent heartbeats retain the original timeout and regular cadence");
    }
    check(voice_heartbeat_ack(&heartbeat, generation, send.nonce, 15000) && !heartbeat.awaiting_ack,
          "ACK for any actually sent outstanding heartbeat proves liveness");
    send = voice_heartbeat_poll(&heartbeat, 19000);
    check(voice_heartbeat_submitted(&heartbeat, send, 19000) &&
              !voice_heartbeat_ack(&heartbeat, generation, send.nonce - 1, 19100),
          "an older acknowledged range cannot satisfy the next heartbeat");
    check(voice_heartbeat_poll(&heartbeat, 24000).action == VoiceHeartbeatAction::reconnect &&
              !voice_heartbeat_deadline(heartbeat) &&
              !voice_heartbeat_ack(&heartbeat, generation, send.nonce, 24001),
          "missing ACK retires all deadlines and rejects late callbacks");
    const u64 old_generation = generation;
    generation = voice_heartbeat_start(&heartbeat, 25000, true);
    check(generation != old_generation && heartbeat.has_sequence && !heartbeat.sequence &&
              !heartbeat.awaiting_ack && !voice_heartbeat_submitted(&heartbeat, send, 25001) &&
              !voice_heartbeat_sequence(&heartbeat, old_generation, 5),
          "resume retains sequence but rejects callbacks from the previous socket attempt");
    check(!voice_heartbeat_hello(&heartbeat, generation, 0, 25001) &&
              voice_heartbeat_hello(&heartbeat, generation, 1000, 25001) && heartbeat.interval_ms == 1000,
          "small server intervals are honored and zero intervals rejected");
    voice_heartbeat_request(&heartbeat, generation);
    send = voice_heartbeat_poll(&heartbeat, 25002);
    check(send.nonce > 1 && voice_heartbeat_submitted(&heartbeat, send, 25002),
          "nonces remain unique across socket attempts");
    voice_heartbeat_request(&heartbeat, generation);
    auto prepared = voice_heartbeat_poll(&heartbeat, 25003);
    check(!voice_heartbeat_submitted(&heartbeat, prepared, 26002) &&
              !voice_heartbeat_deadline(heartbeat),
          "a prepared send cannot revive an expired connection after transport stalls");
    generation = voice_heartbeat_start(&heartbeat, 30000, false);
    check(!heartbeat.has_sequence &&
              voice_heartbeat_poll(&heartbeat, 49999).action == VoiceHeartbeatAction::none &&
              voice_heartbeat_poll(&heartbeat, 50000).action == VoiceHeartbeatAction::reconnect &&
              !voice_heartbeat_deadline(heartbeat),
          "fresh attempts clear sequence and Hello timeout removes its wakeup");
    generation = voice_heartbeat_start(&heartbeat, 60000, false);
    check(!voice_heartbeat_hello(&heartbeat, generation, 5000, 80000) &&
              !voice_heartbeat_deadline(heartbeat),
          "late Hello is rejected even before a timer callback runs");
    generation = voice_heartbeat_start(&heartbeat, 90000, false);
    voice_heartbeat_hello(&heartbeat, generation, 5000, 90001);
    send = voice_heartbeat_poll(&heartbeat, 1'000'000);
    check(send.action == VoiceHeartbeatAction::send &&
              voice_heartbeat_submitted(&heartbeat, send, 1'000'000) &&
              heartbeat.next_send_ms == 1'005'000 &&
              voice_heartbeat_poll(&heartbeat, 1'000'001).action == VoiceHeartbeatAction::none,
          "long scheduling pauses do not replay missed heartbeat intervals");
    voice_heartbeat_stop(&heartbeat);
    check(!voice_heartbeat_deadline(heartbeat) && !heartbeat.has_sequence &&
              !voice_heartbeat_request(&heartbeat, generation),
          "terminal stop disables timers and callbacks");
    generation = voice_heartbeat_start(&heartbeat, ~u64{0} - 1, false);
    check(voice_heartbeat_deadline(heartbeat) == ~u64{0} &&
              voice_heartbeat_poll(&heartbeat, ~u64{0}).action == VoiceHeartbeatAction::reconnect,
          "Hello deadline arithmetic saturates instead of wrapping into a busy loop");

    const Utf8View invalid[] = {utf8_literal(R"({})"),
                                utf8_literal(R"({"t":1,"\u0074":2})"),
                                utf8_literal(R"({"t":"1"})"),
                                utf8_literal(R"({"t":-1})"),
                                utf8_literal(R"({"t":18446744073709551616})"),
                                utf8_literal(R"({"t":1,"x":[1,]})")};
    for (const auto json : invalid) {
        nonce = 99;
        check(!voice_gateway_decode_heartbeat_ack({json, 0, JsonValueKind::object}, {scratch, 128}, 16,
                                                  &nonce)
                      .ok() &&
                  nonce == 99,
              "malformed ACK payload never partially publishes a nonce");
    }
}

namespace {
constexpr auto key = utf8_literal("dGhlIHNhbXBsZSBub25jZQ==");
constexpr auto opening =
    utf8_literal("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: "
                 "Upgrade\r\nSec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n\r\n");
u32 frame(u8* out, u8 opcode, bool final, ConstSlice<u8> bytes) noexcept {
    out[0] = static_cast<u8>(opcode | (final ? 0x80 : 0));
    out[1] = static_cast<u8>(bytes.count);
    copy_bytes(out + 2, bytes.data, bytes.count);
    return bytes.count + 2;
}
ConstSlice<u8> bytes(Utf8View text) noexcept {
    return {reinterpret_cast<const u8*>(text.data), text.bytes};
}
} // namespace

void test_voice_session(void (*check)(bool, const char*) noexcept) noexcept {
    u8 wire[1024]{};
    copy_bytes(wire, opening.data, opening.bytes);
    u32 count = opening.bytes;
    count += frame(wire + count, 1, true,
                   bytes(utf8_literal(R"({"op":8,"d":{"heartbeat_interval":1000,"v":9}})")));
    const u8 binary[] = {0xFF, 0xFF, 25, 7, 8, 9};
    count += frame(wire + count, 2, false, {binary, 2});
    count += frame(wire + count, 9, true, bytes(utf8_literal("x")));
    count += frame(wire + count, 0, true, {binary + 2, 4});
    count += frame(wire + count, 1, true, bytes(utf8_literal(R"({"op":11,"seq":0,"d":{"user_ids":[]}})")));
    count += frame(wire + count, 1, true, bytes(utf8_literal(R"({"op":3,"d":null})")));
    count += frame(wire + count, 1, true, bytes(utf8_literal(R"({"op":6,"d":{"t":1}})")));
    const u8 close[] = {0x0F, 0xA0};
    count += frame(wire + count, 8, true, {close, 2});
    // Every possible split exercises HTTP/frame boundaries and coalesced input.
    for (u32 split = 0; split <= count + 1; ++split) {
        VoiceSession session{};
        u8 input[2048]{}, fragments[1024]{};
        u32 scratch[256]{};
        voice_session_initialize(&session, {input, sizeof(input)}, {fragments, sizeof(fragments)}, {scratch, 256},
                                 bytes(key), 1024, 1024, 0, false);
        u32 received = 0;
        const VoiceSessionEventKind expected[] = {VoiceSessionEventKind::opened,
                                                  VoiceSessionEventKind::hello,
                                                  VoiceSessionEventKind::ping,
                                                  VoiceSessionEventKind::binary,
                                                  VoiceSessionEventKind::json,
                                                  VoiceSessionEventKind::heartbeat_requested,
                                                  VoiceSessionEventKind::heartbeat_acknowledged,
                                                  VoiceSessionEventKind::closed};
        const u32 parts = split > count ? count : 2;
        for (u32 half = 0; half < parts; ++half) {
            const u32 begin = parts == 2 ? (half ? split : 0) : half;
            const u32 length = parts == 2 ? (half ? count - split : split) : 1;
            if (length)
                check(voice_session_push(&session, {wire + begin, length}),
                      "voice input accepts a partial or coalesced network read");
            for (;;) {
                const auto event = voice_session_next(&session, 10);
                if (event.kind == VoiceSessionEventKind::need_input) break;
                check(event.ok() && received < 8 && event.kind == expected[received],
                      "voice session emits the same ordered events at every network split");
                if (!event.ok() || received >= 8) break;
                ++received;
                if (event.kind == VoiceSessionEventKind::binary)
                    check(event.binary.sequence == 65535 && event.binary.opcode == 25 &&
                              event.binary.data.data == fragments + 3 && event.binary.data.count == 3 &&
                              event.binary.data[2] == 9,
                          "fragmented MLS framing survives an interleaved ping");
                if (event.kind == VoiceSessionEventKind::json)
                    check(event.envelope.sequence == 0 && event.envelope.has_sequence &&
                              event.envelope.data.source.data >= reinterpret_cast<const char*>(input) &&
                              event.envelope.data.source.data <
                                  reinterpret_cast<const char*>(input + sizeof(input)),
                          "unfragmented voice JSON borrows input instead of copying to fragment storage");
                if (event.kind == VoiceSessionEventKind::heartbeat_requested) {
                    const auto send = voice_heartbeat_poll(&session.heartbeat, 10);
                    check(send.action == VoiceHeartbeatAction::send && send.sequence_ack == 0 &&
                              voice_heartbeat_submitted(&session.heartbeat, send, 10),
                          "server request drives the shared heartbeat owner using the received sequence");
                }
                if (event.kind == VoiceSessionEventKind::closed)
                    check(event.close_code == 4000 && !voice_heartbeat_deadline(session.heartbeat),
                          "close frame retires socket timers");
            }
        }
        check(received == 8 && session.closed && session.heartbeat.has_sequence &&
                  !session.heartbeat.sequence,
              "close retains wrapped sequence for an explicit resume decision");
        const auto old_generation = session.heartbeat.generation;
        voice_session_initialize(&session, {input, sizeof(input)}, {fragments, sizeof(fragments)}, {scratch, 256},
                                 bytes(key), 1024, 1024, 100, true);
        check(session.heartbeat.has_sequence && session.heartbeat.generation != old_generation,
              "reinitialization resumes sequence with a new socket attempt");
        voice_session_clear(&session);
        bool erased = true;
        for (u8 b : input) erased &= b == 0;
        for (u8 b : fragments) erased &= b == 0;
        check(erased && !session.heartbeat.has_sequence && !voice_heartbeat_deadline(session.heartbeat),
              "terminal clear erases packet storage and ends resume state");
    }
    VoiceSession session{};
    u8 input[2048]{}, fragments[1024]{};
    u32 scratch[256]{};
    auto initialize = [&]() noexcept {
        voice_session_initialize(&session, {input, sizeof(input)}, {fragments, sizeof(fragments)},
                                 {scratch, 256}, bytes(key), 1024, 1024, 0, false);
    };
    initialize();
    u8 bad_opening[256]{};
    copy_bytes(bad_opening, opening.data, opening.bytes);
    bad_opening[opening.bytes - 6] = 'A';
    voice_session_push(&session, {bad_opening, opening.bytes});
    check(voice_session_next(&session, 1).error == VoiceSessionError::handshake &&
              !voice_session_push(&session, bytes(opening)) && !voice_heartbeat_deadline(session.heartbeat),
          "invalid HTTP upgrade is terminal and retires its Hello deadline");
    const u8 malformed[][6] = {{0x81, 0x80, 0, 0, 0, 0}, {0x80, 0, 0, 0, 0, 0}};
    const u32 lengths[] = {6, 2};
    for (u32 i = 0; i < 2; ++i) {
        initialize();
        voice_session_push(&session, bytes(opening));
        voice_session_next(&session, 1);
        voice_session_push(&session, {malformed[i], lengths[i]});
        const auto failed = voice_session_next(&session, 2);
        check(failed.error == VoiceSessionError::websocket && session.failed,
              "masked server frames and orphan continuations fail through shared frame validation");
    }
    initialize();
    voice_session_push(&session, bytes(opening));
    voice_session_next(&session, 1);
    const u8 truncated_binary[] = {0x82, 2, 0, 0};
    voice_session_push(&session, {truncated_binary, sizeof(truncated_binary)});
    check(voice_session_next(&session, 2).error == VoiceSessionError::binary,
          "complete WebSocket message with truncated voice binary prefix is rejected");
    initialize();
    voice_session_push(&session, bytes(opening));
    voice_session_next(&session, 1);
    u8 late[128];
    u32 late_bytes =
        frame(late, 1, true, bytes(utf8_literal(R"({"op":8,"d":{"heartbeat_interval":1000,"v":9}})")));
    late_bytes += frame(late + late_bytes, 1, true, bytes(utf8_literal(R"({"op":6,"d":{"t":1}})")));
    voice_session_push(&session, {late, late_bytes});
    voice_session_next(&session, 2);
    const auto send = voice_heartbeat_poll(&session.heartbeat, 1002);
    check(voice_heartbeat_submitted(&session.heartbeat, send, 1002) &&
              voice_session_next(&session, 2002).error == VoiceSessionError::heartbeat,
          "a heartbeat ACK after its deadline is a heartbeat failure, not a protocol error");
    voice_session_clear(&session);
}
} // namespace maicord
