#include "maicord/app/chat/threads/account_thread_browser.hpp"
#include "../../../support/rest_submit_hook.hpp"
#include "../../../support/test_output.hpp"

namespace maicord {
namespace thread_browser_account_test {
u32 failures{};
RestCapture capture;
void check(bool valid, const char* label) noexcept {
    test_check(&failures, valid, label);
}
bool exact(RestClient* rest, u64 request_id, u64 parent_id, Utf8View target) noexcept {
    return capture.safe && capture.client == rest && capture.request_id == request_id &&
           !capture.body_bytes && !capture.json && capture.route.method == RestMethod::get && capture.route.route_id == kThreadBrowserRouteId &&
           capture.route.major_key == parent_id && capture.route.major == RestMajorParameter::channel &&
           utf8_equal({reinterpret_cast<const char*>(capture.target), capture.target_bytes}, target);
}
void transport() noexcept {
    RestClient details{};
    ThreadBrowserRequest request{20, 10, {}, 0, ThreadBrowserMode::archived, {}};
    check(
        account_thread_browser_submit(&details, &request, 101).ok() &&
            exact(&details, 101, 20,
                  utf8_literal(
                      "/api/v9/channels/20/threads/"
                      "search?archived=true&sort_by=last_message_time&sort_order=desc&limit=25&offset=0")),
        "thread browser account: archived GET uses exact supplied DETAILS owner and bodyless parent-major "
        "search route");
    request.parent_id = ~u64{0};
    request.offset = 9975;
    check(account_thread_browser_submit(&details, &request, 102).ok() &&
              exact(&details, 102, ~u64{0},
                    utf8_literal("/api/v9/channels/18446744073709551615/threads/"
                                 "search?archived=true&sort_by=last_message_time&sort_order=desc&limit=25&"
                                 "offset=9975")),
          "thread browser account: full-width parent and maximum archived offset retain exact numeric "
          "identity");
}
} // namespace thread_browser_account_test
} // namespace maicord

extern "C" __declspec(noreturn) void WINAPI maicord_account_thread_browser_test_entry() noexcept {
    maicord::rest_install_capture(maicord::thread_browser_account_test::capture);
    maicord::thread_browser_account_test::transport();
    maicord::test_exit(maicord::thread_browser_account_test::failures, "thread browser account transport");
}
