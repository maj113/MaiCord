#pragma once

#include "maicord/core/base.hpp"

namespace maicord::app_detail {

// What the client shows each loop turn: the voice session (its channel while it connects or runs), its state, and the
// DM or group call that rings this user (0 for none).
struct CallFacts {
    u64 channel, ringing;
    bool connected, mute, deaf, video;
};

// The system steps a change needs, in the order call.cpp carries them out.
enum CallStep : u32 {
    kCallRing = 1,       // An incoming call rings: the full-screen CallStyle notification, Telecom's incoming call.
    kCallRingEnd = 2,    // It stops ringing (declined, answered elsewhere, ended); the session may take it over.
    kCallBegin = 4,      // A session starts: Telecom's call (or the audio mode and focus), the foreground service.
    kCallActive = 8,     // The session connected: Telecom's call becomes active.
    kCallNotify = 16,    // The ongoing notification shows another state (mute, deafen, the channel's name).
    kCallRoute = 32,     // The route is decided again (video came or went).
    kCallEnd = 64,       // The session ended: Telecom's call ends, the audio mode and the service go back.
};

// The last facts the steps were taken for, and whether the session lost its connection after it was up (the
// notification then reads "Reconnecting…").
struct CallSession {
    CallFacts shown;
    bool reconnecting;
};

// The steps from what the session showed to `now`; the session then shows `now`.
constexpr u32 call_session_step(CallSession* session, const CallFacts& now) noexcept {
    const CallFacts was = session->shown;
    session->shown = now;
    u32 steps = 0;
    // A ring only while no session runs: joining another call while one rings ends the ring.
    const u64 ring_was = was.channel ? 0 : was.ringing, ring_now = now.channel ? 0 : now.ringing;
    if (ring_was && ring_was != ring_now) steps |= kCallRingEnd;
    if (ring_now && ring_now != ring_was) steps |= kCallRing;
    if (was.channel && now.channel != was.channel) steps |= kCallEnd;
    if (now.channel != was.channel) session->reconnecting = false;
    if (now.channel && now.channel != was.channel) steps |= kCallBegin | (now.connected ? kCallActive : 0u);
    else if (now.channel) {
        if (now.connected && !was.connected) steps |= kCallActive;
        if (!now.connected && was.connected) steps |= kCallNotify;
        if (now.connected != was.connected) session->reconnecting = !now.connected;
        if (now.mute != was.mute || now.deaf != was.deaf) steps |= kCallNotify;
        if (now.video != was.video) steps |= kCallRoute;
    }
    return steps;
}

// Where a call's audio goes. The order is the route sheet's.
enum class CallRoute : u8 { earpiece, speaker, wired, bluetooth, none };
constexpr u8 call_route_bit(CallRoute route) noexcept {
    return static_cast<u8>(1u << static_cast<u32>(route));
}
constexpr u8 kCallRouteHeadsets = call_route_bit(CallRoute::wired) | call_route_bit(CallRoute::bluetooth);

struct CallRouting {
    u8 known;          // The routes offered at the last decision.
    CallRoute current; // Where the audio goes, as the system last said.
    CallRoute chosen;  // The user's pick on the route sheet, until a headset comes or the pick goes away.
};

// The route the call should take now (`current` when it stays), from the routes the system offers (call_route_bit
// bits), whether the call shows video and whether the proximity sensor is covered. As on a phone call, a headset that
// comes takes the call (Bluetooth first when several come at once, as at the call's start). Otherwise the user's pick
// holds, else the headset in use, else another headset; without one, a video call uses the speaker, and a voice call
// the speaker until the phone is held to the ear (Discord's mobile default), the earpiece then. Held to the ear, a
// voice call leaves the speaker for the earpiece even when the user picked the speaker.
constexpr CallRoute call_route_decide(CallRouting* routing, u8 available, bool video, bool near) noexcept {
    const u8 added = available & ~routing->known & kCallRouteHeadsets;
    routing->known = available;
    const auto offered = [available](CallRoute route) noexcept {
        return route != CallRoute::none && (available & call_route_bit(route)) != 0;
    };
    const bool ear = near && !video && offered(CallRoute::earpiece);
    if (added) routing->chosen = CallRoute::none;
    else if (offered(routing->chosen))
        return routing->chosen == CallRoute::speaker && ear ? CallRoute::earpiece : routing->chosen;
    routing->chosen = CallRoute::none;
    const u8 headsets = added ? added : available & kCallRouteHeadsets;
    if (headsets)
        return headsets & call_route_bit(routing->current)       ? routing->current
               : headsets & call_route_bit(CallRoute::bluetooth) ? CallRoute::bluetooth
                                                                 : CallRoute::wired;
    if (ear) return CallRoute::earpiece;
    return offered(CallRoute::speaker) ? CallRoute::speaker : routing->current;
}

}
