#include "maicord/app/voice/udp_discovery.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/deadline.hpp"
#include "maicord/core/win32_error.hpp"
#include "maicord/core/win32_kernel.hpp"

namespace maicord {
namespace {
void finish(VoiceUdpDiscovery* discovery) noexcept {
    if (discovery->phase != VoiceUdpPhase::closing || !network_datagram_idle(discovery->socket))
        return;
    SecureZeroMemory(discovery->request, sizeof(discovery->request));
    SecureZeroMemory(discovery->response, sizeof(discovery->response));
    reset_value(&discovery->external);
    discovery->phase = VoiceUdpPhase::closed;
}
void fail(VoiceUdpDiscovery* discovery, VoiceUdpError error, u32 native) noexcept {
    discovery->error = error;
    discovery->native_error = native;
    voice_udp_close(discovery);
}
// Media takes over an idle socket: the answer counts once no request is being sent.
void ready(VoiceUdpDiscovery* discovery) noexcept {
    if (discovery->received && !discovery->socket.send_pending) {
        discovery->phase = VoiceUdpPhase::ready;
        discovery->deadline_ms = discovery->expiry_ms = 0;
    }
}
bool receive(VoiceUdpDiscovery* discovery) noexcept {
    const auto result =
        network_datagram_receive(&discovery->socket, {discovery->response, sizeof(discovery->response)});
    if (!result.ok())
        fail(discovery, VoiceUdpError::receive, static_cast<u32>(result.native_error));
    return result.ok();
}
// UDP may lose the request or the answer: each request schedules the next one, 200 ms doubling.
bool request(VoiceUdpDiscovery* discovery, u64 now_ms) noexcept {
    voice_discovery_request(discovery->ssrc, discovery->request);
    const auto sent =
        network_datagram_send(&discovery->socket, {discovery->request, sizeof(discovery->request)});
    if (!sent.ok()) {
        fail(discovery, VoiceUdpError::send, static_cast<u32>(sent.native_error));
        return false;
    }
    const u64 resend = kVoiceUdpDiscoveryResendMs << minimum<u32>(discovery->requests, 6);
    ++discovery->requests;
    discovery->deadline_ms = minimum(deadline_after(now_ms, resend), discovery->expiry_ms);
    return true;
}
} // namespace
bool voice_udp_drained(const VoiceUdpDiscovery& discovery) noexcept {
    return !discovery.socket.open && network_datagram_idle(discovery.socket);
}
void voice_udp_close(VoiceUdpDiscovery* discovery) noexcept {
    discovery->deadline_ms = discovery->expiry_ms = 0;
    discovery->phase = VoiceUdpPhase::closing;
    network_datagram_close(&discovery->socket);
    finish(discovery);
}
bool voice_udp_begin(VoiceUdpDiscovery* discovery, NetworkLoop* loop, const NetworkAddress& peer, u32 ssrc,
                     u64 now_ms) noexcept {
    if (!voice_udp_drained(*discovery) || !ssrc)
        return false;
    const auto opened = network_datagram_open(loop, &discovery->socket, peer);
    if (!opened.ok()) {
        fail(discovery, VoiceUdpError::open, static_cast<u32>(opened.native_error));
        return false;
    }
    discovery->phase = VoiceUdpPhase::discovering;
    discovery->error = VoiceUdpError::none;
    discovery->native_error = 0;
    reset_value(&discovery->external);
    discovery->ssrc = ssrc;
    discovery->requests = 0;
    discovery->received = false;
    discovery->expiry_ms = deadline_after(now_ms, kVoiceUdpDiscoveryMs);
    return receive(discovery) && request(discovery, now_ms);
}
void voice_udp_completion(VoiceUdpDiscovery* discovery, const NetworkCompletion& completion,
                          u64 now_ms) noexcept {
    if (completion.datagram != &discovery->socket ||
        (completion.kind != NetworkOperationKind::datagram_send &&
         completion.kind != NetworkOperationKind::datagram_receive))
        return;
    // A queued response observed at/after expiry cannot revive the attempt.
    voice_udp_tick(discovery, now_ms);
    if (discovery->phase == VoiceUdpPhase::closing) {
        finish(discovery);
        return;
    }
    if (discovery->phase != VoiceUdpPhase::discovering)
        return;
    if (completion.stale)
        return;
    if (completion.kind == NetworkOperationKind::datagram_send) {
        if (!completion.succeeded || completion.transferred != kVoiceDiscoveryBytes) {
            fail(discovery, VoiceUdpError::send, static_cast<u32>(completion.native_error));
            return;
        }
        ready(discovery);
        return;
    }
    if (!completion.succeeded) {
        // A truncated datagram (never parsed), or the error a connected socket reports for an ICMP unreachable
        // (a server port not open yet): the next request may still get an answer before expiry.
        discovery->native_error = static_cast<u32>(completion.native_error);
        receive(discovery);
        return;
    }
    VoiceDiscoveryAddress external{};
    NetworkAddress parsed{};
    if (voice_discovery_response({discovery->response, completion.transferred}, discovery->ssrc,
                                 &external) &&
        network_address_parse(external.address, 0, &parsed)) {
        discovery->external = external;
        discovery->received = true;
        // No more requests: only the expiry applies while the last one is still being sent.
        discovery->deadline_ms = discovery->expiry_ms;
        SecureZeroMemory(discovery->response, sizeof(discovery->response));
        ready(discovery);
    } else
        receive(discovery); // Ignore unrelated/control/malformed packets without extending timeout.
}
void voice_udp_tick(VoiceUdpDiscovery* discovery, u64 now_ms) noexcept {
    if (discovery->phase != VoiceUdpPhase::discovering)
        finish(discovery);
    else if (deadline_due(now_ms, discovery->expiry_ms))
        fail(discovery, VoiceUdpError::timeout, WAIT_TIMEOUT);
    else if (!deadline_due(now_ms, discovery->deadline_ms))
        return;
    else if (discovery->socket.send_pending) // Rare for UDP: the next request waits instead of waking at once.
        discovery->deadline_ms = minimum(deadline_after(now_ms, kVoiceUdpDiscoveryResendMs), discovery->expiry_ms);
    else
        request(discovery, now_ms);
}
} // namespace maicord
