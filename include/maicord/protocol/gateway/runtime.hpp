#pragma once

#include "maicord/protocol/gateway/lifecycle.hpp"

namespace maicord {

inline constexpr u32 kGatewaySessionIdCapacity = 256;
inline constexpr u32 kGatewayResumeUrlCapacity = 2048;
// The server closes a connection that sends more than kGatewaySendLimit frames in kGatewaySendWindowMs. Commands
// stop at kGatewayCommandLimit, so the heartbeats, IDENTIFY and RESUME (which never wait, as the desktop client
// sends them at once) keep the rest of the window.
inline constexpr u32 kGatewaySendLimit = 120;
inline constexpr u32 kGatewayCommandLimit = 110;
inline constexpr u64 kGatewaySendWindowMs = 60'000;
inline constexpr u32 kGatewayOutboundActionCapacity = 8;

struct GatewayResumeState {
    char session_id[kGatewaySessionIdCapacity];
    char resume_url[kGatewayResumeUrlCapacity];
    u64 sequence;
    u32 session_id_bytes;
    u32 resume_url_bytes;
    bool valid;
};

enum class GatewayResumeCaptureError : u8 {
    none,
    invalid_input,
    session_id_too_large,
    resume_url_too_large,
    invalid_string,
    invalid_url,
};

GatewayResumeCaptureError gateway_resume_capture(GatewayResumeState* state, const GatewayReady& ready,
                                                 u64 sequence) noexcept;
void gateway_resume_clear(GatewayResumeState* state) noexcept;
bool gateway_resume_validate(const GatewayResumeState& state) noexcept;

struct GatewayReconnectBackoff {
    u32 delay_ms; // The last delay; zero before the first failure.
    u32 failures; // The reconnects since the last READY/RESUMED.
};

struct GatewayReconnectDelay {
    u32 delay_ms;
    // The fifth reconnect in a row without READY/RESUMED: identify afresh, as the desktop client resets its session
    // when its backoff counts more than four failures (GatewaySocket._handleClose).
    bool reidentify;
};

// The official client's reconnect backoff: the delay starts at 1 s and each failure adds up to twice the
// previous one (random in [0, 2]x), capped at 60 s, so a retry never comes sooner than the last one did.
// The state is reset after READY/RESUMED.
GatewayReconnectDelay gateway_reconnect_next(GatewayReconnectBackoff* backoff, u32 random) noexcept;
void gateway_reconnect_reset(GatewayReconnectBackoff* backoff) noexcept;
// Whether a session whose last heartbeat acknowledgement (or connection start) was at last_ack_ms is too
// old to resume: the client identifies afresh after three minutes without one. Zero is unknown.
bool gateway_resume_expired(u64 last_ack_ms, u64 now_ms) noexcept;
// Floor before re-identifying after the n-th consecutive READY that could not
// be projected: 5 s doubling to a 10 min cap (at most ~150 IDENTIFYs a day,
// well inside the server's 1000/day session-start budget). Zero for n == 0.
u32 gateway_ready_failure_delay(u32 failures) noexcept;

struct GatewayRateLimiter {
    u64 timestamps[kGatewaySendLimit];
    u32 head;
    u32 count;
};

struct GatewayRateLimitStep {
    u64 next_allowed_ms;
    bool acquired;
};

// A command send: false (with the time the next one is allowed) while kGatewayCommandLimit sends are in the window.
GatewayRateLimitStep gateway_rate_limit_acquire(GatewayRateLimiter* limiter, u64 now_ms) noexcept;
// A heartbeat, IDENTIFY or RESUME: recorded in the window, never refused. A full record gives up its oldest send.
void gateway_rate_limit_record_control(GatewayRateLimiter* limiter, u64 now_ms) noexcept;

struct GatewayOutboundQueue {
    GatewayRateLimiter limiter;
    GatewayLifecycleAction actions[kGatewayOutboundActionCapacity];
    u32 head;
    u32 count;
};

enum class GatewayOutboundState : u8 {
    idle,
    action,
    rate_limited,
};

struct GatewayOutboundStep {
    u64 next_allowed_ms;
    GatewayLifecycleAction action;
    GatewayOutboundState state;
};

bool gateway_outbound_enqueue(GatewayOutboundQueue* queue,
                              GatewayLifecycleAction action) noexcept;
// The first queued action that may go now: a heartbeat, IDENTIFY or RESUME at once, other actions in order while the
// command budget allows. A control action goes ahead of commands that wait for the budget.
GatewayOutboundStep gateway_outbound_take(GatewayOutboundQueue* queue, u64 now_ms) noexcept;
void gateway_outbound_reset(GatewayOutboundQueue* queue) noexcept;

} // namespace maicord
