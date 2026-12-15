#pragma once

#include "maicord/app/gateway/client_event.hpp"

namespace maicord::app_detail {

// The session's heartbeat interval (HELLO), and whether a connection is being made: from HELLO to READY or RESUMED,
// the identify or resume still follows the first heartbeat.
struct StaySchedule {
    u32 interval_ms;
    bool handshake;
};

// What one gateway event asks for: the alarm's next due time (CLOCK_BOOTTIME milliseconds, the gateway's clock; 0
// leaves the alarm as it is), and whether the wake lock goes.
struct StayWake {
    u64 alarm_ms;
    bool release;
};

inline StayWake stay_wake(StaySchedule* schedule, const GatewayClientEvent& event) noexcept {
    switch (event.kind) {
    case GatewayClientEventKind::hello:
        schedule->interval_ms = event.heartbeat_interval_ms;
        schedule->handshake = true;
        return {0, false};
    // The next heartbeat is due one interval after this one, which is on the wire: the worker makes the send call
    // before it publishes the event (src/platform/net/android/network.cpp). Its ACK wakes the processor when it comes,
    // as any frame does, and a connection that never answers is the next alarm's (the tick reconnects); a lock held
    // up to the ACK also held the processor through the radio's wake-up. In a handshake the identify or resume still
    // follows: the lock stays until the session is there.
    case GatewayClientEventKind::heartbeat_sent:
        return {schedule->interval_ms ? event.timestamp_ms + schedule->interval_ms : 0, !schedule->handshake};
    case GatewayClientEventKind::heartbeat_acknowledged: return {0, true};
    case GatewayClientEventKind::ready:
    case GatewayClientEventKind::resumed:
        schedule->handshake = false;
        return {0, true};
    // A retry after a delay: the alarm wakes the processor for it, and nothing is left to do before.
    case GatewayClientEventKind::reconnecting:
        schedule->handshake = false;
        return {event.retry_delay_ms ? event.timestamp_ms + event.retry_delay_ms : 0, event.retry_delay_ms != 0};
    default: return {0, false};
    }
}

}
