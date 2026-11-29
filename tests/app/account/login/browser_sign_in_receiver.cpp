#include "maicord/sys/winsock.hpp"
#include "maicord/app/account/login/browser_sign_in_receiver.hpp"
#include "maicord/core/decimal.hpp"
#include "maicord/core/memory.hpp"
#include "../../../support/test_output.hpp"

namespace maicord {
namespace {
// The live fixture talks only to the receiver's own loopback listener.
constexpr u32 kPatienceMs = 10000;
bool wait_phase(const BrowserSignInReceiver* receiver, BrowserSignInReceiverPhase phase) noexcept {
    const u64 end = GetTickCount64() + kPatienceMs;
    while (browser_sign_in_receiver_status(receiver).phase != phase) {
        const u64 now = GetTickCount64();
        const HANDLE event = browser_sign_in_receiver_notification_handle(receiver);
        if (now >= end || !event || WaitForSingleObject(event, static_cast<DWORD>(end - now)) == WAIT_FAILED) return false;
    }
    return true;
}
struct Wire {
    u8 data[2048];
    u32 bytes;
    void add(Utf8View value) noexcept { copy_bytes(data + bytes, value.data, value.bytes); bytes += value.bytes; }
    void number(u32 value) noexcept { bytes += decimal_write(data + bytes, value); }
};
Utf8View handoff(Wire* body, Utf8View token) noexcept {
    body->add(utf8_literal("{\"cmd\":\"BROWSER_HANDOFF\",\"args\":{\"handoffToken\":\"")); body->add(token);
    body->add(utf8_literal("\"},\"nonce\":\"n1\"}"));
    return {reinterpret_cast<const char*>(body->data), body->bytes};
}
// Sends one request; returns the reply length (0: the server closed without one).
u32 send_request(u16 port, const Wire& wire, u8* reply, u32 capacity) noexcept {
    const SOCKET handle = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (handle == INVALID_SOCKET) return 0;
    const DWORD timeout = kPatienceMs;
    setsockopt(handle, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
    sockaddr_in address{}; address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK); address.sin_port = htons(port);
    u32 received = 0;
    if (connect(handle, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0 &&
        send(handle, reinterpret_cast<const char*>(wire.data), static_cast<int>(wire.bytes), 0) == static_cast<int>(wire.bytes)) {
        for (;;) {
            const int count = recv(handle, reinterpret_cast<char*>(reply + received), static_cast<int>(capacity - received), 0);
            if (count <= 0) break;
            received += static_cast<u32>(count);
        }
    }
    closesocket(handle);
    return received;
}
// One POST /rpc from the official origin.
u32 post(u16 port, Utf8View host_suffix, u8* reply, u32 capacity) noexcept {
    Wire body{};
    const Utf8View json = handoff(&body, utf8_literal("synthetic-token"));
    Wire wire{};
    wire.add(utf8_literal("POST /rpc?v=1 HTTP/1.1\r\nHost: 127.0.0.1:")); wire.number(port); wire.add(host_suffix);
    wire.add(utf8_literal("\r\nOrigin: https://discord.com\r\nContent-Type: application/json\r\nContent-Length: ")); wire.number(json.bytes);
    wire.add(utf8_literal("\r\n\r\n")); wire.add(json);
    return send_request(port, wire, reply, capacity);
}
// One GET /rpc redirect callback: it carries no Origin, so any page can send it.
u32 get(u16 port, Utf8View token, u8* reply, u32 capacity) noexcept {
    Wire body{};
    const Utf8View json = handoff(&body, token);
    Wire wire{};
    wire.add(utf8_literal("GET /rpc?v=1&payload=")); wire.add(json);
    wire.add(utf8_literal("&callback=https%3A%2F%2Fdiscord.com%2Fhandoff%3Fdone%3Dtrue HTTP/1.1\r\nHost: 127.0.0.1:"));
    wire.number(port); wire.add(utf8_literal("\r\n\r\n"));
    return send_request(port, wire, reply, capacity);
}
// Takes the current candidate; true when its exchange body holds token.
bool take(BrowserSignInReceiver* receiver, Utf8View token, u64* candidate) noexcept {
    SecureBuffer exchange{};
    if (!secure_buffer_initialize(&exchange, kBrowserSignInMaximumBodyBytes).ok()) return false;
    *candidate = browser_sign_in_receiver_status(receiver).candidate_id;
    Wire expected{};
    expected.add(utf8_literal("\"handoff_token\":\"")); expected.add(token); expected.add(utf8_literal("\""));
    const bool taken = browser_sign_in_receiver_take_exchange(receiver, 7, *candidate, &exchange).ok() &&
        test_contains(secure_buffer_view(exchange), {reinterpret_cast<const char*>(expected.data), expected.bytes});
    secure_buffer_release(&exchange);
    return taken;
}
void live_worker(void (*check)(bool, const char*) noexcept) noexcept {
    WSADATA winsock{};
    if (WSAStartup(MAKEWORD(2, 2), &winsock)) { check(false, "receiver worker: Winsock starts"); return; }
    BrowserSignInReceiver receiver{};
    check(browser_sign_in_receiver_start(&receiver, 7, 20000).ok(), "receiver worker: a bounded attempt starts");
    if (!wait_phase(&receiver, BrowserSignInReceiverPhase::waiting)) {
        // Every port of the fixed range may be held by another program.
        check(browser_sign_in_receiver_status(&receiver).error == BrowserSignInReceiverError::ports_busy,
            "receiver worker: only a fully occupied port range prevents listening");
        browser_sign_in_receiver_stop(&receiver, 5000);
        WSACleanup();
        return;
    }
    const u16 port = browser_sign_in_receiver_status(&receiver).port;
    check(port >= kBrowserSignInFirstPort && port < kBrowserSignInFirstPort + kBrowserSignInPortCount,
        "receiver worker: listens on the first free port of the fixed loopback range");
    u8 reply[4096];
    check(post(port, utf8_literal("0"), reply, sizeof(reply)) == 0 &&
            browser_sign_in_receiver_status(&receiver).phase == BrowserSignInReceiverPhase::waiting,
        "receiver worker: a request naming another host is dropped without a reply or a candidate");
    check(get(port, utf8_literal("decoy-token"), reply, sizeof(reply)) > 12 && bytes_equal(reply, "HTTP/1.1 301", 12) &&
            wait_phase(&receiver, BrowserSignInReceiverPhase::candidate_ready),
        "receiver worker: a redirect callback without an origin, which any page can send, becomes a candidate");
    u64 decoy = 0;
    check(take(&receiver, utf8_literal("decoy-token"), &decoy), "receiver worker: the first candidate leaves for its exchange");
    const u32 bytes = post(port, {}, reply, sizeof(reply));
    check(bytes > 12 && bytes_equal(reply, "HTTP/1.1 200", 12) &&
            browser_sign_in_receiver_status(&receiver).phase == BrowserSignInReceiverPhase::exchange_pending,
        "receiver worker: the official callback is answered while another candidate's exchange runs");
    check(browser_sign_in_receiver_finish_exchange(&receiver, 7, decoy, false).phase == BrowserSignInReceiverPhase::candidate_ready,
        "receiver worker: a refused decoy exchange publishes the callback that arrived meanwhile");
    u64 candidate = 0;
    check(take(&receiver, utf8_literal("synthetic-token"), &candidate) && candidate != decoy &&
            browser_sign_in_receiver_finish_exchange(&receiver, 7, candidate, true).phase == BrowserSignInReceiverPhase::complete,
        "receiver worker: the candidate leaves once, bound to the attempt key");
    check(browser_sign_in_receiver_stop(&receiver, 5000).phase == BrowserSignInReceiverPhase::complete && !receiver.runtime,
        "receiver worker: stop joins the worker and releases the runtime");
    WSACleanup();
}
} // namespace

// The shared worker is covered live here and in the captcha bridge fixture.
void test_browser_sign_in_receiver(void (*check)(bool, const char*) noexcept) noexcept {
    live_worker(check);
    BrowserSignInReceiver receiver{};
    check(browser_sign_in_receiver_status(&receiver).phase == BrowserSignInReceiverPhase::empty &&
        !browser_sign_in_receiver_notification_handle(&receiver), "empty browser receiver has no handles, retained credentials or published candidate");
    SecureBuffer output{};
    const auto initialized = secure_buffer_initialize(&output, 256);
    check(initialized.ok(), "browser fixture uses externally owned locked snapshot output");
    if (initialized.ok()) {
        constexpr Utf8View marker = utf8_literal("synthetic-preserved");
        secure_buffer_assign(&output, {reinterpret_cast<const u8*>(marker.data), marker.bytes});
        check(!browser_sign_in_receiver_copy_url(&receiver, 1, &output).ok() &&
            !browser_sign_in_receiver_take_exchange(&receiver, 1, 1, &output).ok() &&
            output.bytes == marker.bytes && bytes_equal(output.data, marker.data, marker.bytes),
            "absent/stale owners reject secret snapshots without modifying caller output");
        secure_buffer_release(&output);
    }
    check(browser_sign_in_receiver_finish_exchange(&receiver, 1, 1, true).error == BrowserSignInReceiverError::invalid_input &&
        browser_sign_in_receiver_finish_exchange(&receiver, 1, 1, false).error == BrowserSignInReceiverError::invalid_input,
        "an absent owner cannot accept or reject an exchange as an authenticated session");
    check(browser_sign_in_receiver_stop(&receiver, 0).ok() && !receiver.runtime,
        "stopping an empty receiver is idempotent and does not allocate");
}
} // namespace maicord
