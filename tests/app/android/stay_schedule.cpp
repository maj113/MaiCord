// Stay connected's wakeups (src/app/android/stay_schedule.hpp) and the gateway's early heartbeat
// (gateway_lifecycle_beat_early): what each gateway event asks of the alarm and the wake lock, and an hour of a phone
// in the background with the activity stopped, the processor asleep between wakes and a cellular radio, under the
// scheme before this one (a heartbeat only at its deadline, the wake lock held to its ACK) and this one.
#include "../../../src/app/android/stay_schedule.hpp"
#include "maicord/protocol/gateway/lifecycle.hpp"
#include "../../support/test_output.hpp"

namespace {
using namespace maicord;
using namespace maicord::app_detail;

constexpr u32 kInterval = 41'250; // Discord's HELLO
// The cellular network's idle timer (AOSP ConnectivityService, DATA_ACTIVITY_TIMEOUT_MOBILE default 10 s): the radio
// stays up that long after a packet.
constexpr u64 kTailMs = 10'000;
// A heartbeat's ACK: after the radio's wake-up from idle (more than 2 s, developer.android.com "Optimize network
// access"; 2.39 s mean hold of MaiCord:heartbeat on the S24, s24-batterystats-full.txt), or one round trip.
constexpr u64 kColdAckMs = 2'400, kWarmAckMs = 100;
constexpr u64 kSendMs = 5; // from the alarm to the heartbeat on the wire (worker, then the UI thread's release)
constexpr u64 kHourMs = 3'600'000;
// Bytes on the wire around one heartbeat's frame [model]: the WebSocket header (6, masked), a TLS 1.3 record (22) and
// TCP/IPv4 with timestamps (52) up; the ACK `{"t":null,"s":null,"op":11,"d":null}` (37, uncompressed) with its
// header (2), record and segment down; one bare TCP ACK.
constexpr u64 kUpOverhead = 6 + 22 + 52, kAckBytes = 37 + 2 + 22 + 52, kTcpAck = 52;

GatewayClientEvent event_of(GatewayClientEventKind kind, u64 timestamp_ms) noexcept {
    GatewayClientEvent event{};
    event.kind = kind;
    event.timestamp_ms = timestamp_ms;
    return event;
}

void wake_cases(u32* failures) noexcept {
    StaySchedule s{};
    GatewayClientEvent hello = event_of(GatewayClientEventKind::hello, 100);
    hello.heartbeat_interval_ms = kInterval;
    StayWake w = stay_wake(&s, hello);
    test_check(failures, w.alarm_ms == 0 && !w.release && s.interval_ms == kInterval && s.handshake,
               "HELLO gives the interval and starts the handshake");
    w = stay_wake(&s, event_of(GatewayClientEventKind::heartbeat_sent, 200));
    test_check(failures, w.alarm_ms == 200 + kInterval && !w.release,
               "the handshake's first heartbeat sets the alarm and keeps the lock for the resume");
    w = stay_wake(&s, event_of(GatewayClientEventKind::resumed, 900));
    test_check(failures, w.alarm_ms == 0 && w.release && !s.handshake, "RESUMED ends the handshake and lets go");
    w = stay_wake(&s, event_of(GatewayClientEventKind::heartbeat_sent, 41'000));
    test_check(failures, w.alarm_ms == 41'000 + kInterval && w.release,
               "a heartbeat on the wire lets go at once, and the alarm is one interval after it");
    w = stay_wake(&s, event_of(GatewayClientEventKind::heartbeat_acknowledged, 43'000));
    test_check(failures, w.alarm_ms == 0 && w.release, "the ACK lets go and leaves the alarm");
    w = stay_wake(&s, event_of(GatewayClientEventKind::dispatch, 44'000));
    test_check(failures, w.alarm_ms == 0 && !w.release, "a dispatch asks for nothing");
    GatewayClientEvent retry = event_of(GatewayClientEventKind::reconnecting, 50'000);
    retry.retry_delay_ms = 3'000;
    w = stay_wake(&s, retry);
    test_check(failures, w.alarm_ms == 53'000 && w.release, "a delayed retry sets the alarm and lets go until then");
    retry.retry_delay_ms = 0;
    w = stay_wake(&s, retry);
    test_check(failures, w.alarm_ms == 0 && !w.release, "a retry at once keeps the lock for the connection");
    w = stay_wake(&s, event_of(GatewayClientEventKind::ready, 60'000));
    test_check(failures, w.release && !s.handshake, "READY lets go");
}

void beat_early_cases(u32* failures) noexcept {
    GatewayLifecycle l{};
    gateway_lifecycle_connected(&l, false);
    gateway_lifecycle_hello(&l, GatewayHello{kInterval}, 0, 1'000);
    test_check(failures, gateway_lifecycle_beat_early(&l, 1'000).action == GatewayLifecycleAction::none,
               "no early heartbeat before READY: the first one keeps its jitter");
    gateway_lifecycle_tick(&l, 1'000);
    gateway_lifecycle_session_ready(&l);
    test_check(failures, gateway_lifecycle_beat_early(&l, 30'000).action == GatewayLifecycleAction::none,
               "no early heartbeat while an ACK is awaited: the tick finds a zombie connection");
    gateway_lifecycle_heartbeat_acknowledged(&l);
    test_check(failures,
               gateway_lifecycle_beat_early(&l, 1'000 + kInterval / 2 - 1).action == GatewayLifecycleAction::none &&
                   l.next_heartbeat_ms == 1'000 + kInterval,
               "a heartbeat under half an interval old does not go early");
    const u64 at = 1'000 + kInterval / 2;
    test_check(failures,
               gateway_lifecycle_beat_early(&l, at).action == GatewayLifecycleAction::send_heartbeat &&
                   l.awaiting_heartbeat_ack && l.next_heartbeat_ms == at + kInterval &&
                   gateway_lifecycle_tick(&l, 1'000 + kInterval).action == GatewayLifecycleAction::none,
               "half an interval old, it goes and the next one is due an interval after it");
}

struct Phone {
    u32 frame_gap_ms; // the mean gap between the session's frames (dispatches), 0 for none
    u32 other_gap_ms; // the mean gap between other apps' transfers, 0 for none
};

struct Tally {
    u64 alarms, heartbeats, promotions, lock_ms, bytes, longest_gap_ms, shortest_gap_ms;
};

// A gap of mean `mean`, uniform in 1 .. 2 * mean.
u64 gap(u32* seed, u32 mean) noexcept {
    *seed = *seed * 1'664'525u + 1'013'904'223u;
    return (*seed >> 8) % (2ull * mean) + 1;
}

// One hour of the background session. `early`: this scheme (a heartbeat goes with the radio when it is half an
// interval old, the lock goes once it is on the wire); else the one before (a heartbeat at its deadline only, the lock
// held to the ACK).
Tally hour(Phone phone, bool early) noexcept {
    constexpr u64 kNever = ~0ull;
    Tally t{0, 0, 0, 0, 0, 0, kNever};
    GatewayLifecycle l{};
    gateway_lifecycle_connected(&l, false);
    gateway_lifecycle_hello(&l, GatewayHello{kInterval}, 0, 0);
    gateway_lifecycle_tick(&l, 0);
    gateway_lifecycle_session_ready(&l);
    gateway_lifecycle_heartbeat_acknowledged(&l);
    StaySchedule schedule{};
    GatewayClientEvent hello = event_of(GatewayClientEventKind::hello, 0);
    hello.heartbeat_interval_ms = kInterval;
    stay_wake(&schedule, hello);
    stay_wake(&schedule, event_of(GatewayClientEventKind::ready, 0));
    u64 alarm = stay_wake(&schedule, event_of(GatewayClientEventKind::heartbeat_sent, 0)).alarm_ms;
    u32 frames_seed = 7, others_seed = 11;
    u64 next_frame = phone.frame_gap_ms ? gap(&frames_seed, phone.frame_gap_ms) : kNever;
    u64 next_other = phone.other_gap_ms ? gap(&others_seed, phone.other_gap_ms) : kNever;
    u64 ack = kNever, radio_until = kTailMs, last_beat = 0, locked_at = kNever;
    u8 frame[160];
    const GatewayQosPayload idle{0, false};
    const auto send = [&](u64 now) noexcept {
        ++t.heartbeats;
        const u64 since = now - last_beat;
        t.longest_gap_ms = since > t.longest_gap_ms ? since : t.longest_gap_ms;
        t.shortest_gap_ms = since < t.shortest_gap_ms ? since : t.shortest_gap_ms;
        last_beat = now;
        t.bytes += gateway_write_heartbeat(l, &idle, Slice<u8>{frame, sizeof(frame)}).bytes + kUpOverhead + kAckBytes +
                   kTcpAck;
        const bool cold = now >= radio_until;
        t.promotions += cold;
        ack = now + (cold ? kColdAckMs : kWarmAckMs);
        radio_until = ack + kTailMs;
        const StayWake wake = stay_wake(&schedule, event_of(GatewayClientEventKind::heartbeat_sent, now));
        alarm = wake.alarm_ms;
        if (early && wake.release && locked_at != kNever) {
            t.lock_ms += kSendMs;
            locked_at = kNever;
        }
    };
    const auto radio_up = [&](u64 now) noexcept {
        if (early && gateway_lifecycle_beat_early(&l, now).action == GatewayLifecycleAction::send_heartbeat)
            send(now);
    };
    for (;;) {
        u64 now = alarm;
        now = next_frame < now ? next_frame : now;
        now = next_other < now ? next_other : now;
        now = ack < now ? ack : now;
        if (now >= kHourMs) break;
        if (now == ack) {
            ack = kNever;
            gateway_lifecycle_heartbeat_acknowledged(&l);
            stay_wake(&schedule, event_of(GatewayClientEventKind::heartbeat_acknowledged, now));
            if (locked_at != kNever) {
                const u64 held = now - locked_at;
                t.lock_ms += held < 3'000 ? held : 3'000;
                locked_at = kNever;
            }
        } else if (now == alarm) {
            ++t.alarms;
            locked_at = now;
            if (early) radio_up(now);
            else if (gateway_lifecycle_tick(&l, now).action == GatewayLifecycleAction::send_heartbeat)
                send(now);
        } else if (now == next_frame) {
            next_frame = now + gap(&frames_seed, phone.frame_gap_ms);
            radio_until = now + kTailMs > radio_until ? now + kTailMs : radio_until;
            if (gateway_lifecycle_frame_received(&l, now).action == GatewayLifecycleAction::send_heartbeat)
                send(now);
            else radio_up(now);
        } else {
            next_other = now + gap(&others_seed, phone.other_gap_ms);
            // The listener hears the default network become active, not each packet of an active one.
            const bool woke = now >= radio_until;
            radio_until = now + kTailMs > radio_until ? now + kTailMs : radio_until;
            if (woke) radio_up(now);
        }
    }
    return t;
}

void report(const char* name, const Tally& before, const Tally& after) noexcept {
    test_write_line(name);
    const char* labels[] = {"  alarms ", "  heartbeats ", "  radio_wakes ", "  wake_lock_ms ", "  bytes ",
                            "  longest_gap_ms ", "  shortest_gap_ms "};
    const u64 values[][2] = {{before.alarms, after.alarms},         {before.heartbeats, after.heartbeats},
                             {before.promotions, after.promotions}, {before.lock_ms, after.lock_ms},
                             {before.bytes, after.bytes},           {before.longest_gap_ms, after.longest_gap_ms},
                             {before.shortest_gap_ms, after.shortest_gap_ms}};
    for (u32 i = 0; i < 7; ++i) {
        test_write_text(labels[i]);
        test_write_u64(values[i][0]);
        test_write_text(" -> ");
        test_write_u64(values[i][1]);
        test_write_line("");
    }
}

void hour_cases(u32* failures) noexcept {
    const Tally idle_before = hour({0, 0}, false), idle_after = hour({0, 0}, true);
    report("idle", idle_before, idle_after);
    test_check(failures,
               idle_before.alarms == 87 && idle_after.alarms == 87 && idle_after.heartbeats == 87 &&
                   idle_after.promotions == 87 && idle_before.lock_ms == 87 * kColdAckMs &&
                   idle_after.lock_ms == 87 * kSendMs && idle_after.bytes == idle_before.bytes,
               "an idle hour: 87 alarms and heartbeats, the lock held 5 ms each instead of 2.4 s");
    // Other apps' transfers (about 51 radio wakes an hour, the S24's) and the session's frames.
    const Phone phones[] = {{0, 120'000}, {0, 70'000}, {60'000, 70'000}, {300'000, 70'000}, {15'000, 0}};
    const char* names[] = {"others 120 s", "others 70 s", "frames 60 s, others 70 s", "frames 300 s, others 70 s",
                           "frames 15 s"};
    for (u32 i = 0; i < 5; ++i) {
        const Tally before = hour(phones[i], false), after = hour(phones[i], true);
        report(names[i], before, after);
        test_check(failures,
                   after.longest_gap_ms <= kInterval && after.shortest_gap_ms >= kInterval / 2 &&
                       after.alarms < before.alarms && after.promotions < before.promotions &&
                       after.lock_ms < before.lock_ms && after.heartbeats <= 2 * before.heartbeats,
                   "with the radio up for other work: no heartbeat late or under half an interval, fewer alarms "
                   "and radio wakes");
    }
}
} // namespace

MAICORD_TEST_ENTRY(maicord_stay_schedule_entry) {
    u32 failures = 0;
    wake_cases(&failures);
    beat_early_cases(&failures);
    hour_cases(&failures);
    test_exit(failures, "stay_schedule");
}
