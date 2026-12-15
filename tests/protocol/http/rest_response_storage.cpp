// Exercise the shipping private owner, including publication and transport close.
#include "../../../src/app/net/rest_client.cpp"
#include "../../../src/app/net/rest_client_transaction.cpp"
#include "../../../src/app/net/rest_client_worker.cpp"
#include "maicord/sys/process_info.hpp"
#include "../../fixtures/rest_gzip_fixtures.hpp"
#include "maicord/protocol/encoding/writer.hpp"
#include "maicord/protocol/messages/thread_browser.hpp"
#include "maicord/protocol/messages/history.hpp"
#include "maicord/protocol/messages/create.hpp"

namespace maicord {
namespace {
struct RestStorageProbe {
    RestClient client{};
    RestClientRuntime* runtime = nullptr;
    bool initialize(u32 capacity, bool normal_user = false, RestSharedState* shared = nullptr) noexcept {
        const u32 bytes = allocation_bytes(capacity, false, normal_user, shared != nullptr);
        runtime = static_cast<RestClientRuntime*>(VirtualAlloc(nullptr, bytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        if (!runtime) return false;
        client.runtime = runtime;
        runtime->owner = &client;
        runtime->allocation_bytes = bytes;
        runtime->response_capacity = runtime->default_response_capacity = capacity;
        runtime->authorization = normal_user ? RestAuthorization::normal_user : RestAuthorization::none;
        runtime->clock = clock_initialize();
        if (!assign_storage(runtime, shared)) return false;
        client.shared = shared;
        // A real connection has written the handshake output before any HTTP
        // response arrives. Include that first resident page in the fixture.
        *reinterpret_cast<volatile u8*>(runtime->handshake_output) = 0;
        client.response_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        return client.response_event &&
            tls_stream_initialize(&runtime->transport, L"discord.com", {
                {runtime->encrypted_storage, kEncryptedInputBytes},
                {runtime->handshake_output, kHandshakeOutputBytes},
                {runtime->record_output, kRecordOutputBytes}});
    }
    ~RestStorageProbe() noexcept {
        if (client.response_event) CloseHandle(client.response_event);
        destroy_client_storage(&client);
    }
    bool begin_request(bool reusable, u32 request_bytes = 0, ConstSlice<u8> target = {}) noexcept {
        runtime->transport.state = TlsStreamState::ready;
        constexpr auto default_target = utf8_literal("/api/v9/channels/123/messages?limit=50");
        if (!target.count)
            target = {reinterpret_cast<const u8*>(default_target.data), default_target.bytes};
        runtime->command.target_bytes = target.count;
        copy_bytes(runtime->request_target, target.data, target.count);
        runtime->command.endpoint_key = endpoint_key(target);
        if (endpoint_gate_acquire(runtime->endpoint_gate, runtime->command.endpoint_key, 1,
                                  &runtime->endpoint_lease)
                .kind != EndpointGateKind::acquired)
            return false;
        const RestRouteKey route{1, 0, request_bytes ? RestMethod::post : RestMethod::get,
                                 RestMajorParameter::none};
        runtime->transaction = {};
        rest_transaction_acquire(&runtime->transaction, 1000, reusable);
        rest_transaction_begin_send(&runtime->transaction, runtime->request_head_capacity + request_bytes);
        // A completed encrypted write releases and erases the outgoing header
        // before the same bytes become incoming HTTP-header storage.
        memset(runtime->request_head, 0xA5, runtime->request_head_capacity);
        const u32 half = runtime->request_head_capacity / 2;
        request_plaintext_committed(runtime, {runtime->request_head, half});
        if (runtime->request_head[0] || runtime->request_head[half] != 0xA5) return false;
        request_plaintext_committed(runtime, {runtime->request_head + half, runtime->request_head_capacity - half});
        for (u32 i = 0; i < runtime->request_head_capacity; ++i) if (runtime->request_head[i]) return false;
        runtime->command.route = route;
        runtime->command.body_bytes = request_bytes;
        for (u32 i = 0; i < request_bytes; ++i) runtime->request_body[i] = static_cast<u8>(i * 37u + 1);
        for (u32 i = 0; i < request_bytes; i += 16384)
            request_plaintext_committed(runtime, {runtime->request_body + i, minimum(16384u, request_bytes - i)});
        // A reused connection keeps the body until the first answer byte, so it can be sent again.
        for (u32 i = 0; i < request_bytes; ++i)
            if (runtime->request_body[i] != (reusable ? static_cast<u8>(i * 37u + 1) : 0)) return false;
        if (runtime->transaction.phase != RestTransactionPhase::receiving) return false;
        client.request_state = request_state_active;
        rest_response_initialize(&runtime->response, {runtime->response_input, kRestMaximumHeaderBytes},
                                 {runtime->response_body, runtime->response_capacity}, RestMethod::get);
        return true;
    }
    bool prepare(const RestGzipFixture& fixture, bool reusable, bool corrupt = false,
                 u32 request_bytes = 0) noexcept {
        if (!begin_request(reusable, request_bytes)) return false;
        u8 header[256];
        ProtocolWriter writer{{header, sizeof(header)}, 0};
        protocol_writer_append_literal(&writer, "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Encoding: gzip\r\nContent-Length: ");
        protocol_writer_append_u64(&writer, fixture.bytes);
        if (reusable) protocol_writer_append_literal(&writer, "\r\n\r\n");
        else protocol_writer_append_literal(&writer, "\r\nConnection: close\r\n\r\n");
        if (response_plaintext_received(runtime, {header, writer.used}, false) != TlsStreamReadAction::continue_read ||
            response_plaintext_received(runtime, {fixture.encoded, fixture.bytes}, false) != TlsStreamReadAction::complete) return false;
        if (corrupt) runtime->response_body[fixture.bytes - 8] ^= 1; // CRC failure after output was produced.
        return true;
    }
    bool finish(u64 now_ms = 1) noexcept { return finalize_response(&client, runtime, now_ms); }
    bool respond(u16 status, Utf8View body, Utf8View retry_header = {}, u64 now_ms = 1) noexcept {
        u8 head[256]{};
        ProtocolWriter writer{{head, sizeof(head)}, 0};
        if (!protocol_writer_append_literal(&writer, "HTTP/1.1 ") ||
            !protocol_writer_append_u64(&writer, status) ||
            !protocol_writer_append_literal(
                &writer, " Response\r\nContent-Type: application/json\r\nContent-Length: ") ||
            !protocol_writer_append_u64(&writer, body.bytes) ||
            (retry_header.bytes &&
             !protocol_writer_append_bytes(
                 &writer, {reinterpret_cast<const u8*>(retry_header.data), retry_header.bytes})) ||
            !protocol_writer_append_literal(&writer, "\r\n\r\n"))
            return false;
        const auto received = response_plaintext_received(runtime, {head, writer.used}, false);
        return (body.bytes ? received == TlsStreamReadAction::continue_read &&
                                 response_plaintext_received(
                                     runtime, {reinterpret_cast<const u8*>(body.data), body.bytes},
                                     false) == TlsStreamReadAction::complete
                           : received == TlsStreamReadAction::complete) &&
               finish(now_ms);
    }
    bool correct(const RestGzipFixture& fixture) noexcept {
        if (runtime->completed.body_bytes != fixture.decoded_bytes || client.request_state != request_state_ready) return false;
        for (u32 i = 0; i < fixture.decoded_bytes; ++i) {
            const u8 expected = i == 0 || i + 1 == fixture.decoded_bytes ? '"' : static_cast<u8>('a' + (i - 1) % 26);
            if (runtime->response_body[i] != expected) return false;
        }
        return true;
    }
    u64 committed() noexcept {
        MEMORY_BASIC_INFORMATION region{};
        VirtualQuery(runtime, &region, sizeof(region));
        u64 bytes = region.State == MEM_COMMIT ? region.RegionSize : 0;
        if (runtime->decompression) {
            VirtualQuery(runtime->decompression, &region, sizeof(region));
            if (region.AllocationBase != runtime && region.State == MEM_COMMIT) bytes += region.RegionSize;
        }
        return bytes;
    }
    void consume() noexcept { release_completed_response(&client, runtime); }
};
NetworkWorkerStep publish_stop_rate_receipt(void* context, NetworkLoop*,
                                            const NetworkWorkerEvent& event) noexcept {
    if (event.kind != NetworkWorkerEventKind::stop_requested) return {INFINITE, false};
    auto* probe = static_cast<RestStorageProbe*>(context);
    // Publication occurs only after the real Stop call has posted its worker
    // stop signal. No socket or auth decoder participates in this fixture.
    probe->runtime->completed = {};
    probe->runtime->completed.request_id = 77;
    probe->runtime->completed.status_code = 429;
    probe->runtime->completed.retry_at_ms = 900'000'123;
    probe->runtime->completed.body_bytes = 64;
    InterlockedExchange(&probe->client.request_state, request_state_ready);
    return {INFINITE, true};
}
} // namespace

void test_rest_response_storage(void (*check)(bool, const char*) noexcept) noexcept {
    {
        u8 targets[3][96]{};
        const MessageHistoryQuery queries[]{{0, 50, MessageHistoryPosition::latest},
                                            {987, 25, MessageHistoryPosition::before},
                                            {654, 100, MessageHistoryPosition::after}};
        RestEndpointKey keys[3]{};
        bool valid = true;
        for (u32 i = 0; i < 3; ++i) {
            const auto written =
                write_message_history_target(123, queries[i], {targets[i], sizeof(targets[i])});
            valid = valid && written.ok();
            keys[i] = endpoint_key({targets[i], written.bytes});
        }
        u8 post_target[96]{};
        const auto post_written = write_message_create_target(123, {post_target, sizeof(post_target)});
        valid = valid && post_written.ok();
        const auto post = endpoint_key({post_target, post_written.bytes});
        constexpr auto other_path = utf8_literal("/api/v9/channels/124/messages");
        const auto other = endpoint_key({reinterpret_cast<const u8*>(other_path.data), other_path.bytes});
        for (const auto key : keys)
            valid = valid && key.key_low == post.key_low && key.key_high == post.key_high &&
                    key.path_bytes == post_written.bytes;
        valid = valid && (other.key_low != post.key_low || other.key_high != post.key_high);
        check(valid, "rest503_endpoint_keys_share_real_history_queries_and_post_path_but_isolate_channels");

        RestEndpointGate gate{};
        RestEndpointLease first{}, peer{}, waiting{}, isolated{};
        valid = valid &&
                endpoint_gate_acquire(&gate, keys[0], 1, &first).kind == EndpointGateKind::acquired &&
                endpoint_gate_acquire(&gate, keys[1], 1, &peer).kind == EndpointGateKind::acquired &&
                endpoint_gate_observe(&gate, first, 101) && endpoint_gate_observe(&gate, peer, 201) &&
                endpoint_gate_observe(&gate, first, 151) && endpoint_gate_release(&gate, &first, 2) &&
                endpoint_gate_release(&gate, &peer, 2);
        const auto blocked = endpoint_gate_acquire(&gate, keys[2], 200, &waiting);
        valid = valid && blocked.kind == EndpointGateKind::waiting && blocked.wait_until_ms == 201 &&
                !waiting.generation &&
                endpoint_gate_acquire(&gate, other, 2, &isolated).kind == EndpointGateKind::acquired &&
                endpoint_gate_release(&gate, &isolated, 2) &&
                endpoint_gate_acquire(&gate, post, 201, &first).kind == EndpointGateKind::acquired &&
                endpoint_gate_acquire(&gate, keys[0], 201, &waiting).kind == EndpointGateKind::busy &&
                endpoint_gate_release(&gate, &first, 201, false) &&
                endpoint_gate_acquire(&gate, keys[1], 201, &first).kind == EndpointGateKind::acquired &&
                endpoint_gate_observe(&gate, first, 301) && endpoint_gate_release(&gate, &first, 202);
        const auto extended = endpoint_gate_acquire(&gate, post, 300, &waiting);
        valid = valid && extended.kind == EndpointGateKind::waiting && extended.wait_until_ms == 301 &&
                endpoint_gate_acquire(&gate, keys[0], 301, &first).kind == EndpointGateKind::acquired;
        const RestEndpointLease stale = first;
        valid = valid && endpoint_gate_release(&gate, &first, 301) &&
                endpoint_gate_acquire(&gate, post, 301, &first).kind == EndpointGateKind::acquired &&
                endpoint_gate_acquire(&gate, keys[2], 301, &peer).kind == EndpointGateKind::acquired;
        auto stale_copy = stale;
        valid = valid && !endpoint_gate_release(&gate, &stale_copy, 302) &&
                !endpoint_gate_observe(&gate, stale, 999) &&
                endpoint_gate_recheck(&gate, first, 302).kind == EndpointGateKind::acquired &&
                endpoint_gate_release(&gate, &first, 302) && endpoint_gate_release(&gate, &peer, 302);
        check(valid,
              "rest503_gate_max_floor_single_recovery_probe_temporary_deferral_and_stale_lease_safety");
    }
    {
        RestEndpointGate gate{};
        RestEndpointLease leases[kRestEndpointGateCapacity]{};
        bool valid = true;
        for (u32 i = 0; i < kRestEndpointGateCapacity; ++i) {
            u8 target[96]{};
            ProtocolWriter writer{{target, sizeof(target)}, 0};
            protocol_writer_append_literal(&writer, "/api/v9/channels/");
            protocol_writer_append_u64(&writer, i + 1);
            protocol_writer_append_literal(&writer, "/messages");
            valid = valid &&
                    endpoint_gate_acquire(&gate, endpoint_key({target, writer.used}), 1, &leases[i]).kind ==
                        EndpointGateKind::acquired;
        }
        constexpr auto extra_path = utf8_literal("/api/v9/channels/999/messages");
        const auto extra = endpoint_key({reinterpret_cast<const u8*>(extra_path.data), extra_path.bytes});
        RestEndpointLease newcomer{};
        valid = valid && endpoint_gate_acquire(&gate, extra, 1, &newcomer).kind == EndpointGateKind::busy;
        for (u32 i = 0; i < kRestEndpointGateCapacity; ++i)
            valid = valid && endpoint_gate_observe(&gate, leases[i], 100 + i) &&
                    endpoint_gate_release(&gate, &leases[i], 2);
        const auto full = endpoint_gate_acquire(&gate, extra, 99, &newcomer);
        valid = valid && full.kind == EndpointGateKind::waiting && full.wait_until_ms == 100 &&
                !newcomer.generation &&
                endpoint_gate_acquire(&gate, extra, 100, &newcomer).kind == EndpointGateKind::acquired;
        if (valid) {
            auto& entry = gate.entries[newcomer.index];
            entry.in_flight = static_cast<u16>(~u16{0});
            RestEndpointLease overflow{};
            valid =
                endpoint_gate_acquire(&gate, extra, 100, &overflow).kind != EndpointGateKind::acquired &&
                entry.in_flight == static_cast<u16>(~u16{0}) && !overflow.generation;
            entry.in_flight = 1;
            valid = valid && endpoint_gate_release(&gate, &newcomer, 100);
        }
        check(valid,
              "rest503_gate_capacity_never_evicts_floors_or_inflight_entries_and_counts_do_not_wrap");
    }
    {
        RestSharedState shared{};
        RestStorageProbe probe;
        bool valid = probe.initialize(4096, false, &shared);
        RestEndpointLease active{};
        for (u32 i = 0; valid && i < kRestEndpointGateCapacity; ++i) {
            u8 target[96]{};
            ProtocolWriter writer{{target, sizeof(target)}, 0};
            protocol_writer_append_literal(&writer, "/api/v9/channels/");
            protocol_writer_append_u64(&writer, i + 1);
            protocol_writer_append_literal(&writer, "/messages");
            RestEndpointLease lease{};
            valid =
                endpoint_gate_acquire(&shared.endpoint_gate, endpoint_key({target, writer.used}), 1, &lease)
                    .kind == EndpointGateKind::acquired;
            if (i + 1 == kRestEndpointGateCapacity) active = lease;
            else
                valid = valid && endpoint_gate_observe(&shared.endpoint_gate, lease, 1000 + i) &&
                        endpoint_gate_release(&shared.endpoint_gate, &lease, 2);
        }
        if (valid) {
            auto* r = probe.runtime;
            constexpr auto target = utf8_literal("/api/v9/channels/999/messages?limit=50");
            r->command.endpoint_key =
                endpoint_key({reinterpret_cast<const u8*>(target.data), target.bytes});
            r->command.target_bytes = target.bytes;
            copy_bytes(r->request_target, target.data, target.bytes);
            r->command.route = {99, 999, RestMethod::get, RestMajorParameter::channel};
            r->command.request_id = 92;
            r->command.timeout_ms = 5000;
            probe.client.request_state = request_state_active;
            acquire_request(&probe.client, r, nullptr, 2);
            valid = r->rate_wait_until_ms == 1000 && !r->waiting_for_peer && !r->endpoint_lease.generation &&
                    endpoint_gate_release(&shared.endpoint_gate, &active, 3);
            shared.endpoint_gate.global_retry_at_ms = 500;
            NetworkWorkerEvent event{};
            event.kind = NetworkWorkerEventKind::completion;
            event.now_ms = 3;
            event.poll.completion.kind = NetworkOperationKind::signal;
            event.poll.completion.signal = &r->rate_signal;
            event.poll.completion.signal_value = kRateSignalValue;
            event.poll.completion.succeeded = true;
            const auto step = worker_handler(&probe.client, nullptr, event);
            valid = valid && !step.exit && r->rate_wait_until_ms == 500 && !r->waiting_for_peer &&
                    r->transaction.phase == RestTransactionPhase::idle &&
                    !r->endpoint_lease.generation && !shared.mutation_owner && !probe.client.requests &&
                    !probe.client.responses;
            probe.client.request_state = request_state_cancel_active;
            cancel_request(&probe.client, r);
            valid = valid && r->completed.error == RestClientError::cancelled &&
                    probe.client.request_state == request_state_ready && !r->request_target[0];
        }
        check(valid, "rest503_capacity_timer_wait_reacts_to_peer_release_signal_and_rechecks_global_floor_"
                     "without_send");
    }
    {
        const struct {
            u16 status;
            Utf8View body;
            Utf8View header;
            bool auth;
            bool floor;
            bool action = false;
            u32 retry_ms = 1250;
            u32 hold_ms = 1251;
        } responses[]{
            {503, utf8_literal("{}"), utf8_literal("\r\nRetry-After: 1.25"), false, true},
            {503, utf8_literal("{}"), {}, false, true, false, 1250, 5001},
            {503, utf8_literal("{}"), utf8_literal("\r\nRetry-After: 0"), false, true, false, 0, 5001},
            {200, utf8_literal("{}"), utf8_literal("\r\nRetry-After: 1.25"), false, false},
            {403, utf8_literal(R"({"code":50001})"), utf8_literal("\r\nRetry-After: 1.25"), false, false},
            {503,
             utf8_literal(
                 R"({"captcha_key":["required"],"captcha_service":"hcaptcha","captcha_sitekey":"synthetic"})"),
             utf8_literal("\r\nRetry-After: 1.25"), false, true, true},
            {503,
             utf8_literal(R"({"code":60003,"mfa":{"ticket":"synthetic","methods":[{"type":"totp"}]}})"),
             utf8_literal("\r\nRetry-After: 1.25"), false, true},
            {503, utf8_literal(R"({"code":40002})"), utf8_literal("\r\nRetry-After: 1.25"), false, true,
             true},
            {503, utf8_literal("{}"), utf8_literal("\r\nRetry-After: 1.25"), true, true}};
        for (const auto& response : responses) {
            RestStorageProbe probe;
            bool valid = probe.initialize(4096) && probe.begin_request(true);
            if (valid) {
                const auto key = probe.runtime->command.endpoint_key;
                probe.runtime->user_auth_mode = response.auth;
                valid =
                    probe.respond(response.status, response.body, response.header) &&
                    probe.client.request_state == request_state_ready &&
                    probe.runtime->completed.transport_ok() &&
                    probe.runtime->completed.status_code == response.status &&
                    !probe.runtime->completed.rate_limited && !probe.runtime->completed.global_rate_limit &&
                    api_rejection_requires_action(probe.runtime->completed.rejection) == response.action &&
                    probe.runtime->completed.retry_at_ms == (response.action         ? 0
                                                             : response.floor        ? response.hold_ms
                                                             : response.header.bytes ? 1 + response.retry_ms
                                                                                     : 0) &&
                    probe.runtime->completed.rate.retry_after_ms ==
                        (response.header.bytes ? response.retry_ms : 0) &&
                    !probe.runtime->endpoint_gate->global_retry_at_ms &&
                    !probe.runtime->endpoint_lease.generation &&
                    probe.runtime->completed.body_bytes == response.body.bytes &&
                    bytes_equal(probe.runtime->response_body, response.body.data, response.body.bytes) &&
                    !probe.runtime->command.target_bytes && !probe.client.requests &&
                    probe.client.responses == 1;
                const auto acquired = endpoint_gate_acquire(probe.runtime->endpoint_gate, key, 2,
                                                            &probe.runtime->endpoint_lease);
                valid = valid &&
                        acquired.kind ==
                            (response.floor ? EndpointGateKind::waiting : EndpointGateKind::acquired) &&
                        (!response.floor || acquired.wait_until_ms == response.hold_ms);
                if (!response.floor)
                    valid = valid && endpoint_gate_release(probe.runtime->endpoint_gate,
                                                           &probe.runtime->endpoint_lease, 2);
            }
            check(valid, "rest503_shipping_finalizer_gates_future_admission_including_challenges_and_auth_"
                         "without_replay");
        }
    }
    {
        RestSharedState shared{};
        RestEndpointKey retained{};
        bool valid = true;
        {
            RestStorageProbe original;
            valid = original.initialize(4096, false, &shared) && original.begin_request(true);
            if (valid) {
                retained = original.runtime->command.endpoint_key;
                const u32 target_bytes = original.runtime->command.target_bytes;
                valid = original.respond(503, utf8_literal("{}"), utf8_literal("\r\nRetry-After: 1.25")) &&
                        original.runtime->completed.retry_at_ms == 1251;
                for (u32 i = 0; valid && i < target_bytes; ++i)
                    valid = original.runtime->request_target[i] == 0;
                original.consume();
            }
        }
        RestStorageProbe replacement;
        valid = valid && replacement.initialize(4096, false, &shared);
        if (valid) {
            auto* r = replacement.runtime;
            constexpr auto target = utf8_literal("/api/v9/channels/123/messages?before=777&limit=25");
            r->command.endpoint_key =
                endpoint_key({reinterpret_cast<const u8*>(target.data), target.bytes});
            r->command.target_bytes = target.bytes;
            copy_bytes(r->request_target, target.data, target.bytes);
            r->command.route = {77, 123, RestMethod::post, RestMajorParameter::channel};
            r->command.request_id = 91;
            r->command.timeout_ms = 1000;
            r->command.body_bytes = 6;
            memset(r->request_body, 0xA5, 6);
            replacement.client.request_state = request_state_active;
            acquire_request(&replacement.client, r, nullptr, 2);
            valid = r->endpoint_gate == &shared.endpoint_gate &&
                    r->command.endpoint_key.key_low == retained.key_low &&
                    r->command.endpoint_key.key_high == retained.key_high &&
                    replacement.client.request_state == request_state_active &&
                    replacement.client.phase == static_cast<LONG>(RestClientPhase::rate_wait) &&
                    r->rate_wait_until_ms == 1251 && !r->waiting_for_peer &&
                    !r->endpoint_lease.generation && !shared.mutation_owner &&
                    !replacement.client.requests && !replacement.client.responses &&
                    r->request_body[5] == 0xA5 && bytes_equal(r->request_target, target.data, target.bytes);
            replacement.client.request_state = request_state_cancel_active;
            cancel_request(&replacement.client, r);
            valid = valid && r->completed.request_id == 91 &&
                    r->completed.error == RestClientError::cancelled && !r->completed.body_bytes &&
                    replacement.client.request_state == request_state_ready &&
                    !r->endpoint_lease.generation &&
                    !shared.mutation_owner && !replacement.client.requests &&
                    replacement.client.responses == 1;
            for (u32 i = 0; valid && i < target.bytes; ++i) valid = r->request_target[i] == 0;
            for (u32 i = 0; valid && i < 6; ++i) valid = r->request_body[i] == 0;
            RestEndpointLease lease{};
            const auto blocked = endpoint_gate_acquire(&shared.endpoint_gate, retained, 3, &lease);
            valid = valid && blocked.kind == EndpointGateKind::waiting && blocked.wait_until_ms == 1251;
        }
        check(valid, "rest503_shared_floor_survives_worker_replacement_and_gated_post_cancel_has_no_send_"
                     "lease_or_mutation");
    }
    {
        RestSharedState shared{};
        RestStorageProbe sender;
        bool valid = sender.initialize(4096, false, &shared) && sender.begin_request(true, 6);
        if (valid) {
            auto* r = sender.runtime;
            RestEndpointLease peer{};
            valid = endpoint_gate_acquire(&shared.endpoint_gate, r->command.endpoint_key, 1, &peer).kind ==
                        EndpointGateKind::acquired &&
                    endpoint_gate_observe(&shared.endpoint_gate, peer, ~u64{0}) &&
                    endpoint_gate_release(&shared.endpoint_gate, &peer, 2);
            // The lane already reserved its rate slot before another response
            // installed the floor while DNS/TLS was in progress.
            r->transaction.phase = RestTransactionPhase::acquired;
            memset(r->request_body, 0xA5, 6);
            shared.mutation_owner = &sender.client;
            const auto sent = begin_request_send(&sender.client, r);
            valid = valid && sent.kind == TlsStreamEventKind::drained &&
                    r->transaction.phase == RestTransactionPhase::idle &&
                    !r->endpoint_lease.generation && !shared.mutation_owner &&
                    r->rate_wait_until_ms == ~u64{0} && !sender.client.requests &&
                    !sender.client.responses && r->request_body[5] == 0xA5 && r->command.target_bytes != 0;
            sender.client.request_state = request_state_cancel_active;
            cancel_request(&sender.client, r);
            valid = valid && r->completed.error == RestClientError::cancelled &&
                    sender.client.request_state == request_state_ready && !r->request_body[5];
        }
        check(valid,
              "rest503_presend_recheck_defers_reserved_post_before_any_plaintext_send_and_cancels_cleanly");
    }
    {
        RestStorageProbe saturated;
        bool valid = saturated.initialize(4096) && saturated.begin_request(true);
        if (valid) {
            const auto key = saturated.runtime->command.endpoint_key;
            valid = saturated.respond(503, utf8_literal("{}"), utf8_literal("\r\nRetry-After: 1.25"),
                                      ~u64{0} - 10) &&
                    saturated.runtime->completed.retry_at_ms == ~u64{0};
            RestEndpointLease lease{};
            const auto blocked =
                endpoint_gate_acquire(saturated.runtime->endpoint_gate, key, ~u64{0} - 1, &lease);
            valid = valid && blocked.kind == EndpointGateKind::waiting && blocked.wait_until_ms == ~u64{0};
        }
        check(valid, "rest503_numeric_retry_deadline_saturates_without_wrap_or_early_admission");
    }
    {
        RestStorageProbe malformed;
        bool valid = malformed.initialize(4096) && malformed.begin_request(true);
        if (valid) {
            const auto key = malformed.runtime->command.endpoint_key;
            const auto& fixture = rest_gzip_fixtures[0];
            u8 head[256]{};
            ProtocolWriter writer{{head, sizeof(head)}, 0};
            protocol_writer_append_literal(
                &writer, "HTTP/1.1 503 Service Unavailable\r\nContent-Type: application/json\r\n"
                         "Content-Encoding: gzip\r\nRetry-After: 1.25\r\nContent-Length: ");
            protocol_writer_append_u64(&writer, fixture.bytes);
            protocol_writer_append_literal(&writer, "\r\n\r\n");
            valid = response_plaintext_received(malformed.runtime, {head, writer.used}, false) ==
                        TlsStreamReadAction::continue_read &&
                    response_plaintext_received(malformed.runtime, {fixture.encoded, fixture.bytes},
                                                false) == TlsStreamReadAction::complete;
            malformed.runtime->response_body[fixture.bytes - 8] ^= 1;
            valid = valid && !malformed.finish(~u64{0} - 10);
            cancel_rate_lease(malformed.runtime);
            RestEndpointLease lease{};
            const auto blocked =
                endpoint_gate_acquire(malformed.runtime->endpoint_gate, key, ~u64{0} - 1, &lease);
            valid = valid && blocked.kind == EndpointGateKind::waiting &&
                    blocked.wait_until_ms == ~u64{0} && !malformed.runtime->endpoint_lease.generation &&
                    !malformed.client.requests &&
                    !malformed.client.responses;
        }
        check(valid, "rest503_valid_retry_header_floor_survives_gzip_decode_failure_and_lease_release");
    }
    {
        constexpr Utf8View invalid_headers[]{utf8_literal("\r\nRetry-After: later"),
                                             utf8_literal("\r\nRetry-After: -1"),
                                             utf8_literal("\r\nRetry-After: NaN")};
        for (const auto header : invalid_headers) {
            RestStorageProbe malformed;
            bool valid = malformed.initialize(4096) && malformed.begin_request(true);
            if (valid) {
                const auto key = malformed.runtime->command.endpoint_key;
                valid = !malformed.respond(503, utf8_literal("{}"), header);
                cancel_rate_lease(malformed.runtime);
                RestEndpointLease lease{};
                valid = valid &&
                        endpoint_gate_acquire(malformed.runtime->endpoint_gate, key, 2, &lease).kind ==
                            EndpointGateKind::acquired &&
                        endpoint_gate_release(malformed.runtime->endpoint_gate, &lease, 2) &&
                        !malformed.client.requests && !malformed.client.responses;
            }
            check(valid, "rest503_invalid_retry_header_never_invents_an_endpoint_floor");
        }
    }
    {
        constexpr auto mfa =
            utf8_literal(R"({"code":60003,"mfa":{"ticket":"synthetic","methods":[{"type":"totp"}]}})");
        constexpr auto invalid = utf8_literal(R"({"code":50014})");
        // Deterministic gzip encodings of the two synthetic JSON receipts.
        constexpr u8 mfa_gzip[]{
            0x1f, 0x8b, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0xff, 0xab, 0x56, 0x4a, 0xce, 0x4f,
            0x49, 0x55, 0xb2, 0x32, 0x33, 0x30, 0x30, 0x30, 0xd6, 0x51, 0xca, 0x4d, 0x4b, 0x54, 0xb2,
            0xaa, 0x56, 0x2a, 0xc9, 0x4c, 0xce, 0x4e, 0x2d, 0x51, 0xb2, 0x52, 0x2a, 0xae, 0xcc, 0x2b,
            0xc9, 0x48, 0x05, 0x72, 0x95, 0x80, 0x72, 0xa9, 0x25, 0x19, 0xf9, 0x29, 0xc5, 0x4a, 0x56,
            0xd1, 0x40, 0x05, 0x95, 0x05, 0x40, 0x4d, 0x4a, 0x25, 0xf9, 0x25, 0x05, 0x4a, 0xb5, 0xb1,
            0xb5, 0xb5, 0x00, 0xc4, 0xf6, 0x71, 0x61, 0x47, 0x00, 0x00, 0x00};
        constexpr u8 invalid_gzip[]{0x1f, 0x8b, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0xff, 0xab, 0x56,
                                    0x4a, 0xce, 0x4f, 0x49, 0x55, 0xb2, 0x32, 0x35, 0x30, 0x30, 0x34, 0xa9,
                                    0x05, 0x00, 0xe9, 0x8b, 0x1c, 0xf7, 0x0e, 0x00, 0x00, 0x00};
        for (u32 scenario = 0; scenario < 11; ++scenario) {
            RestSharedState shared{};
            RestStorageProbe probe;
            RestClient peer{};
            peer.shared = &shared;
            bool valid = probe.initialize(4096, true, &shared) && probe.begin_request(true);
            if (valid) {
                const bool gzip = scenario == 1 || scenario == 3 || scenario == 6 || scenario == 8;
                const bool ordinary = scenario == 2 || scenario == 3;
                Utf8View body = ordinary         ? invalid
                                : scenario == 4  ? utf8_literal("{")
                                : scenario == 5  ? utf8_literal(R"({"code":60003})")
                                : scenario == 10 ? Utf8View{}
                                                 : mfa;
                ConstSlice<u8> wire{reinterpret_cast<const u8*>(body.data), body.bytes};
                if (gzip)
                    wire = ordinary ? ConstSlice<u8>{invalid_gzip, sizeof(invalid_gzip)}
                                    : ConstSlice<u8>{mfa_gzip, sizeof(mfa_gzip)};
                u8 head[256]{};
                ProtocolWriter writer{{head, sizeof(head)}, 0};
                protocol_writer_append_literal(
                    &writer,
                    "HTTP/1.1 401 Unauthorized\r\nContent-Type: application/json\r\nContent-Length: ");
                protocol_writer_append_u64(&writer, wire.count);
                if (gzip) protocol_writer_append_literal(&writer, "\r\nContent-Encoding: gzip");
                if (scenario == 7) protocol_writer_append_literal(&writer, "\r\nContent-Encoding: deflate");
                protocol_writer_append_literal(&writer, "\r\n\r\n");
                const auto received =
                    response_plaintext_received(probe.runtime, {head, writer.used}, false);
                valid = wire.count ? received == TlsStreamReadAction::continue_read &&
                                         response_plaintext_received(probe.runtime, wire, false) ==
                                             TlsStreamReadAction::complete
                                   : received == TlsStreamReadAction::complete;
                if (scenario == 6) probe.runtime->response_body[wire.count - 8] ^= 1;
                if (scenario == 8) shared.authentication_rejected = 1;
                if (scenario == 9) probe.client.authentication_rejected = 1;
                const bool finished = valid && probe.finish();
                const bool elevation = scenario == 0 || scenario == 1 || scenario == 8 || scenario == 9;
                const bool rejected = !elevation || scenario == 8 || scenario == 9;
                valid =
                    valid && finished == (scenario != 6 && scenario != 7) &&
                    rest_client_status(&probe.client).authentication_rejected == rejected &&
                    rest_client_status(&peer).authentication_rejected == (!elevation || scenario == 8) &&
                    probe.client.requests == 0 && probe.client.responses == (finished ? 1 : 0);
                if (finished)
                    valid = valid && probe.runtime->completed.status_code == 401 &&
                            probe.runtime->completed.transport_ok() &&
                            !probe.runtime->completed.rate_limited &&
                            (scenario == 10 ||
                             bytes_equal(probe.runtime->response_body, body.data, body.bytes));
                if (elevation)
                    valid = valid && probe.runtime->completed.rejection.has_code &&
                            probe.runtime->completed.rejection.code == 60003;
            }
            check(valid, "rest401_mfa_elevation_preserves_session_plain_and_gzip_while_invalid_decode_"
                         "failures_and_existing_peer_rejections_stay_latched_without_replay");
        }
    }
    {
        constexpr Utf8View bodies[]{
            utf8_literal("{"),
            utf8_literal(
                R"({"captcha_key":["required"],"captcha_service":"hcaptcha","captcha_sitekey":"synthetic"})")};
        // A 429 holds its path for Retry-After, else 5 s, whatever its body says (Discord's clients do).
        constexpr const char* cases[][3]{
            {"rest429_auth_malformed_holds_default_floor_without_replay",
             "rest429_auth_malformed_preserves_header_floor_without_replay",
             "rest429_ordinary_malformed_preserves_header_floor_without_replay"},
            {"rest429_auth_captcha_holds_default_floor_without_replay",
             "rest429_auth_captcha_preserves_header_floor_without_replay",
             "rest429_ordinary_captcha_is_terminal_and_preserves_endpoint_floor"}};
        for (u32 body_index = 0; body_index < 2; ++body_index) {
            const auto body = bodies[body_index];
            for (u32 variant = 0; variant < 3; ++variant) {
                const bool header = variant != 0;
                const bool auth = variant != 2;
                const bool action_required = !auth && body_index == 1;
                RestStorageProbe probe;
                bool valid = probe.initialize(4096) && probe.begin_request(true);
                if (valid) {
                    const auto key = probe.runtime->command.endpoint_key;
                    probe.runtime->user_auth_mode = auth;
                    u8 head[256]{};
                    ProtocolWriter writer{{head, sizeof(head)}, 0};
                    protocol_writer_append_literal(&writer,
                                                   "HTTP/1.1 429 Too Many Requests\r\nContent-Type: "
                                                   "application/json\r\nContent-Length: ");
                    protocol_writer_append_u64(&writer, body.bytes);
                    if (header) protocol_writer_append_literal(&writer, "\r\nRetry-After: 1.25");
                    protocol_writer_append_literal(&writer, "\r\n\r\n");
                    valid = response_plaintext_received(probe.runtime, {head, writer.used}, false) ==
                                TlsStreamReadAction::continue_read &&
                            response_plaintext_received(
                                probe.runtime, {reinterpret_cast<const u8*>(body.data), body.bytes},
                                false) == TlsStreamReadAction::complete &&
                            probe.finish() && probe.client.request_state == request_state_ready &&
                            probe.runtime->completed.transport_ok() &&
                            probe.runtime->completed.status_code == 429 &&
                            probe.runtime->completed.rate_limited == !action_required &&
                            probe.runtime->completed.retry_at_ms ==
                                (action_required ? 0 : header ? 1251 : 1 + kRestDefaultRetryAfterMs) &&
                            api_rejection_requires_action(probe.runtime->completed.rejection) ==
                                action_required &&
                            probe.runtime->completed.rate.retry_after_ms == (header ? 1250 : 0) &&
                            probe.client.requests == 0 && probe.client.responses == 1;
                    // The response cannot authorize replay of verification, while its
                    // pause still holds a later request to the path.
                    RestEndpointLease lease{};
                    const auto acquired = endpoint_gate_acquire(probe.runtime->endpoint_gate, key, 2, &lease);
                    valid = valid && acquired.kind == EndpointGateKind::waiting &&
                            acquired.wait_until_ms == (header ? 1251 : 1 + kRestDefaultRetryAfterMs) &&
                            !probe.runtime->endpoint_gate->global_retry_at_ms;
                }
                check(valid, cases[body_index][variant]);
            }
        }
    }
    {
        // A route 429 holds only its path for the body's retry_after; a global one holds every path.
        constexpr auto other_path = utf8_literal("/api/v9/channels/124/messages");
        const auto other = endpoint_key({reinterpret_cast<const u8*>(other_path.data), other_path.bytes});
        bool valid = true;
        for (u32 global = 0; global < 2; ++global) {
            RestStorageProbe probe;
            valid = valid && probe.initialize(4096) && probe.begin_request(true);
            if (!valid) break;
            const auto key = probe.runtime->command.endpoint_key;
            valid = probe.respond(429, global ? utf8_literal(R"({"retry_after":2,"global":true})")
                                              : utf8_literal(R"({"retry_after":2,"global":false})")) &&
                    probe.runtime->completed.rate_limited &&
                    probe.runtime->completed.global_rate_limit == (global != 0) &&
                    probe.runtime->completed.retry_at_ms == 2001;
            RestEndpointLease same{}, elsewhere{};
            const auto held = endpoint_gate_acquire(probe.runtime->endpoint_gate, key, 2000, &same);
            const auto open_path = endpoint_gate_acquire(probe.runtime->endpoint_gate, other, 2000, &elsewhere);
            valid = valid && held.kind == EndpointGateKind::waiting && held.wait_until_ms == 2001 &&
                    open_path.kind == (global ? EndpointGateKind::waiting : EndpointGateKind::acquired) &&
                    (global || endpoint_gate_release(probe.runtime->endpoint_gate, &elsewhere, 2000)) &&
                    endpoint_gate_acquire(probe.runtime->endpoint_gate, other, 2001, &elsewhere).kind ==
                        EndpointGateKind::acquired;
        }
        check(valid, "rest429_holds_its_path_only_and_a_global_429_holds_every_path");
    }
    {
        RestStorageProbe probe;
        bool valid = probe.initialize(4096);
        if (valid) {
            probe.runtime->user_auth_mode = true;
            probe.runtime->completed = {};
            probe.runtime->completed.request_id = 55;
            probe.runtime->completed.status_code = 429;
            probe.runtime->completed.retry_at_ms = 123;
            RestClientResponse receipt{};
            // In-progress publication is never a safe receipt to inspect.
            probe.client.request_state = request_state_publishing;
            capture_user_auth_stop_receipt(&probe.client, &receipt);
            valid = !receipt.status_code && !receipt.retry_at_ms;
            probe.client.request_state = request_state_ready;
            capture_user_auth_stop_receipt(&probe.client, &receipt);
            valid = valid && receipt.request_id == 55 && receipt.status_code == 429 &&
                    receipt.retry_at_ms == 123 && !receipt.body_bytes;
            probe.runtime->completed.status_code = 200;
            receipt = {};
            capture_user_auth_stop_receipt(&probe.client, &receipt);
            valid = valid && !receipt.status_code && !receipt.request_id;
            probe.client.request_state = request_state_active;
            valid =
                valid && network_worker_start(&probe.client.worker, publish_stop_rate_receipt, &probe).ok();
            if (probe.client.worker.thread) {
                const auto stopped = rest_client_stop_user_auth(&probe.client, 3000, &receipt);
                valid = valid && stopped.ok() && !probe.client.runtime && !probe.client.worker.thread &&
                        receipt.request_id == 77 && receipt.status_code == 429 &&
                        receipt.retry_at_ms == 900'000'123 && !receipt.body_bytes;
            }
        }
        check(
            valid,
            "rest_auth_stop_reads_only_published429_metadata_including_receipt_published_during_real_join");
    }
    {
        // The shipping Details owner has the same shared rates/body arena as
        // the ordinary account lane. Exercise the largest valid browser target
        // in that storage without a credential, worker or socket.
        RestSharedState shared{};
        RestStorageProbe details;
        bool valid = details.initialize(256 * 1024, true, &shared);
        char name[400];
        for (u32 at = 0; at < sizeof(name); at += 4) {
            name[at] = static_cast<char>(0xF0);
            name[at + 1] = static_cast<char>(0x9F);
            name[at + 2] = static_cast<char>(0x98);
            name[at + 3] = static_cast<char>(0x80);
        }
        const ThreadBrowserRequest request{~u64{0}, 10, {name, sizeof(name)}, 0, ThreadBrowserMode::search,
                                           {}};
        if (valid) {
            auto* r = details.runtime;
            r->encrypted_storage[0] = 0xA5;
            r->request_body[0] = 0x5A;
            const auto written =
                thread_browser_write_target(request, {r->request_target, kRestClientMaximumTargetBytes});
            valid = written.ok() && written.bytes == 1258 &&
                    r->request_target[written.bytes - 1] == '0' && r->encrypted_storage[0] == 0xA5 &&
                    r->request_body[0] == 0x5A && r->request_body == r->response_body &&
                    r->endpoint_gate == &shared.endpoint_gate && !r->extended_body;
            details.client.current_request_id = 701;
            details.client.request_state = request_state_pending;
            valid = valid && !rest_client_cancel(&details.client, 700) &&
                details.client.request_state == request_state_pending &&
                rest_client_cancel(&details.client, 701) &&
                details.client.request_state == request_state_cancel_pending;
            r->completed.request_id = 702;
            r->completed.status_code = 200;
            details.client.current_request_id = 702;
            details.client.request_state = request_state_ready;
            valid = valid && !rest_client_cancel(&details.client, 702) &&
                details.client.request_state == request_state_ready && r->completed.request_id == 702 &&
                r->completed.status_code == 200;
        }
        check(valid, "rest_storage_browser_maximum_unicode_target_shared_details_layout_and_exact_cancel_preserve_ready_receipt");
    }
    const u32 capacities[]{4096, 4097, 65535, 65536, 262143, 262144, 262145, kRestClientMaximumResponseBytes};
    for (u32 capacity : capacities) for (u32 normal_user = 0; normal_user < 2; ++normal_user)
    for (u32 sharing = 0; sharing < 2; ++sharing) {
        RestSharedState shared{};
        RestStorageProbe layout;
        bool valid = layout.initialize(capacity, normal_user != 0, sharing ? &shared : nullptr);
        if (valid) {
            const auto* r = layout.runtime;
            const Slice<u8> spans[]{
                {r->request_target, kRestClientMaximumTargetBytes},
                {r->encrypted_storage, kEncryptedInputBytes}, {r->record_output, kRecordOutputBytes},
                {r->response_input, kRestMaximumHeaderBytes},
                {r->handshake_output, kHandshakeOutputBytes}};
            const auto begin = reinterpret_cast<usize>(r) + sizeof(*r) + (sharing ? 0 : sizeof(RestEndpointGate));
            const auto end = reinterpret_cast<usize>(r) + r->allocation_bytes;
            valid = (sharing ? r->endpoint_gate == &shared.endpoint_gate
                             : reinterpret_cast<usize>(r->endpoint_gate) == reinterpret_cast<usize>(r) + sizeof(*r)) &&
                (reinterpret_cast<usize>(r->handshake_output) & 4095) == 0 && r->request_body == r->response_body &&
                r->request_head >= r->response_input &&
                r->request_head + r->request_head_capacity == r->response_input + kRestMaximumHeaderBytes;
            for (u32 i = 0; valid && i < 5; ++i) {
                const usize first = reinterpret_cast<usize>(spans[i].data), last = first + spans[i].count;
                valid = first >= begin && last <= end;
                for (u32 j = 0; valid && j < i; ++j) {
                    const usize other = reinterpret_cast<usize>(spans[j].data);
                    valid = last <= other || first >= other + spans[j].count;
                }
            }
            // The body is its own reservation of the largest response, committed through the capacity.
            const u32 body = (maximum(kRestClientMaximumRequestBodyBytes, capacity) + 4095) & ~4095u;
            MEMORY_BASIC_INFORMATION region{};
            valid = valid && r->request_body == r->default_body && r->default_body_bytes == body &&
                r->body_committed == body && VirtualQuery(r->default_body, &region, sizeof(region)) &&
                region.AllocationBase == r->default_body && region.State == MEM_COMMIT && region.RegionSize == body &&
                VirtualQuery(r->default_body + body, &region, sizeof(region)) && region.State == MEM_RESERVE &&
                region.AllocationBase == r->default_body && body + region.RegionSize == kRestClientMaximumLargeResponseBytes;
            if (normal_user) valid = valid &&
                r->user_super_properties >= r->response_input + kRestMaximumHeaderBytes &&
                reinterpret_cast<const u8*>(r->user_timezone) + kRestUserTimezoneMaximumBytes <= r->handshake_output;
        }
        check(valid, "rest_storage_page_aligned_scratch_nonoverlapping_at_capacity_boundaries");
    }
    // Empty, small, exactly-handshake-sized (262144) and larger-than-handshake outputs cover both scratch owners.
    constexpr u32 storage_fixtures[]{0, 1, 4, 5};
    for (const u32 fixture_index : storage_fixtures) for (u32 sharing = 0; sharing < 2; ++sharing) {
        const auto& fixture = rest_gzip_fixtures[fixture_index];
        RestSharedState shared{};
        RestStorageProbe probe;
        const u32 capacity = maximum(kHandshakeOutputBytes, fixture.decoded_bytes);
        bool valid = probe.initialize(capacity, true, sharing ? &shared : nullptr);
        const u64 before = valid ? probe.committed() : 0;
        for (u32 cycle = 0; valid && cycle < 3; ++cycle) {
            probe.runtime->handshake_output[0] = 0xA5;
            valid = probe.prepare(fixture, (cycle & 1) == 0, false,
                cycle & 1 ? kRestClientMaximumRequestBodyBytes : 17) && probe.finish() && probe.correct(fixture);
            if (!valid) break;
            valid = probe.committed() == before + (capacity > kHandshakeOutputBytes ? capacity : 0) &&
                (capacity <= kHandshakeOutputBytes ? probe.runtime->decompression == probe.runtime->handshake_output
                                                  : probe.runtime->decompression != probe.runtime->handshake_output);
            probe.consume();
        }
        check(valid, "rest_gzip_storage_exact_output_keepalive_close_reconnect_and_commitment");
        if (!valid) continue;
        valid = probe.prepare(fixture, true, true) && !probe.finish();
        check(valid, "rest_gzip_crc_failure_fails_the_response");
        cancel_rate_lease(probe.runtime);
        erase_response_storage(probe.runtime);
        valid = probe.prepare(fixture, true);
        probe.client.request_state = request_state_cancel_active;
        valid = valid && probe.finish() && probe.runtime->completed.error == RestClientError::cancelled &&
            probe.runtime->completed.body_bytes == 0;
        check(valid, "rest_gzip_active_cancel_closes_without_exposing_output");
    }
    RestStorageProbe limited;
    bool valid = limited.initialize(4096);
    if (valid) {
        limited.runtime->handshake_output[4096] = 0x5A;
        valid = limited.prepare(rest_gzip_fixtures[4], true) && !limited.finish() &&
            limited.runtime->decompression == limited.runtime->handshake_output && limited.runtime->handshake_output[4096] == 0x5A;
    }
    check(valid, "rest_gzip_scratch_reuse_preserves_response_capacity_and_guard");
    RestStorageProbe identity;
    valid = identity.initialize(4096) && identity.begin_request(true, kRestClientMaximumRequestBodyBytes);
    if (valid) {
        constexpr char header[] = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 11\r\n\r\n";
        constexpr char body[] = "{\"ok\":true}";
        valid = response_plaintext_received(identity.runtime,
            {reinterpret_cast<const u8*>(header), sizeof(header) - 1}, false) == TlsStreamReadAction::continue_read &&
            response_plaintext_received(identity.runtime,
            {reinterpret_cast<const u8*>(body), sizeof(body) - 1}, false) == TlsStreamReadAction::complete && identity.finish();
        RestClientResponse response{};
        u8 output[16]{};
        const auto short_take = rest_client_take_response(&identity.client, &response, {output, 1});
        valid = valid && short_take.error == RestClientTakeError::output_too_small &&
            identity.client.request_state == request_state_ready;
        const auto taken = rest_client_take_response(&identity.client, &response, {output, sizeof(output)});
        valid = valid && taken.ok() && taken.body_bytes == sizeof(body) - 1 &&
            identity.client.request_state == request_state_empty;
        for (u32 i = 0; valid && i < sizeof(body) - 1; ++i) valid = output[i] == static_cast<u8>(body[i]);
    }
    check(valid, "rest_identity_response_survives_request_cleanup_and_short_output_retry");
    // A signed-in answer stays in the body after its take, unless its request marked it as carrying a credential.
    for (u32 credential = 0; credential < 2; ++credential) {
        RestStorageProbe answer;
        bool kept = answer.initialize(4096) && answer.begin_request(true);
        if (!kept) {
            check(false, "rest_credential_answer_probe");
            continue;
        }
        answer.runtime->credential_answer = credential != 0; // as rest_client_submit records it
        constexpr char head[] = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 15\r\n\r\n";
        constexpr char token[] = "{\"token\":\"abc\"}";
        kept = response_plaintext_received(answer.runtime, {reinterpret_cast<const u8*>(head), sizeof(head) - 1},
                                           false) == TlsStreamReadAction::continue_read &&
               response_plaintext_received(answer.runtime, {reinterpret_cast<const u8*>(token), sizeof(token) - 1},
                                           false) == TlsStreamReadAction::complete &&
               answer.finish();
        RestClientResponse response{};
        u8 output[32]{};
        kept = kept && rest_client_take_response(&answer.client, &response, {output, sizeof(output)}).ok() &&
               bytes_equal(output, token, sizeof(token) - 1);
        bool zero = true;
        for (u32 i = 0; i < sizeof(token) - 1; ++i) zero &= answer.runtime->response_body[i] == 0;
        check(kept && zero == (credential != 0),
              credential ? "rest_credential_answer_body_is_erased_after_take"
                         : "rest_ordinary_signed_in_answer_body_is_not_erased");
    }
    // HTTP's deflate coding is a zlib stream (here one stored block): the
    // client advertises it and decodes it like gzip.
    RestStorageProbe deflated;
    valid = deflated.initialize(4096) && deflated.begin_request(true);
    if (valid) {
        constexpr char header[] = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Encoding: deflate\r\n"
                                  "Content-Length: 22\r\n\r\n";
        constexpr u8 zlib[]{0x78, 0x01, 0x01, 0x0B, 0x00, 0xF4, 0xFF, 0x7B, 0x22, 0x6F, 0x6B,
                            0x22, 0x3A, 0x74, 0x72, 0x75, 0x65, 0x7D, 0x16, 0xE3, 0x04, 0x11};
        valid = response_plaintext_received(deflated.runtime,
                    {reinterpret_cast<const u8*>(header), sizeof(header) - 1}, false) ==
                    TlsStreamReadAction::continue_read &&
                response_plaintext_received(deflated.runtime, {zlib, sizeof(zlib)}, false) ==
                    TlsStreamReadAction::complete &&
                deflated.finish() && deflated.runtime->completed.body_bytes == 11 &&
                deflated.runtime->completed.content_encoding == RestContentEncoding::identity &&
                bytes_equal(deflated.runtime->response_body, "{\"ok\":true}", 11);
    }
    check(valid, "rest_deflate_response_is_decoded");
    RestStorageProbe small;
    valid = small.initialize(kRestClientMinimumResponseBytes);
    for (u32 i = 0; valid && i < 3; ++i) {
        valid = small.prepare(rest_gzip_fixtures[i], true, false,
                              kRestClientMaximumRequestBodyBytes) &&
                small.finish() && small.correct(rest_gzip_fixtures[i]);
        small.consume();
    }
    check(valid, "rest_maximum_request_preserves_small_and_empty_responses");
    if (valid) {
        auto* r = small.runtime;
        rest_transaction_acquire(&r->transaction, 1000, false);
        rest_transaction_begin_send(&r->transaction, kRestClientMaximumRequestBodyBytes);
        r->command.body_bytes = kRestClientMaximumRequestBodyBytes;
        for (u32 i = 0; i < r->command.body_bytes; ++i) r->request_body[i] = 0xA5;
        request_plaintext_committed(r, {r->request_body, 16384});
        valid = valid && r->request_body[0] == 0 && r->request_body[16384] == 0xA5;
        small.client.request_state = request_state_cancel_active;
        cancel_rate_lease(r);
        publish_request_error(&small.client, r, RestClientError::send, 0);
        valid = valid && r->completed.error == RestClientError::cancelled && r->completed.body_bytes == 0;
        for (u32 i = 0; valid && i < kRestClientMaximumRequestBodyBytes; ++i)
            valid = r->request_body[i] == 0;
    }
    check(valid, "rest_partial_send_cancel_erases_unsent_suffix_in_shared_storage");
    RestStorageProbe headers;
    valid = headers.initialize(kHandshakeOutputBytes, true);
    const auto receive_text = [&](Utf8View text) noexcept {
        return response_plaintext_received(headers.runtime,
            {reinterpret_cast<const u8*>(text.data), text.bytes}, false);
    };
    for (u32 cycle = 0; valid && cycle < 2; ++cycle) {
        valid = headers.begin_request(true) &&
            receive_text(utf8_literal("HTTP/1.1 200 OK\r\nX-Padding: ")) == TlsStreamReadAction::continue_read;
        u8 padding[512];
        memset(padding, 'a', sizeof(padding));
        for (u32 part = 0; valid && part < 60; ++part)
            valid = response_plaintext_received(headers.runtime, {padding, sizeof(padding)}, false) ==
                TlsStreamReadAction::continue_read;
        valid = valid && receive_text(utf8_literal("\r\nContent-Length: 2\r\n\r\n{}")) == TlsStreamReadAction::complete &&
            headers.finish() && headers.runtime->completed.body_bytes == 2 &&
            bytes_equal(headers.runtime->response_body, "{}", 2) &&
            headers.runtime->response.parsed_head.head.header_bytes > headers.runtime->request_head_capacity;
        if (!valid) break;
        headers.consume();
        for (u32 byte = 0; valid && byte < kRestMaximumHeaderBytes; ++byte)
            valid = headers.runtime->response_input[byte] == 0;
    }
    check(valid, "rest_shared_headers_keep_response_capacity_and_clear_before_reuse");
    if (valid) {
        auto* r = headers.runtime;
        rest_transaction_acquire(&r->transaction, 1000, true);
        rest_transaction_begin_send(&r->transaction, r->request_head_capacity);
        memset(r->request_head, 0xA5, r->request_head_capacity);
        // A full head, recorded as write_request_head records the head it writes.
        r->request_head_written = r->request_head_capacity;
        request_plaintext_committed(r, {r->request_head, r->request_head_capacity / 2});
        valid = valid && r->request_head[0] == 0 && r->request_head[r->request_head_capacity - 1] == 0xA5;
        headers.client.request_state = request_state_cancel_active;
        cancel_rate_lease(r);
        publish_request_error(&headers.client, r, RestClientError::send, 0);
        valid = valid && r->completed.error == RestClientError::cancelled;
        for (u32 byte = 0; valid && byte < kRestMaximumHeaderBytes; ++byte)
            valid = r->response_input[byte] == 0;
    }
    check(valid, "rest_partial_header_cancel_clears_unsent_header_suffix");
    {
        RestStorageProbe probe;
        bool valid = probe.initialize(4096) && probe.begin_request(true) &&
                     probe.respond(200, utf8_literal("{}"), {}, 1000);
        auto* r = probe.runtime;
        valid = valid && r->transport_idle_since_ms == 1000 && r->connection_request_count == 1;
        r->transport_ready = true;
        retire_idle_transport(r, 1000 + kTlsStreamIdleReuseMs - 1);
        valid = valid && r->transport_ready && r->transport.state == TlsStreamState::ready;
        retire_idle_transport(r, 1000 + kTlsStreamIdleReuseMs);
        valid = valid && !r->transport_ready && !r->connection_request_count &&
                r->transport.state == TlsStreamState::closed;
        check(valid, "rest_idle_connection_is_retired_before_the_edge_closes_it");
    }
    {
        // A retired connection leaves its buffer pages decommitted, not rewritten and resident.
        u8* const block = static_cast<u8*>(VirtualAlloc(nullptr, 512 * 1024, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        bool valid = block != nullptr;
        const auto resident = [](const u8* data, u32 bytes) noexcept {
            u32 pages = 0;
            const usize first = (reinterpret_cast<usize>(data) + 4095) & ~usize{4095};
            const usize last = (reinterpret_cast<usize>(data) + bytes) & ~usize{4095};
            for (usize page = first; page < last; page += 4096) {
                PSAPI_WORKING_SET_EX_INFORMATION info{};
                info.VirtualAddress = reinterpret_cast<void*>(page);
                pages += QueryWorkingSetEx(GetCurrentProcess(), &info, sizeof(info)) && info.VirtualAttributes.Valid;
            }
            return pages;
        };
        u32 resident_before = 0, resident_after = 0, resident_wiped = 0;
        for (u32 release = 0; valid && release < 2; ++release) {
            u8* const encrypted = block + 100;
            u8* const handshake = block + 140'000;
            u8* const record = block + 210'000;
            TlsStream stream{};
            valid = tls_stream_initialize(&stream, L"discord.com",
                                          {{encrypted, 131'072}, {handshake, 65'536}, {record, 40'000}, release != 0});
            memset(block, 0xA5, 512 * 1024);
            // The input queue reached the whole buffer: all of it can hold plaintext. The outputs hold wire bytes.
            stream.input_written = 131'072;
            const u32 before = resident(encrypted, 131'072) + resident(handshake, 65'536) + resident(record, 40'000);
            stream.state = TlsStreamState::ready;
            tls_stream_close(&stream);
            const u32 after = resident(encrypted, 131'072) + resident(handshake, 65'536) + resident(record, 40'000);
            valid = valid && stream.state == TlsStreamState::closed && stream.buffers_released == (release != 0);
            if (release) {
                MEMORY_BASIC_INFORMATION info{};
                valid = valid && VirtualQuery(encrypted + 8192, &info, sizeof(info)) && info.State == MEM_RESERVE &&
                        encrypted[0] == 0 && encrypted[3995] == 0 && encrypted[131'071] == 0 && record[0] == 0xA5 &&
                        tls_stream_restore_buffers(&stream) && !stream.buffers_released &&
                        encrypted[8192] == 0 && handshake[8192] == 0 && record[8192] == 0;
                resident_before = before;
                resident_after = after;
            } else {
                resident_wiped = after;
                valid = valid && encrypted[8192] == 0 && handshake[100] == 0xA5;
            }
        }
        check(valid && resident_after == 0 && resident_wiped == resident_before,
              "tls_stream_close_releases_buffer_pages_instead_of_wiping_them_resident");
        if (block) VirtualFree(block, 0, MEM_RELEASE);
    }
    {
        // A bodyless GET on the client's retry list is replayed after a backoff instead of being published.
        RestStorageProbe probe;
        bool valid = probe.initialize(4096) && probe.begin_request(true);
        auto* r = probe.runtime;
        r->command.retries_left = 2;
        valid = valid && probe.respond(502, utf8_literal("{}"), {}, 1000) &&
                probe.client.request_state == request_state_active && r->command.retries_left == 1 &&
                r->command.failed_requests == 1 && r->rate_wait_until_ms == 2000 &&
                r->command.retry_not_before_ms == 2000 && r->transaction.phase == RestTransactionPhase::idle &&
                !r->endpoint_lease.generation && !r->response.http.body_bytes &&
                probe.client.phase == static_cast<LONG>(RestClientPhase::rate_wait) && !probe.client.responses;
        // A wake before the backoff ends keeps waiting for its end.
        if (valid) acquire_request(&probe.client, r, nullptr, 1500);
        valid = valid && r->rate_wait_until_ms == 2000 && r->transaction.phase == RestTransactionPhase::idle;
        check(valid, "rest_retry_status_replays_a_get_after_backoff_and_wakes_do_not_cut_it_short");

        RestStorageProbe spent;
        RestStorageProbe other;
        valid = spent.initialize(4096) && spent.begin_request(true) &&
                spent.respond(502, utf8_literal("{}"), {}, 1000) &&
                spent.client.request_state == request_state_ready && spent.runtime->completed.status_code == 502 &&
                other.initialize(4096) && other.begin_request(true);
        if (valid) {
            other.runtime->command.retries_left = 3;
            valid = other.respond(500, utf8_literal("{}"), {}, 1000) && other.client.request_state == request_state_ready &&
                    other.runtime->command.failed_requests == 0;
        }
        check(valid, "rest_retry_needs_budget_and_a_listed_status");

        RestStorageProbe lost;
        valid = lost.initialize(4096) && lost.begin_request(true);
        if (valid) {
            auto* l = lost.runtime;
            l->command.retries_left = 1;
            l->transaction.reused_connection = false;
            begin_drain(&lost.client, l, RestClientError::receive, 0, false);
            const auto step = finish_drain(&lost.client, l);
            valid = !step.exit && lost.client.request_state == request_state_active &&
                    l->command.failed_requests == 1 && l->rate_wait_until_ms != 0 && !l->draining &&
                    l->transaction.phase == RestTransactionPhase::idle && !l->endpoint_lease.generation &&
                    !lost.client.responses &&
                    retryable_transport_error(RestClientError::resolve) &&
                    !retryable_transport_error(RestClientError::cancelled) &&
                    !retryable_transport_error(RestClientError::timeout) &&
                    !retryable_transport_error(RestClientError::account_restricted);
        }
        check(valid, "rest_transport_failure_replays_a_get_and_never_a_cancellation");
    }
    {
        // A request on a reused keep-alive connection that the server had closed (a reset or EOF before any answer
        // byte, or a failed write) goes once more at once with its body; never after an answer byte, nor when the
        // connection was new.
        constexpr u32 body_bytes = 6;
        constexpr u8 answer_byte[]{'H'};
        const struct {
            bool reused, eof, answered;
            RestClientError error;
            bool resent;
        } cases[]{{true, false, false, RestClientError::receive, true},
                  {true, true, false, RestClientError::response, true},
                  {true, false, false, RestClientError::send, true},
                  {true, false, true, RestClientError::receive, false},
                  {false, false, false, RestClientError::receive, false}};
        bool valid = true;
        for (const auto& test : cases) {
            RestStorageProbe probe;
            valid = valid && probe.initialize(4096) && probe.begin_request(test.reused, body_bytes);
            if (!valid) break;
            auto* r = probe.runtime;
            if (test.eof) response_plaintext_received(r, {}, true);
            if (test.answered) response_plaintext_received(r, {answer_byte, 1}, false);
            begin_drain(&probe.client, r, test.error, 0, false);
            const u64 before = clock_monotonic_milliseconds();
            const auto step = finish_drain(&probe.client, r);
            bool body_kept = true, body_erased = true;
            for (u32 i = 0; i < body_bytes; ++i) {
                body_kept = body_kept && r->request_body[i] == static_cast<u8>(i * 37u + 1);
                body_erased = body_erased && !r->request_body[i];
            }
            valid = !step.exit &&
                    (test.resent ? probe.client.request_state == request_state_active && !step.wait_milliseconds &&
                                       r->rate_wait_until_ms >= before &&
                                       r->transaction.phase == RestTransactionPhase::idle &&
                                       !r->transaction.reused_connection && r->command.body_bytes == body_bytes &&
                                       body_kept && !r->command.failed_requests && !probe.client.responses
                                 : probe.client.request_state == request_state_ready &&
                                       r->completed.error == test.error && body_erased);
        }
        check(valid, "rest_request_on_a_closed_keep_alive_connection_is_sent_once_more_before_any_answer_byte");
    }
    {
        // A response of one lane wakes the other lane only while that lane waits for admission.
        RestSharedState shared{};
        RestStorageProbe lane;
        RestStorageProbe peer;
        const bool loop = network_loop_initialize(&peer.client.worker.loop).ok();
        bool valid = loop && lane.initialize(4096, false, &shared) && peer.initialize(4096, false, &shared);
        shared.clients[0] = &lane.client;
        shared.clients[1] = &peer.client;
        // Counts the rate signals on the peer's loop. Any other completion counts as 100.
        const auto signals = [&]() noexcept {
            u32 count = 0;
            for (;;) {
                const auto polled = network_loop_poll(&peer.client.worker.loop, 0);
                if (polled.state != NetworkPollState::completion) return count;
                count += polled.completion.signal == &peer.runtime->rate_signal ? 1u : 100u;
            }
        };
        valid = valid && lane.begin_request(true) && lane.respond(200, utf8_literal("{}")) && signals() == 0;
        if (valid) {
            lane.consume();
            auto* r = peer.runtime;
            constexpr auto target = utf8_literal("/api/v9/channels/1/messages");
            r->command.endpoint_key = endpoint_key({reinterpret_cast<const u8*>(target.data), target.bytes});
            r->command.target_bytes = target.bytes;
            copy_bytes(r->request_target, target.data, target.bytes);
            r->command.route = {7, 1, RestMethod::post, RestMajorParameter::channel};
            r->command.request_id = 93;
            r->command.timeout_ms = 5000;
            peer.client.request_state = request_state_active;
            shared.mutation_owner = &lane.client;
            acquire_request(&peer.client, r, nullptr, 2);
            valid = r->waiting_for_peer &&
                    lane.begin_request(true) && lane.respond(200, utf8_literal("{}")) && signals() == 1 &&
                    !shared.mutation_owner;
        }
        if (loop) network_loop_release(&peer.client.worker.loop);
        check(valid, "rest_response_wakes_the_other_lane_only_while_it_waits_for_admission");
    }
}
} // namespace maicord
