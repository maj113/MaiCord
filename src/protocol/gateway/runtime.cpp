#include "maicord/protocol/gateway/runtime.hpp"
#include "maicord/core/deadline.hpp"

#include "maicord/core/memory.hpp"
#include "maicord/core/utf.hpp"

namespace maicord {
namespace {

u32 scale_inclusive(u32 random, u32 maximum_value) noexcept {
    return static_cast<u32>((static_cast<u64>(random) * (static_cast<u64>(maximum_value) + 1)) >> 32);
}

bool has_wss_scheme(const char* value, u32 bytes) noexcept {
    static constexpr char scheme[] = "wss://";
    if (bytes <= sizeof(scheme) - 1) {
        return false;
    }
    for (u32 index = 0; index < sizeof(scheme) - 1; ++index) {
        if (value[index] != scheme[index]) {
            return false;
        }
    }
    return true;
}

} // namespace

GatewayResumeCaptureError gateway_resume_capture(GatewayResumeState* state, const GatewayReady& ready,
                                                 u64 sequence) noexcept {
    if (!ready.session_id.encoded.data || ready.session_id.encoded.bytes == 0 ||
        !ready.resume_gateway_url.encoded.data || ready.resume_gateway_url.encoded.bytes == 0) {
        return GatewayResumeCaptureError::invalid_input;
    }

    // One pass per string: the decoder validates the whole string and sizes it before it writes, and writes
    // nothing that does not fit.
    GatewayResumeState captured{};
    const JsonStringDecodeResult session = json_string_decode_utf8(
        ready.session_id, Slice<char>{captured.session_id, kGatewaySessionIdCapacity - 1});
    const JsonStringDecodeResult url = json_string_decode_utf8(
        ready.resume_gateway_url, Slice<char>{captured.resume_url, kGatewayResumeUrlCapacity - 1});
    if ((!session.ok() && session.error != JsonStringDecodeError::output_too_small) ||
        (!url.ok() && url.error != JsonStringDecodeError::output_too_small)) {
        return GatewayResumeCaptureError::invalid_string;
    }
    if (!session.ok()) {
        return GatewayResumeCaptureError::session_id_too_large;
    }
    if (!url.ok()) {
        return GatewayResumeCaptureError::resume_url_too_large;
    }
    captured.session_id[session.bytes] = 0;
    captured.resume_url[url.bytes] = 0;
    captured.session_id_bytes = session.bytes;
    captured.resume_url_bytes = url.bytes;
    captured.sequence = sequence;
    captured.valid = true;
    if (!gateway_resume_validate(captured)) {
        return GatewayResumeCaptureError::invalid_url;
    }
    *state = captured;
    return GatewayResumeCaptureError::none;
}

void gateway_resume_clear(GatewayResumeState* state) noexcept {
    secure_clear_bytes(state, sizeof(*state));
}

bool gateway_resume_validate(const GatewayResumeState& state) noexcept {
    if (!state.valid || state.session_id_bytes == 0 ||
        state.session_id_bytes >= kGatewaySessionIdCapacity || state.resume_url_bytes == 0 ||
        state.resume_url_bytes >= kGatewayResumeUrlCapacity ||
        state.session_id[state.session_id_bytes] != 0 || state.resume_url[state.resume_url_bytes] != 0 ||
        !has_wss_scheme(state.resume_url, state.resume_url_bytes)) {
        return false;
    }
    return utf8_validate(Utf8View{state.session_id, state.session_id_bytes}).valid &&
           utf8_validate(Utf8View{state.resume_url, state.resume_url_bytes}).valid;
}

GatewayReconnectDelay gateway_reconnect_next(GatewayReconnectBackoff* backoff, u32 random) noexcept {
    const u32 current = backoff->delay_ms ? backoff->delay_ms : 1'000u;
    const u32 next = current + scale_inclusive(random, 2 * current);
    backoff->delay_ms = next < 60'000u ? next : 60'000u;
    backoff->failures = backoff->failures < 5 ? backoff->failures + 1 : 5;
    return GatewayReconnectDelay{backoff->delay_ms, backoff->failures == 5};
}

bool gateway_resume_expired(u64 last_ack_ms, u64 now_ms) noexcept {
    return last_ack_ms != 0 && now_ms > last_ack_ms && now_ms - last_ack_ms > 180'000;
}

void gateway_reconnect_reset(GatewayReconnectBackoff* backoff) noexcept {
    reset_value<GatewayReconnectBackoff>(backoff);
}

u32 gateway_ready_failure_delay(u32 failures) noexcept {
    if (failures == 0)
        return 0;
    const u32 shift = failures - 1 < 7 ? failures - 1 : 7;
    const u32 delay = 5'000u << shift;
    return delay < 600'000u ? delay : 600'000u;
}

namespace {

void expire_sends(GatewayRateLimiter* limiter, u64 now_ms) noexcept {
    while (limiter->count != 0) {
        const u64 oldest = limiter->timestamps[limiter->head];
        if (now_ms < oldest || now_ms - oldest < kGatewaySendWindowMs) {
            break;
        }
        limiter->head = (limiter->head + 1) % kGatewaySendLimit;
        --limiter->count;
    }
}

void record_send(GatewayRateLimiter* limiter, u64 now_ms) noexcept {
    const u32 tail = (limiter->head + limiter->count) % kGatewaySendLimit;
    limiter->timestamps[tail] = now_ms;
    ++limiter->count;
}

bool control_action(GatewayLifecycleAction action) noexcept {
    return action == GatewayLifecycleAction::send_heartbeat || action == GatewayLifecycleAction::send_identify ||
           action == GatewayLifecycleAction::send_resume;
}

} // namespace

GatewayRateLimitStep gateway_rate_limit_acquire(GatewayRateLimiter* limiter, u64 now_ms) noexcept {
    expire_sends(limiter, now_ms);
    if (limiter->count >= kGatewayCommandLimit) {
        // The send that has to leave the window before one more command fits.
        const u32 leaving = (limiter->head + limiter->count - kGatewayCommandLimit) % kGatewaySendLimit;
        return GatewayRateLimitStep{deadline_after(limiter->timestamps[leaving], kGatewaySendWindowMs), false};
    }
    record_send(limiter, now_ms);
    return GatewayRateLimitStep{now_ms, true};
}

void gateway_rate_limit_record_control(GatewayRateLimiter* limiter, u64 now_ms) noexcept {
    expire_sends(limiter, now_ms);
    if (limiter->count == kGatewaySendLimit) {
        limiter->head = (limiter->head + 1) % kGatewaySendLimit;
        --limiter->count;
    }
    record_send(limiter, now_ms);
}

bool gateway_outbound_enqueue(GatewayOutboundQueue* queue, GatewayLifecycleAction action) noexcept {
    if (queue->count == kGatewayOutboundActionCapacity) {
        return false;
    }
    const u32 tail = (queue->head + queue->count) % kGatewayOutboundActionCapacity;
    queue->actions[tail] = action;
    ++queue->count;
    return true;
}

GatewayOutboundStep gateway_outbound_take(GatewayOutboundQueue* queue, u64 now_ms) noexcept {
    if (queue->count == 0) {
        return GatewayOutboundStep{0, GatewayLifecycleAction::none, GatewayOutboundState::idle};
    }
    u32 index = 0;
    if (control_action(queue->actions[queue->head])) {
        gateway_rate_limit_record_control(&queue->limiter, now_ms);
    } else {
        const GatewayRateLimitStep limited = gateway_rate_limit_acquire(&queue->limiter, now_ms);
        if (!limited.acquired) {
            // A control action behind the waiting commands goes first.
            while (++index < queue->count &&
                   !control_action(queue->actions[(queue->head + index) % kGatewayOutboundActionCapacity])) {
            }
            if (index == queue->count) {
                return GatewayOutboundStep{limited.next_allowed_ms, GatewayLifecycleAction::none,
                                           GatewayOutboundState::rate_limited};
            }
            gateway_rate_limit_record_control(&queue->limiter, now_ms);
        }
    }
    const GatewayLifecycleAction action = queue->actions[(queue->head + index) % kGatewayOutboundActionCapacity];
    if (index == 0) {
        queue->head = (queue->head + 1) % kGatewayOutboundActionCapacity;
    } else {
        // The actions after the taken one move up by one.
        for (u32 at = index; at + 1 < queue->count; ++at) {
            queue->actions[(queue->head + at) % kGatewayOutboundActionCapacity] =
                queue->actions[(queue->head + at + 1) % kGatewayOutboundActionCapacity];
        }
    }
    --queue->count;
    return GatewayOutboundStep{now_ms, action, GatewayOutboundState::action};
}

void gateway_outbound_reset(GatewayOutboundQueue* queue) noexcept {
    reset_value<GatewayOutboundQueue>(queue);
}

} // namespace maicord
