#include "maicord/app/chat/messages/account_pinned_messages.hpp"
#include "../../../support/rest_submit_hook.hpp"
#include "../../../support/test_output.hpp"

namespace maicord {
namespace pinned_transport_test {
RestCapture capture;
u32 failures{};
void check(bool valid, const char* label) noexcept {
    test_check(&failures, valid, label);
}
bool exact(RestClient* rest, u64 channel_id, u64 request_id, u64 route_id,
           RestMethod method, Utf8View target) noexcept {
    return capture.safe && !capture.json && !capture.body_bytes && capture.client == rest &&
           capture.request_id == request_id &&
           capture.route.route_id == route_id && capture.route.major_key == channel_id &&
           capture.route.major == RestMajorParameter::channel && capture.route.method == method &&
           utf8_equal({reinterpret_cast<const char*>(capture.target), capture.target_bytes}, target);
}
void run() noexcept {
    RestClient rest{};
    MessagePinsRequest request{};
    request.query.channel_id = 20;
    request.query.limit = kMessagePinsPageLimit;
    check(account_pinned_messages_submit(&rest, &request, 101).ok() && capture.submissions == 1 &&
              exact(&rest, 20, 101, kMessagePinsRouteId, RestMethod::get,
                    utf8_literal("/api/v9/channels/20/messages/pins?limit=25")) &&
              capture.response_capacity == kRestClientMaximumResponseBytes,
          "pins account: bounded first page uses exact modern endpoint, channel-major authenticated owner and a "
          "response bank for 25 long messages");
    request = {};
    request.query.channel_id = ~u64{0};
    request.message_id = ~u64{0};
    request.operation = MessagePinsOperation::pin;
    check(account_pinned_messages_submit(&rest, &request, 103).ok() &&
              exact(&rest, ~u64{0}, 103, kMessagePinRouteId, RestMethod::put,
                    utf8_literal("/api/v9/channels/18446744073709551615/messages/pins/18446744073709551615")) &&
              !capture.response_capacity,
          "pins account: PUT admits exact full-width channel and message snowflakes with no body or optimistic receipt");
    request.query.channel_id = 20;
    request.message_id = 30;
    request.query.limit = kMessagePinsPageLimit;
    request.operation = MessagePinsOperation::unpin;
    check(account_pinned_messages_submit(&rest, &request, 104).ok() &&
              exact(&rest, 20, 104, kMessagePinRouteId, RestMethod::delete_method,
                    utf8_literal("/api/v9/channels/20/messages/pins/30")),
          "pins account: DELETE uses the mutation route with its own method bucket and exact request ID");
}
} // namespace pinned_transport_test
} // namespace maicord

extern "C" __declspec(noreturn) void WINAPI maicord_account_pinned_messages_test_entry() noexcept {
    maicord::rest_install_capture(maicord::pinned_transport_test::capture);
    maicord::pinned_transport_test::run();
    maicord::test_exit(maicord::pinned_transport_test::failures, "pinned messages account transport");
}
