#include "net/rest_rate_retry.hpp"
#include "../../support/test_output.hpp"

// The automatic retry of an app request (net/rest_rate_retry.hpp): only an authoritative 429 with a server deadline
// schedules one, at that deadline. A verification challenge (captcha, 40002, 40004, 20026) stays with the user even
// when the answer also carries rate fields; a transport failure, a 503 or a 429 without a deadline is terminal.

namespace maicord {
namespace {

using namespace app_detail;

void retry_cases(u32* failures) noexcept {
    RestClientResponse eligible{};
    eligible.status_code = 429;
    eligible.rate_limited = true;
    eligible.retry_at_ms = 1;
    test_check(failures, rest_rate_retry_deadline(eligible) == 1,
               "rate retry keeps the exact server deadline without a local minimum");
    bool refused = true;
    for (u32 kind = 0; kind < 8; ++kind) {
        auto rejected = eligible;
        switch (kind) {
        case 0: rejected.rate_limited = false; break;
        case 1: rejected.retry_at_ms = 0; break;
        case 2: rejected.rejection.captcha = true; break;
        case 3: rejected.rejection = {40002, true, false}; break;
        case 4: rejected.rejection = {40004, true, false}; break;
        case 5: rejected.rejection = {20026, true, false}; break;
        case 6: rejected.error = RestClientError::receive; break;
        case 7: rejected.status_code = 503; break;
        }
        refused = refused && !rest_rate_retry_deadline(rejected);
    }
    test_check(failures, refused, "rate retry refuses challenges, a missing deadline and transport failures");
}

} // namespace
} // namespace maicord

MAICORD_TEST_ENTRY(maicord_rest_rate_retry_entry) {
    using namespace maicord;
    u32 failures = 0;
    retry_cases(&failures);
    test_exit(failures, "rest_rate_retry");
}
