#include "maicord/app/voice/connection.hpp"
#include "maicord/core/memory.hpp"

#include "../../support/loopback_listener.hpp"

namespace maicord {
namespace {
using Check = void (*)(bool, const char*) noexcept;

JsonString text(Utf8View value) noexcept {
    return {value, 0, false};
}
bool command_equal(const VoiceConnection& connection, Utf8View expected) noexcept {
    const auto bytes = secure_buffer_view(connection.command);
    return bytes.count == expected.bytes && bytes_equal(bytes.data, expected.data, bytes.count);
}

void speaking_cases(Check check) noexcept {
    constexpr auto expected = utf8_literal("{\"op\":5,\"d\":{\"speaking\":5,\"delay\":0,\"ssrc\":4294967295}}");
    u8 output[96];
    const auto measured = voice_gateway_write_speaking(5, 0xFFFFFFFFu, {});
    check(measured.error == GatewayCommandError::output_too_small && measured.bytes == expected.bytes,
          "speaking size query matches the wire fixture");
    memset(output, 0xCC, sizeof(output));
    const auto short_write = voice_gateway_write_speaking(5, 0xFFFFFFFFu, {output, expected.bytes - 1});
    check(short_write.error == GatewayCommandError::output_too_small && output[0] == 0xCC,
          "short speaking output is untouched");
    const auto written = voice_gateway_write_speaking(5, 0xFFFFFFFFu, {output, sizeof(output)});
    check(written.ok() && written.bytes == expected.bytes && bytes_equal(output, expected.data, expected.bytes),
          "speaking writes microphone|priority flags, zero delay and the SSRC");
    check(voice_gateway_write_speaking(0, 1, {output, sizeof(output)}).ok() &&
              bytes_equal(output, "{\"op\":5,\"d\":{\"speaking\":0,", 26),
          "speaking zero clears the indicator");
    check(voice_gateway_write_speaking(8, 1, {output, sizeof(output)}).error == GatewayCommandError::invalid_input &&
              voice_gateway_write_speaking(1, 0, {output, sizeof(output)}).error ==
                  GatewayCommandError::invalid_input,
          "speaking rejects unknown flags and a zero SSRC");
}

void close_policy_cases(Check check) noexcept {
    struct Case {
        u16 code;
        VoiceCloseAction action;
    };
    // As the official desktop clients: a server that lost the session gets a new one at once (a resume would be
    // refused with 4006, a second drop); the final codes end the call; any other close resumes.
    constexpr Case cases[]{{4006, VoiceCloseAction::reconnect_fresh}, {4009, VoiceCloseAction::reconnect_fresh},
                           {4011, VoiceCloseAction::reconnect_fresh}, {4015, VoiceCloseAction::reconnect_fresh},
                           {0, VoiceCloseAction::resume},             {1006, VoiceCloseAction::resume},
                           {1001, VoiceCloseAction::resume},          {1000, VoiceCloseAction::resume},
                           {4000, VoiceCloseAction::resume},          {4004, VoiceCloseAction::stop},
                           {4014, VoiceCloseAction::stop},            {4017, VoiceCloseAction::stop},
                           {4021, VoiceCloseAction::stop},            {4022, VoiceCloseAction::stop}};
    bool all = true;
    for (const auto& c : cases)
        all &= voice_gateway_close_action(c.code) == c.action;
    check(all, "voice close codes map to fresh, resume or stop as in the official clients");
}

void dave_route_cases(Check check) noexcept {
    const u8 welcome[]{0x01, 0x02, 0xAA};
    const u8 short_welcome[]{0x01, 0x02};
    check(voice_dave_route_binary({{welcome, 3}, 1, 30}) == VoiceDaveRoute::deferred,
          "DAVE welcome is deferred");
    check(voice_dave_route_binary({{welcome, 3}, 2, 25}) == VoiceDaveRoute::deferred &&
              voice_dave_route_binary({{welcome, 3}, 3, 27}) == VoiceDaveRoute::deferred &&
              voice_dave_route_binary({{welcome, 3}, 4, 29}) == VoiceDaveRoute::deferred,
          "DAVE external sender, proposals and announced commit are deferred");
    check(voice_dave_route_binary({{short_welcome, 2}, 5, 30}) == VoiceDaveRoute::rejected &&
              voice_dave_route_binary({{welcome, 3}, 6, 26}) == VoiceDaveRoute::rejected &&
              voice_dave_route_binary({{welcome, 0}, 7, 25}) == VoiceDaveRoute::rejected,
          "truncated or client-only DAVE binary frames are rejected");
    check(voice_dave_route_binary({{welcome, 3}, 8, 5}) == VoiceDaveRoute::not_dave &&
              voice_dave_route_json(21) == VoiceDaveRoute::deferred &&
              voice_dave_route_json(24) == VoiceDaveRoute::deferred &&
              voice_dave_route_json(23) == VoiceDaveRoute::rejected &&
              voice_dave_route_json(2) == VoiceDaveRoute::not_dave,
          "DAVE JSON transitions route; non-DAVE opcodes pass through");
}

bool drain(VoiceConnection* connection, VoiceConnectionSetup* setup, NetworkLoop* loop) noexcept {
    const u64 deadline = GetTickCount64() + 5000;
    while (!voice_connection_drained(*connection)) {
        const u64 now = GetTickCount64();
        if (now >= deadline)
            return false;
        const auto next = network_loop_poll(loop, static_cast<u32>(deadline - now));
        if (next.state == NetworkPollState::completion)
            voice_connection_completion(connection, *setup, loop, next.completion, GetTickCount64());
    }
    return true;
}
// Places the connection in the state a closed, authenticated socket leaves.
void closed_session(VoiceConnection* connection, const VoiceConnectionSetup& setup, u16 code,
                    bool described) noexcept {
    connection->socket.phase = VoiceSocketPhase::closed;
    connection->socket.setup_generation = setup.generation;
    connection->socket.close_code = code;
    connection->socket.error = VoiceSocketError::none;
    connection->socket.peer_closed = false;
    connection->socket_retired = false;
    connection->attempted_generation = setup.generation;
    connection->identify_submitted = true;
    connection->media.has_ready = connection->media.has_description = described;
    connection->socket.session.heartbeat.has_sequence = true;
    connection->socket.session.heartbeat.sequence = 7;
}

void reconnect_cases(Check check) noexcept {
    static VoiceConnection connection;
    static VoiceConnectionSetup setup;
    static NetworkLoop loop;
    if (!network_loop_initialize(&loop).ok()) {
        check(false, "voice reconnect loop startup");
        return;
    }
    TestLoopbackListener loopback;
    const bool listening = loopback.start(4);
    const SOCKET listener = loopback.handle;
    check(listening, "voice reconnect loopback listener");
    if (!listening) {
        if (listener != INVALID_SOCKET)
            closesocket(listener);
        network_loop_release(&loop);
        return;
    }
    const auto session = text(utf8_literal("test-session"));
    const GatewayVoiceState state{10, 20, 30, session, 0, 0};
    const GatewayVoiceServer server{10, 0, text(utf8_literal("tok")), text(loopback.endpoint()), false};
    voice_setup_bind_utf8(&setup, 30, session.encoded);
    voice_setup_begin(&setup, 10, 20, GetTickCount64());
    voice_setup_server(&setup, server);
    voice_setup_state(&setup, state);
    constexpr auto resume = utf8_literal("{\"op\":7,\"d\":{\"server_id\":\"10\",\"channel_id\":\"20\",\"session_id\":"
                                         "\"test-session\",\"token\":\"tok\",\"seq_ack\":7}}");
    constexpr auto identify =
        utf8_literal("{\"op\":0,\"d\":{\"server_id\":\"10\",\"channel_id\":\"20\",\"session_id\":\"test-session\","
                     "\"token\":\"tok\",\"user_id\":\"30\",\"max_dave_protocol_version\":1,\"video\":true,"
                     "\"streams\":[{\"type\":\"video\",\"rid\":\"100\",\"quality\":100}]}}");

    // The voice server crashed (4015) and lost the session. A resume would be refused with 4006 and the call heard
    // as dropping twice; the official clients identify anew at once.
    u64 now = GetTickCount64();
    closed_session(&connection, setup, 4015, true);
    voice_connection_drive(&connection, setup, &loop, now);
    check(connection.reconnect_pending && connection.reconnect_action == VoiceCloseAction::reconnect_fresh &&
              connection.reconnect_attempts == 1 && !connection.media.has_description &&
              voice_connection_deadline(connection) == now + kVoiceReconnectMinimumMs,
          "4015 schedules a new session after 1 s");
    voice_connection_drive(&connection, setup, &loop, now + kVoiceReconnectMinimumMs);
    check(!connection.resumed && connection.socket.phase == VoiceSocketPhase::connecting &&
              command_equal(connection, identify),
          "after 4015 the reconnect identifies (op 0) instead of resuming (op 7)");
    voice_connection_stop(&connection);
    drain(&connection, &setup, &loop);

    // A lost socket resumes quietly: the call stays connected while the resume waits and runs.
    now = GetTickCount64();
    closed_session(&connection, setup, 1006, true);
    voice_connection_drive(&connection, setup, &loop, now);
    check(connection.reconnect_pending && connection.reconnect_action == VoiceCloseAction::resume &&
              connection.reconnect_attempts == 1 && connection.media.has_description &&
              connection.socket.phase == VoiceSocketPhase::closed &&
              voice_connection_socket_phase(connection) == VoiceSocketPhase::open && !connection.command.data &&
              voice_connection_deadline(connection) == connection.reconnect_deadline_ms,
          "a lost socket keeps the session, shows connected and schedules a delayed resume");
    voice_connection_drive(&connection, setup, &loop, now + kVoiceReconnectMinimumMs - 1);
    check(connection.socket.phase == VoiceSocketPhase::closed, "resume waits for its backoff deadline");
    voice_connection_drive(&connection, setup, &loop, now + kVoiceReconnectMinimumMs);
    check(connection.resumed && !connection.reconnect_pending && connection.socket.resume &&
              connection.socket.phase == VoiceSocketPhase::connecting &&
              voice_connection_socket_phase(connection) == VoiceSocketPhase::open &&
              command_equal(connection, resume),
          "resume reconnects with session, token and the last sequence and still shows connected");
    voice_connection_stop(&connection);
    check(drain(&connection, &setup, &loop) && !connection.reconnect_attempts && !connection.resumed &&
              voice_connection_socket_phase(connection) == VoiceSocketPhase::closed,
          "local stop drains and forgets reconnect state");

    // The server refuses the resume (4006): the call shows the drop once and starts a new session.
    now = GetTickCount64();
    closed_session(&connection, setup, 4006, true);
    connection.resumed = true;
    connection.reconnect_attempts = 1;
    connection.reconnect_since_ms = now - kVoiceReconnectMinimumMs;
    voice_connection_drive(&connection, setup, &loop, now);
    check(connection.reconnect_pending && connection.reconnect_action == VoiceCloseAction::reconnect_fresh &&
              !connection.media.has_description &&
              voice_connection_socket_phase(connection) == VoiceSocketPhase::closed &&
              voice_connection_deadline(connection) == now + 2 * kVoiceReconnectMinimumMs,
          "a refused resume clears the session and schedules a fresh connect on the doubling backoff");
    voice_connection_drive(&connection, setup, &loop, now + 2 * kVoiceReconnectMinimumMs);
    check(!connection.resumed && connection.attempted_generation == setup.generation &&
              connection.socket.phase == VoiceSocketPhase::connecting && command_equal(connection, identify),
          "fresh connect re-identifies with the same credentials");
    voice_connection_stop(&connection);
    drain(&connection, &setup, &loop);

    closed_session(&connection, setup, 1006, false);
    voice_connection_drive(&connection, setup, &loop, GetTickCount64());
    check(connection.reconnect_action == VoiceCloseAction::reconnect_fresh,
          "resume before Session Description falls back to a fresh connect");
    voice_connection_stop(&connection);
    drain(&connection, &setup, &loop);

    now = GetTickCount64();
    closed_session(&connection, setup, 1006, true);
    connection.reconnect_attempts = kVoiceResumeAttempts;
    connection.reconnect_since_ms = now;
    voice_connection_drive(&connection, setup, &loop, now);
    check(connection.reconnect_pending && connection.reconnect_action == VoiceCloseAction::reconnect_fresh &&
              voice_connection_deadline(connection) == now + 8 * kVoiceReconnectMinimumMs,
          "after three resumes a lost session starts anew");
    voice_connection_stop(&connection);
    drain(&connection, &setup, &loop);

    // A socket that fails before it could identify (refused connect, reset handshake) is retried, as the official
    // clients do, instead of ending the call at its first attempt.
    now = GetTickCount64();
    closed_session(&connection, setup, 0, false);
    connection.identify_submitted = false;
    connection.socket.error = VoiceSocketError::transport;
    connection.socket.peer_closed = true;
    voice_connection_drive(&connection, setup, &loop, now);
    check(connection.reconnect_pending && connection.reconnect_action == VoiceCloseAction::reconnect_fresh &&
              connection.error == VoiceConnectionError::none,
          "a socket that fails before Identify is retried with a new session");
    voice_connection_stop(&connection);
    drain(&connection, &setup, &loop);

    // A voice server move closes the old socket (4022 or 4014), and the main Gateway's VOICE_SERVER_UPDATE for the
    // new server can come after that close. The call waits for it without failing and connects to the new server.
    now = GetTickCount64();
    closed_session(&connection, setup, 4022, true);
    voice_connection_drive(&connection, setup, &loop, now);
    drain(&connection, &setup, &loop);
    voice_connection_drive(&connection, setup, &loop, now + kVoiceServerMoveWaitMs - 1);
    check(!connection.reconnect_pending && connection.error == VoiceConnectionError::none &&
              voice_connection_deadline(connection) == now + kVoiceServerMoveWaitMs,
          "4022 waits for the next voice server instead of failing the call");
    GatewayVoiceServer moved = server;
    moved.token = text(utf8_literal("moved"));
    voice_setup_server(&setup, moved);
    voice_connection_drive(&connection, setup, &loop, now + kVoiceServerMoveWaitMs - 1);
    check(connection.error == VoiceConnectionError::none && connection.attempted_generation == setup.generation &&
              connection.socket.phase == VoiceSocketPhase::connecting && connection.command.data,
          "a VOICE_SERVER_UPDATE inside the wait connects to the new server");
    voice_connection_stop(&connection);
    drain(&connection, &setup, &loop);

    // A kick (4014 and no new voice server) ends the call when the wait is over.
    now = GetTickCount64();
    closed_session(&connection, setup, 4014, true);
    voice_connection_drive(&connection, setup, &loop, now);
    drain(&connection, &setup, &loop);
    voice_connection_drive(&connection, setup, &loop, now + kVoiceServerMoveWaitMs);
    check(!connection.reconnect_pending && connection.error == VoiceConnectionError::socket &&
              connection.socket.phase == VoiceSocketPhase::closed && !voice_connection_deadline(connection),
          "4014 with no new voice server ends the call after the wait");

    now = GetTickCount64();
    closed_session(&connection, setup, 1006, true);
    connection.error = VoiceConnectionError::none;
    connection.reconnect_attempts = 9;
    connection.reconnect_since_ms = now - kVoiceReconnectLimitMs;
    voice_connection_drive(&connection, setup, &loop, now);
    check(!connection.reconnect_pending, "reconnects stop once the call stayed down past the limit");
    voice_connection_stop(&connection);
    drain(&connection, &setup, &loop);
    voice_setup_release(&setup);
    closesocket(listener);
    if (voice_connection_drained(connection))
        network_loop_release(&loop);
}
} // namespace

void test_voice_gateway_policy(Check check) noexcept {
    speaking_cases(check);
    close_policy_cases(check);
    dave_route_cases(check);
    reconnect_cases(check);
}
} // namespace maicord
