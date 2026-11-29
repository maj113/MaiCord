// Exercise the shipping private response owner without a network or test-only API.
#include "../../../src/app/net/cdn_client.cpp"

#include "maicord/core/win32_kernel.hpp"

namespace maicord {
void test_cdn_response_storage(void (*check)(bool, const char*) noexcept) noexcept {
    constexpr char audio_head[] = "HTTP/1.1 200 OK\r\nContent-Length: 120\r\nContent-Type: audio/ogg\r\n\r\n";
    constexpr char codec_head[] = "HTTP/1.1 200 OK\r\nContent-Length: 120\r\nContent-Type: audio/ogg; codecs=opus\r\n\r\n";
    const auto audio_policy = validate_static_image_response(CdnImageType::ogg_opus,
        {reinterpret_cast<const u8*>(audio_head), sizeof(audio_head)-1}, 120, 1);
    check(audio_policy.ok() &&
              validate_static_image_response(CdnImageType::ogg_opus,
                  {reinterpret_cast<const u8*>(codec_head), sizeof(codec_head)-1}, 120, 1).ok() &&
              validate_static_image_response(CdnImageType::mp4,
                  {reinterpret_cast<const u8*>(audio_head), sizeof(audio_head)-1}, 120, 1).error ==
                  CdnHttpError::invalid_content_type &&
              validate_static_image_response(CdnImageType::ogg_opus,
                  {reinterpret_cast<const u8*>(audio_head), sizeof(audio_head)-1},
                  kCdnMaximumEncodedBodyBytes+1, 1).error == CdnHttpError::body_too_large,
          "cdn_audio_typed_ogg_mime_and_body_bounds_leave_video_policy_distinct");
    // The image body only needs to exceed the 64 KiB reusable tail; the video body must exceed the 16 MiB
    // image limit to prove the larger reservation streams.
    constexpr u32 body_sizes[]{256u * 1024u, 18'632'225u};
    constexpr char small_head[] = "HTTP/1.1 200 OK\r\nContent-Length: 262144\r\n\r\n";
    constexpr char video_head[] =
        "HTTP/1.1 200 OK\r\nContent-Length: 18632225\r\nContent-Type: video/mp4\r\n\r\n";
    constexpr char oversized_head[] =
        "HTTP/1.1 200 OK\r\nContent-Length: 67108865\r\nContent-Type: video/mp4\r\n\r\n";
    const ConstSlice<u8> actual_video_head{reinterpret_cast<const u8*>(video_head), sizeof(video_head) - 1};
    check(validate_static_image_response(CdnImageType::mp4, actual_video_head, body_sizes[1],
                                         0)
                  .ok() &&
              validate_static_image_response(
                  CdnImageType::mp4,
                  {reinterpret_cast<const u8*>(oversized_head), sizeof(oversized_head) - 1}, 0, 0)
                      .error == CdnHttpError::body_too_large,
          "cdn_video_body_policy_accepts_actual_18mb_header_and_rejects_image_and_over64mb_before_body");
    constexpr CdnImageType image_types[]{CdnImageType::png, CdnImageType::webp,
                                         CdnImageType::gif, CdnImageType::jpeg};
    bool image_caps = true;
    for (const auto type : image_types)
        image_caps =
            image_caps && validate_static_image_response(type, actual_video_head, 0, 0).error ==
                              CdnHttpError::body_too_large;
    check(image_caps, "cdn_video_larger_reservation_does_not_expand_ordinary_image_header_admission");
    CdnClient client{};
    const u32 reserved = static_cast<u32>(
        (sizeof(CdnClientRuntime) + fixed_storage_bytes() + kMediaMaximumEncodedVideoBytes + 4095u) & ~4095ull);
    auto* runtime =
        static_cast<CdnClientRuntime*>(VirtualAlloc(nullptr, reserved, MEM_RESERVE, PAGE_READWRITE));
    if (!runtime) {
        check(false, "cdn_response_storage_reserve");
        return;
    }
    const u32 initial = (sizeof(CdnClientRuntime) + fixed_storage_bytes() + 4095u) & ~4095u;
    if (!VirtualAlloc(runtime, initial, MEM_COMMIT, PAGE_READWRITE)) {
        VirtualFree(runtime, 0, MEM_RELEASE);
        check(false, "cdn_response_storage_initial_commit");
        return;
    }
    runtime->allocation_bytes = reserved;
    runtime->storage_committed_bytes = initial;
    runtime->response_capacity = kMediaMaximumEncodedVideoBytes;
    assign_storage(runtime);
    client.runtime = runtime;
    client.response_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    bool valid = client.response_event != nullptr;
    u8 chunk[16 * 1024];
    for (auto& byte : chunk)
        byte = 0xA5;
    u64 retained = 0;
    for (u32 round = 0; valid && round < 2; ++round) {
        u32 body_bytes = body_sizes[round];
        http_response_decoder_initialize(
            &runtime->response, {runtime->response_input, kResponseInputBytes},
            {runtime->response_head, kCdnMaximumResponseHeaderBytes},
            {runtime->response_body,
             minimum(runtime->response_capacity,
                     cdn_encoded_body_limit(round ? CdnImageType::mp4
                                                          : CdnImageType::png))},
            kCdnMaximumResponseHeaderBytes, kCdnMaximumResponseFields);
        valid = response_plaintext(runtime,
                                   round ? actual_video_head
                                         : ConstSlice<u8>{reinterpret_cast<const u8*>(small_head),
                                                          sizeof(small_head) - 1},
                                   false) == TlsStreamReadAction::continue_read;
        for (u32 offset = 0; valid && offset < body_bytes; offset += sizeof(chunk)) {
            const u32 part = minimum(static_cast<u32>(sizeof(chunk)), body_bytes - offset);
            const auto action = response_plaintext(runtime, {chunk, part}, false);
            valid = action == (offset + part == body_bytes ? TlsStreamReadAction::complete
                                                           : TlsStreamReadAction::continue_read);
        }
        runtime->completed.body_bytes = body_bytes;
        client.request_state = request_state_ready;
        const auto rejected = cdn_client_consume_response(
            &client, [](void*, const CdnClientResponse&, ConstSlice<u8>) noexcept { return false; },
            nullptr);
        MEMORY_BASIC_INFORMATION before{};
        VirtualQuery(runtime->response_body + body_bytes - 1, &before, sizeof(before));
        valid = valid && rejected.error == CdnClientTakeError::consumer_rejected &&
                before.State == MEM_COMMIT;
        const auto consumed = cdn_client_consume_response(
            &client,
            [](void* context, const CdnClientResponse&, ConstSlice<u8> body) noexcept {
                return body.count == *static_cast<const u32*>(context) && body[0] == 0xA5 &&
                       body[body.count - 1] == 0xA5;
            },
            &body_bytes);
        MEMORY_BASIC_INFORMATION after{};
        VirtualQuery(runtime->response_body + body_bytes - 1, &after, sizeof(after));
        retained = runtime->storage_committed_bytes;
        valid = valid && consumed.ok() && after.State == MEM_RESERVE && retained < initial + 128u * 1024u &&
                client.request_state == request_state_empty;
    }
    check(valid, "cdn_response_owner_releases_large_body_and_recommits_next_response_exactly");
    runtime->transport_ready = true;
    runtime->transport_idle_since_ms = 500;
    retire_idle_transport(runtime, 500 + kTlsStreamIdleReuseMs - 1);
    const bool kept = runtime->transport_ready;
    retire_idle_transport(runtime, 500 + kTlsStreamIdleReuseMs);
    check(kept && !runtime->transport_ready,
          "cdn_idle_connection_is_retired_before_the_edge_closes_it");
    {
        // A request on a reused keep-alive connection that the edge had closed (a reset or an EOF before any answer
        // byte, or a failed write) goes once more on a new connection; never after an answer byte, nor when the
        // connection was new. The test has no network loop, so the new connection fails at its start: a resent
        // request reports that failure (request) and not the closed connection's error.
        constexpr u8 answer_byte[]{'H'};
        const struct {
            bool reused, eof, answered;
            CdnClientError error;
            bool resent;
        } cases[]{{true, false, false, CdnClientError::receive, true},
                  {true, true, false, CdnClientError::response, true},
                  {true, false, false, CdnClientError::send, true},
                  {true, false, true, CdnClientError::receive, false},
                  {false, false, false, CdnClientError::receive, false}};
        bool resends = client.response_event != nullptr;
        for (const auto& test : cases) {
            runtime->command.host = CdnHost::cdn;
            runtime->command.image_type = CdnImageType::png;
            runtime->resendable = test.reused;
            client.request_state = request_state_active;
            http_response_decoder_initialize(&runtime->response, {runtime->response_input, kResponseInputBytes},
                                             {runtime->response_head, kCdnMaximumResponseHeaderBytes},
                                             {runtime->response_body, 1024}, kCdnMaximumResponseHeaderBytes,
                                             kCdnMaximumResponseFields);
            if (test.eof)
                response_plaintext(runtime, {}, true);
            if (test.answered)
                response_plaintext(runtime, {answer_byte, 1}, false);
            begin_drain(&client, runtime, test.error, CdnHttpError::none, 0);
            finish_drain(&client, runtime);
            resends = resends && client.request_state == request_state_ready &&
                      runtime->completed.error == (test.resent ? CdnClientError::request : test.error);
            recycle_request(&client, runtime);
        }
        check(resends, "cdn_request_on_a_closed_keep_alive_connection_is_sent_once_more_before_any_answer_byte");
    }
    if (client.response_event)
        CloseHandle(client.response_event);
    VirtualFree(runtime, 0, MEM_RELEASE);
}
} // namespace maicord
