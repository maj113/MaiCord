// The user-auth coordinator (src/app/account/login/user_auth_coordinator.cpp, compiled into this test so the cases
// reach its runtime) over a synchronous REST boundary, so the real networking implementation is not pulled in:
// password recovery, phone recovery, password reset and, on Windows, the browser handoff exchange. One entry each.
#if defined(_WIN32)
#include "maicord/sys/winsock.hpp"
#include "maicord/app/account/login/browser_login.hpp"
#include "maicord/app/account/account_profile_promotion.hpp"
#endif
#include "../../../../src/app/account/login/user_auth_coordinator.cpp"
#include "../../../../src/app/account/login/user_auth_coordinator_responses.cpp"
#include "../../../support/test_check.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/win32_kernel.hpp"

namespace maicord::user_auth_coordinator_test {
// The fixture the synchronous REST boundary reads and writes.
struct Fixture {
    SecureBuffer request, response, headers;
    RestClientResponse metadata, stop_receipt;
    UserAuthOperation operation;
    u64 request_id;
    u32 submissions, request_capacity, body_visits;
    bool ready, fail_stop, fail_submit, joined_error, any_captcha, publish_during_stop;
    RestClientPhase phase;
    RestClientError error;
} fixture{};
// The locked request, response and header buffers of the synchronous transport.
bool fixture_ready(u32 request, u32 response, u32 headers) noexcept {
    const bool ready = secure_buffer_initialize(&fixture.request, request).ok() &&
                       secure_buffer_initialize(&fixture.response, response).ok() &&
                       secure_buffer_initialize(&fixture.headers, headers).ok();
    check(ready, "user-auth coordinator: locked transport buffers initialize");
    return ready;
}
bool body(Utf8View value) noexcept {
    return secure_buffer_assign(&fixture.response, {reinterpret_cast<const u8*>(value.data), value.bytes}).ok();
}
void response(u16 status, u64 request_id, u64 retry_at = 0,
              RestClientError error = RestClientError::none) noexcept {
    fixture.metadata = {}; fixture.metadata.status_code = status; fixture.metadata.request_id = request_id;
    fixture.metadata.retry_at_ms = retry_at; fixture.metadata.error = error;
    fixture.metadata.body_bytes = fixture.response.bytes; fixture.ready = true;
}
bool erased(const UserAuthCoordinatorRuntime& runtime) noexcept {
    for (u32 i = 0; i < runtime.secrets.capacity; ++i) if (runtime.secrets.data[i]) return false;
    return !runtime.retained_request_bytes && !runtime.token_bytes && !runtime.ticket_bytes;
}
bool same_metadata(const UserAuthCoordinatorResult& a, const UserAuthCoordinatorResult& b) noexcept {
    return a.generation == b.generation && a.request_id == b.request_id && a.retry_at_ms == b.retry_at_ms &&
        a.native_error == b.native_error && a.response_bytes == b.response_bytes && a.decode_error_offset == b.decode_error_offset &&
        a.http_status == b.http_status && a.error == b.error && a.phase == b.phase && a.submit_error == b.submit_error &&
        a.transport_error == b.transport_error && a.decode_error == b.decode_error && a.scan_error == b.scan_error &&
        a.read_error == b.read_error && a.transition_error == b.transition_error && a.response_kind == b.response_kind &&
        a.content_type == b.content_type && a.content_encoding == b.content_encoding && a.body_kind == b.body_kind;
}

// Shared synchronous transport operations; case-specific observations stay in the mocks.
RestClientResult start_client(RestClient* client) noexcept {
    client->runtime = &fixture;
    client->worker.thread = reinterpret_cast<HANDLE>(1);
    fixture.phase = RestClientPhase::idle;
    fixture.error = RestClientError::none;
    RestClientResult result{}; result.phase = RestClientPhase::idle; return result;
}

RestClientResult client_status() noexcept {
    RestClientResult result{};
    result.phase = fixture.ready ? RestClientPhase::response_ready : fixture.phase;
    result.error = fixture.error;
    return result;
}

RestClientTakeResult consume_response(RestClientResponse* response,
                                       RestUserAuthConsumeFunction consume, void* context) noexcept {
    *response = fixture.metadata;
    if (!consume(context, fixture.metadata, secure_buffer_view(fixture.response)))
        return {0, RestClientTakeError::invalid_input};
    fixture.ready = false;
    secure_buffer_clear(&fixture.response);
    return {response->body_bytes, RestClientTakeError::none};
}

RestClientResult stop_client(RestClient* client) noexcept {
    RestClientResult result{};
    result.phase = fixture.fail_stop      ? RestClientPhase::draining
                   : fixture.joined_error ? RestClientPhase::failed
                                          : RestClientPhase::stopped;
    result.error = fixture.joined_error ? RestClientError::worker : RestClientError::none;
    if (!fixture.fail_stop) {
        *client = {}; fixture.ready = false;
        secure_buffer_clear(&fixture.request); secure_buffer_clear(&fixture.response); secure_buffer_clear(&fixture.headers);
    }
    return result;
}

RestClientSubmitResult record_request(const RestUserAuthRequest& value) noexcept {
    fixture.operation = value.operation; fixture.request_id = value.request_id; ++fixture.submissions;
    secure_buffer_clear(&fixture.headers);
    if (value.captcha_key) {
        const auto utf8 = [](const SecureBuffer* buffer) noexcept -> Utf8View {
            return buffer ? Utf8View{reinterpret_cast<const char*>(buffer->data), buffer->bytes} : Utf8View{};
        };
        const auto written = user_auth_write_captcha_headers(
            {utf8(value.captcha_key), utf8(value.captcha_rqtoken), utf8(value.captcha_session_id)},
            {fixture.headers.data, fixture.headers.capacity});
        if (!written.ok()) return {RestClientSubmitError::invalid_input};
        fixture.headers.bytes = written.bytes;
    }
    fixture.ready = false;
    return {RestClientSubmitError::none};
}

void stop_receipt(RestClientResponse* receipt) noexcept {
    if (receipt) {
        *receipt = {};
        if (fixture.ready && fixture.metadata.transport_ok() && fixture.metadata.status_code == 429) {
            receipt->request_id = fixture.metadata.request_id;
            receipt->status_code = 429;
            receipt->retry_at_ms = fixture.metadata.retry_at_ms;
        }
    }
}
} // namespace maicord::user_auth_coordinator_test

namespace maicord {
RestClientResult rest_client_start_user_auth_capacity(RestClient* client, u32 response, u32 capacity) noexcept {
    user_auth_coordinator_test::fixture.request_capacity = capacity;
    return rest_client_start_user_auth(client, response);
}
RestClientResult rest_client_start_user_auth(RestClient* client, u32) noexcept {
    return user_auth_coordinator_test::start_client(client);
}
RestClientSubmitResult rest_client_submit_user_auth(RestClient*, const RestUserAuthRequest& value) noexcept {
    using namespace user_auth_coordinator_test;
    fixture.any_captcha = value.captcha_key || value.captcha_rqtoken || value.captcha_session_id;
    if (fixture.fail_submit) return {RestClientSubmitError::busy};
    if (!value.body || !value.body->data ||
        (fixture.request_capacity && value.body->bytes > fixture.request_capacity) ||
        !secure_buffer_assign(&fixture.request, secure_buffer_view(*value.body)).ok())
        return {RestClientSubmitError::invalid_input};
    return record_request(value);
}
RestClientResult rest_client_status(const RestClient*) noexcept { return user_auth_coordinator_test::client_status(); }
RestClientTakeResult rest_client_consume_user_auth_response(RestClient*, RestClientResponse* response,
                                                            RestUserAuthConsumeFunction consume,
                                                            void* context) noexcept {
    ++user_auth_coordinator_test::fixture.body_visits;
    return user_auth_coordinator_test::consume_response(response, consume, context);
}
HANDLE rest_client_notification_handle(const RestClient*) noexcept { return reinterpret_cast<HANDLE>(1); }
RestClientResult rest_client_stop_user_auth(RestClient* client, u32 timeout_ms, RestClientResponse* receipt) noexcept {
    using namespace user_auth_coordinator_test;
    if (fixture.publish_during_stop) {
        fixture.metadata = fixture.stop_receipt;
        fixture.ready = true;
        fixture.publish_during_stop = false;
    }
    stop_receipt(receipt);
    return rest_client_stop(client, timeout_ms);
}
RestClientResult rest_client_stop(RestClient* client, u32) noexcept { return user_auth_coordinator_test::stop_client(client); }
} // namespace maicord

namespace maicord::user_auth_coordinator_test::recovery {
void run() noexcept {
    if (!fixture_ready(4096, 4096, 1024)) return;
    SecureBuffer identifier{}, solution{};
    check(secure_buffer_initialize(&identifier, 512).ok() && secure_buffer_initialize(&solution, 512).ok(),
        "recovery coordinator: caller locked inputs initialize");
    constexpr auto login = utf8_literal("synthetic@example.test");
    constexpr auto exact = utf8_literal("{\"login\":\"synthetic@example.test\"}");
    secure_buffer_assign(&identifier, {reinterpret_cast<const u8*>(login.data), login.bytes});
    constexpr auto solved = utf8_literal("synthetic-provider-solution");
    secure_buffer_assign(&solution, {reinterpret_cast<const u8*>(solved.data), solved.bytes});
    UserAuthCoordinator coordinator{};
    check(user_auth_coordinator_start(&coordinator).ok(), "recovery coordinator: actual secure owner starts without network");
    auto* runtime = runtime_of(&coordinator);
    if (!runtime) return;
    fixture.fail_submit = true;
    check(!user_auth_coordinator_submit_recovery(&coordinator, &identifier).ok() &&
        runtime->flow.phase == UserAuthPhase::idle && !runtime->active_request_id && erased(*runtime),
        "recovery coordinator: failed transport admission erases staging and does not commit generation");
    fixture.fail_submit = false;
    check(user_auth_coordinator_submit_recovery(&coordinator, &identifier).ok() &&
        fixture.operation == UserAuthOperation::recovery && fixture.submissions == 1 &&
        fixture.request.bytes == exact.bytes && bytes_equal(fixture.request.data, exact.data, exact.bytes),
        "recovery coordinator: admitted operation copies only exact identifier body into transport");
    secure_buffer_clear(&identifier);
    const auto first_request = runtime->active_request_id;
    check(body(utf8_literal("{\"captcha_key\":[\"required\"],\"captcha_service\":\"hcaptcha\",\"captcha_sitekey\":\"site\",\"captcha_rqtoken\":\"opaque\",\"captcha_session_id\":\"session\"}")),
        "recovery coordinator: CAPTCHA response prepared in secure storage");
    response(400, first_request);
    UserAuthCoordinatorEvent event{};
    check(user_auth_coordinator_pump(&coordinator, &event).ok() && event.kind == UserAuthCoordinatorEventKind::captcha_required &&
        runtime->retained_request_bytes == exact.bytes &&
        bytes_equal(secret(runtime, kScratchOffset), exact.data, exact.bytes) && !runtime->token_bytes,
        "recovery coordinator: actual consumer retains exact recovery request and challenge without caller identifier");
    const auto recovery_captcha = user_auth_coordinator_captcha_snapshot(&coordinator);
    check(recovery_captcha.active && recovery_captcha.provider == CaptchaProvider::hcaptcha && !recovery_captcha.invisible &&
        recovery_captcha.rqtoken_bytes == 6 && recovery_captcha.session_id_bytes == 7,
        "recovery coordinator: non-QR recovery challenge projects its retained provider with absent invisible hint defaulted false");
    constexpr auto exact_headers = utf8_literal("X-Captcha-Key: synthetic-provider-solution\r\nX-Captcha-Rqtoken: opaque\r\nX-Captcha-Session-Id: session\r\n");
    check(user_auth_coordinator_submit_captcha(&coordinator, &solution).ok() && fixture.operation == UserAuthOperation::recovery &&
        runtime->active_request_id != first_request &&
        fixture.request.bytes == exact.bytes && bytes_equal(fixture.request.data, exact.data, exact.bytes) &&
        fixture.headers.bytes == exact_headers.bytes && bytes_equal(fixture.headers.data, exact_headers.data, exact_headers.bytes) &&
        !runtime->captcha_rqtoken_bytes && !runtime->captcha_session_bytes,
        "recovery coordinator: solved CAPTCHA replays exact operation body with new generation and copied retry headers");
    const auto retry_request = runtime->active_request_id;
    check(body(utf8_literal("{}")), "recovery coordinator: stale body prepares");
    response(200, first_request);
    check(user_auth_coordinator_pump(&coordinator, &event).ok() && event.kind == UserAuthCoordinatorEventKind::none &&
        runtime->active_request_id == retry_request && runtime->retained_request_bytes == exact.bytes,
        "recovery coordinator: stale old completion cannot erase newer replay or adopt a result");
    check(body(utf8_literal("{\"method\":\"unverified\"}")), "recovery coordinator: sent body prepares");
    response(200, retry_request, GetTickCount64() + 60000);
    check(user_auth_coordinator_pump(&coordinator, &event).ok() && event.kind == UserAuthCoordinatorEventKind::recovery_sent &&
        coordinator.state.phase == UserAuthCoordinatorPhase::recovery_sent && erased(*runtime) &&
        !event.retry_at_ms && !coordinator.state.retry_at_ms,
        "recovery coordinator: neutral sent result erases secrets without turning success Retry-After into a cooldown");
    AccountProfile profile{};
    check(!user_auth_coordinator_take_profile(&coordinator, 1, &profile, 1).ok() && !profile.credential.data,
        "recovery coordinator: sent request cannot produce or promote a profile credential");
    check(user_auth_coordinator_stop(&coordinator, 1).phase == UserAuthCoordinatorPhase::stopped, "recovery coordinator: sent owner drains");
    const u16 statuses[]{400, 429, 200, 429, 429};
    const Utf8View bodies[]{utf8_literal("{\"code\":70007}"), utf8_literal("{}"), utf8_literal("{\"token\":\"never-adopt\"}"),
        utf8_literal(""), utf8_literal("{")};
    for (u32 i = 0; i < 5; ++i) {
        secure_buffer_assign(&identifier, {reinterpret_cast<const u8*>(login.data), login.bytes});
        check(user_auth_coordinator_start(&coordinator).ok() && user_auth_coordinator_submit_recovery(&coordinator, &identifier).ok() &&
            body(bodies[i]), "recovery coordinator: isolated terminal request prepares");
        runtime = runtime_of(&coordinator);
        const u64 due = i == 0 ? GetTickCount64() + 60000 : i == 1 ? 21'600'000 : 0;
        response(statuses[i], runtime->active_request_id, due);
        const auto result = user_auth_coordinator_pump(&coordinator, &event);
        check((i == 0 ? runtime->phone_context_active && runtime->continuation_base_bytes &&
                       !runtime->token_bytes && !runtime->ticket_bytes : erased(*runtime)) && !profile.credential.data &&
            (i == 0 ? event.kind == UserAuthCoordinatorEventKind::recovery_phone_required &&
                       !event.retry_at_ms && !result.retry_at_ms && !runtime->continuation_retry_at_ms &&
                       user_auth_coordinator_submit_phone_resend(&coordinator).ok() :
             i == 1 || i >= 3 ? event.retry_at_ms == due && result.retry_at_ms == due &&
                                result.phase == UserAuthCoordinatorPhase::recovery_rate_limited :
                      event.kind == UserAuthCoordinatorEventKind::protocol_error),
            "recovery coordinator: only 429 publishes a cooldown while phone continuation stays manually editable");
        user_auth_coordinator_stop(&coordinator, 1);
    }
    for (u32 i = 0; i < 2; ++i) {
        secure_buffer_assign(&identifier, {reinterpret_cast<const u8*>(login.data), login.bytes});
        check(user_auth_coordinator_start(&coordinator).ok() && user_auth_coordinator_submit_recovery(&coordinator, &identifier).ok(),
            "recovery coordinator: fatal worker fixture admits request");
        runtime = runtime_of(&coordinator);
        if (i) {
            body(utf8_literal("{\"captcha_key\":[\"required\"],\"captcha_rqtoken\":\"private-replay\"}"));
            response(400, runtime->active_request_id);
            check(user_auth_coordinator_pump(&coordinator, &event).ok() && runtime->retained_request_bytes &&
                runtime->captcha_rqtoken_bytes && !runtime->active_request_id,
                "recovery coordinator: awaiting CAPTCHA owns exact request and challenge without active ID");
        }
        check(user_auth_coordinator_notification_handle(&coordinator) == reinterpret_cast<HANDLE>(1),
            "recovery coordinator: live nonnull notification boundary is admitted before fatal worker pump");
        fixture.phase = RestClientPhase::stopping; fixture.error = RestClientError::worker;
        check(!user_auth_coordinator_pump(&coordinator, &event).ok() &&
            event.kind == UserAuthCoordinatorEventKind::transport_error && erased(*runtime) &&
            !runtime->active_request_id && !user_auth_coordinator_notification_handle(&coordinator) &&
            runtime->flow.phase == UserAuthPhase::idle,
            "recovery coordinator: real stopping worker-error state erases pending or CAPTCHA ownership and suppresses terminal wake");
        user_auth_coordinator_pump(&coordinator, &event);
        check(event.kind == UserAuthCoordinatorEventKind::none &&
            !user_auth_coordinator_notification_handle(&coordinator) &&
            !user_auth_coordinator_submit_captcha(&coordinator, &solution).ok() && !profile.credential.data,
            "recovery coordinator: fatal worker result emits once and cannot replay or adopt a profile");
        fixture.joined_error = true;
        check(user_auth_coordinator_stop(&coordinator, 1).phase == UserAuthCoordinatorPhase::stopped && !coordinator.runtime &&
            !coordinator.transport.runtime && !coordinator.transport.worker.thread,
            "recovery coordinator: joined-error stop releases owner when both transport storage and thread are absent");
        fixture.joined_error = false;
    }
    const Utf8View login_results[]{
        utf8_literal("{\"captcha_key\":[\"required\"],\"captcha_service\":\"hcaptcha\",\"should_serve_invisible\":true,\"captcha_rqtoken\":\"private-login-replay\"}"),
        utf8_literal("{\"mfa\":true,\"totp\":true,\"ticket\":\"private-mfa-ticket\"}"),
        utf8_literal("{\"token\":\"synthetic-session-token\"}")};
    for (u32 i = 0; i < 3; ++i) {
        secure_buffer_assign(&identifier, {reinterpret_cast<const u8*>(login.data), login.bytes});
        check(user_auth_coordinator_start(&coordinator).ok() &&
            user_auth_coordinator_submit_password(&coordinator, {&identifier, &solution, nullptr, false}).ok() && body(login_results[i]),
            "auth coordinator: actual password request prepares waiting or authenticated ownership");
        runtime = runtime_of(&coordinator);
        const auto ordinary_request = runtime->active_request_id;
        response(i ? 200 : 400, ordinary_request);
        check(user_auth_coordinator_pump(&coordinator, &event).ok() && !runtime->active_request_id &&
            (i == 0 ? runtime->flow.phase == UserAuthPhase::captcha_required && runtime->retained_request_bytes && runtime->captcha_rqtoken_bytes :
             i == 1 ? runtime->flow.phase == UserAuthPhase::mfa_required && runtime->ticket_bytes :
                      runtime->flow.phase == UserAuthPhase::authenticated && runtime->token_bytes),
            "auth coordinator: actual consumer owns ordinary CAPTCHA replay MFA ticket or authenticated credential at zero active ID");
        const auto captcha = user_auth_coordinator_captcha_snapshot(&coordinator);
        check(i == 0 ? captcha.active && captcha.provider == CaptchaProvider::hcaptcha && captcha.invisible && captcha.rqtoken_bytes :
            !captcha.active && captcha.provider == CaptchaProvider::unknown && !captcha.invisible,
            "auth coordinator: only actual ordinary CAPTCHA wait projects its provider and invisible hint");
        check(user_auth_coordinator_notification_handle(&coordinator) == reinterpret_cast<HANDLE>(1),
            "auth coordinator: ordinary waiting notification is admitted before fatal worker status");
        fixture.phase = RestClientPhase::stopping; fixture.error = RestClientError::worker;
        const auto fatal = user_auth_coordinator_pump(&coordinator, &event);
        if (i < 2) {
            check(!fatal.ok() && event.kind == UserAuthCoordinatorEventKind::transport_error && erased(*runtime) &&
                runtime->flow.phase == UserAuthPhase::idle && !user_auth_coordinator_notification_handle(&coordinator),
                "auth coordinator: ordinary zero-ID MFA and CAPTCHA fatal worker clears protected ownership and terminal wake");
            const auto cleared_captcha = user_auth_coordinator_captcha_snapshot(&coordinator);
            check(!cleared_captcha.active && !cleared_captcha.invisible && !runtime->captcha_invisible,
                "auth coordinator: fatal cancellation clears the retained invisible hint and public challenge metadata");
            user_auth_coordinator_pump(&coordinator, &event);
            check(event.kind == UserAuthCoordinatorEventKind::none && erased(*runtime),
                "auth coordinator: ordinary waiting fatal event is emitted only once");
            const auto terminal_metadata = coordinator.state;
            body(utf8_literal("{\"token\":\"never-adopt-late\"}")); response(200, ordinary_request, 12345);
            user_auth_coordinator_pump(&coordinator, &event);
            check(event.kind == UserAuthCoordinatorEventKind::none && erased(*runtime) &&
                same_metadata(coordinator.state, terminal_metadata),
                "auth coordinator: late ordinary response after fatal cancellation is ignored before metadata or secret mutation");
        } else {
            check(fatal.ok() && event.kind == UserAuthCoordinatorEventKind::none && runtime->token_bytes &&
                runtime->flow.phase == UserAuthPhase::authenticated,
                "auth coordinator: already-authenticated credential is preserved across later worker failure");
            fixture.joined_error = true;
            constexpr auto session_token = utf8_literal("synthetic-session-token");
            check(user_auth_coordinator_take_profile(&coordinator, 1, &profile, 1).ok() && profile.credential.bytes == session_token.bytes &&
                bytes_equal(profile.credential.data, session_token.data, session_token.bytes) && !runtime->token_bytes &&
                !user_auth_coordinator_notification_handle(&coordinator),
                "auth coordinator: joined worker error still permits authenticated credential handoff without waiting-secret loss");
            account_profile_release(&profile);
            fixture.joined_error = false;
        }
        check(user_auth_coordinator_stop(&coordinator, 1).phase == UserAuthCoordinatorPhase::stopped,
            "auth coordinator: ordinary waiting or promoted owner releases after drain");
    }
    secure_buffer_assign(&identifier, {reinterpret_cast<const u8*>(login.data), login.bytes});
    check(user_auth_coordinator_start(&coordinator).ok() &&
        user_auth_coordinator_submit_password(&coordinator, {&identifier, &solution, nullptr, false}).ok(),
        "auth coordinator: ordinary replay fixture admits password request");
    runtime = runtime_of(&coordinator);
    const auto old_password_request = runtime->active_request_id;
    body(login_results[0]); response(400, old_password_request);
    check(user_auth_coordinator_pump(&coordinator, &event).ok() &&
        user_auth_coordinator_submit_captcha(&coordinator, &solution).ok(),
        "auth coordinator: ordinary CAPTCHA response admits new exact replay");
    check(!user_auth_coordinator_captcha_snapshot(&coordinator).active && !runtime->captcha_invisible,
        "auth coordinator: submitted ordinary CAPTCHA clears its hint while preserving exact replay ownership");
    const auto replay_request = runtime->active_request_id;
    const auto replay_metadata = coordinator.state;
    const auto replay_bytes = runtime->retained_request_bytes;
    body(utf8_literal("{\"token\":\"never-adopt-old\"}")); response(200, old_password_request, 12345);
    check(user_auth_coordinator_pump(&coordinator, &event).ok() && event.kind == UserAuthCoordinatorEventKind::none &&
        replay_request != old_password_request && runtime->active_request_id == replay_request &&
        runtime->retained_request_bytes == replay_bytes && fixture.request.bytes == replay_bytes &&
        bytes_equal(secret(runtime, kScratchOffset), fixture.request.data, replay_bytes) &&
        same_metadata(coordinator.state, replay_metadata) && !runtime->token_bytes,
        "auth coordinator: stale ordinary response cannot mutate metadata erase newer replay or adopt old credential");
    body(login_results[2]); response(200, replay_request);
    check(user_auth_coordinator_pump(&coordinator, &event).ok() && event.kind == UserAuthCoordinatorEventKind::authenticated,
        "auth coordinator: current ordinary replay completion remains admissible");
    user_auth_coordinator_stop(&coordinator, 1);

    // A newly requested challenge replaces the previous provider and hint;
    // an older completion at zero active ID cannot replace that new snapshot.
    check(user_auth_coordinator_start(&coordinator).ok() &&
        !user_auth_coordinator_captcha_snapshot(&coordinator).active &&
        user_auth_coordinator_submit_password(&coordinator, {&identifier, &solution, nullptr, false}).ok(),
        "auth coordinator: challenge replacement starts with no projected metadata");
    runtime = runtime_of(&coordinator);
    const auto replaced_request = runtime->active_request_id;
    body(login_results[0]); response(400, replaced_request);
    check(user_auth_coordinator_pump(&coordinator, &event).ok() &&
        user_auth_coordinator_submit_captcha(&coordinator, &solution).ok(),
        "auth coordinator: replacement journey submits the original challenge replay");
    body(utf8_literal(R"({"captcha_key":["required"],"captcha_service":"future-provider","captcha_sitekey":"replacement","should_serve_invisible":true})"));
    response(400, runtime->active_request_id);
    check(user_auth_coordinator_pump(&coordinator, &event).ok(),
        "auth coordinator: current replay requests a replacement provider");
    const auto replacement = user_auth_coordinator_captcha_snapshot(&coordinator);
    check(replacement.active && replacement.provider == CaptchaProvider::unknown && replacement.invisible &&
        replacement.service_bytes == 15 && replacement.sitekey_bytes == 11 && !replacement.rqtoken_bytes,
        "auth coordinator: unknown replacement remains an active challenge without stale provider or replay lengths");
    body(login_results[2]); response(200, replaced_request);
    check(user_auth_coordinator_pump(&coordinator, &event).ok() && event.kind == UserAuthCoordinatorEventKind::none &&
        user_auth_coordinator_captcha_snapshot(&coordinator).active &&
        user_auth_coordinator_captcha_snapshot(&coordinator).provider == CaptchaProvider::unknown && !runtime->token_bytes,
        "auth coordinator: stale completion cannot replace current unknown-provider challenge or authenticate");
    check(user_auth_coordinator_submit_captcha(&coordinator, &solution).ok(),
        "auth coordinator: unknown provider metadata does not alter existing replay admission");
    body(utf8_literal("{}")); response(400, runtime->active_request_id);
    check(user_auth_coordinator_pump(&coordinator, &event).ok() && event.kind == UserAuthCoordinatorEventKind::rejected &&
        !user_auth_coordinator_captcha_snapshot(&coordinator).active && !runtime->captcha_invisible && !runtime->captcha_service_bytes,
        "auth coordinator: ordinary rejection clears replacement challenge and invisible hint");
    user_auth_coordinator_stop(&coordinator, 1);
    check(!user_auth_coordinator_captcha_snapshot(&coordinator).active,
        "auth coordinator: stopped owner has no CAPTCHA projection");

    check(user_auth_coordinator_start(&coordinator).ok() &&
        user_auth_coordinator_submit_password(&coordinator, {&identifier, &solution, nullptr, false}).ok(),
        "auth coordinator: SMS generation fixture admits password request");
    runtime = runtime_of(&coordinator);
    const auto sms_password_request = runtime->active_request_id;
    body(utf8_literal("{\"mfa\":true,\"sms\":true,\"ticket\":\"private-sms-ticket\"}")); response(200, sms_password_request);
    check(user_auth_coordinator_pump(&coordinator, &event).ok(), "auth coordinator: actual MFA SMS capability consumed");
    check(user_auth_coordinator_submit_sms_send(&coordinator).ok() && runtime->ticket_bytes,
        "auth coordinator: SMS send admits a fresh request ID and keeps the MFA ticket");
    const auto sms_request = runtime->active_request_id;
    const auto sms_metadata = coordinator.state;
    body(login_results[2]); response(200, sms_password_request);
    check(user_auth_coordinator_pump(&coordinator, &event).ok() && event.kind == UserAuthCoordinatorEventKind::none &&
        runtime->active_request_id == sms_request && runtime->ticket_bytes &&
        same_metadata(coordinator.state, sms_metadata),
        "auth coordinator: same-generation SMS ignores older password response by request ID before decode");
    body(utf8_literal("{}")); response(200, sms_request);
    check(user_auth_coordinator_pump(&coordinator, &event).ok() && event.kind == UserAuthCoordinatorEventKind::sms_code_sent &&
        runtime->flow.phase == UserAuthPhase::mfa_required &&
        !runtime->active_request_id && runtime->ticket_bytes,
        "auth coordinator: universal admission guard preserves valid same-generation SMS completion and retained MFA ticket");
    const auto sms_completed_metadata = coordinator.state;
    body(utf8_literal("{}")); response(200, sms_request, 12345);
    check(user_auth_coordinator_pump(&coordinator, &event).ok() && event.kind == UserAuthCoordinatorEventKind::none && runtime->ticket_bytes &&
        same_metadata(coordinator.state, sms_completed_metadata),
        "auth coordinator: duplicate SMS completion at zero active ID is ignored without metadata change");
    user_auth_coordinator_stop(&coordinator, 1);

    secure_buffer_assign(&identifier, {reinterpret_cast<const u8*>(login.data), login.bytes});
    check(user_auth_coordinator_start(&coordinator).ok() && user_auth_coordinator_submit_recovery(&coordinator, &identifier).ok(),
        "recovery coordinator: cancellation fixture submits");
    runtime = runtime_of(&coordinator); const auto cancelled_request = runtime->active_request_id;
    body(login_results[0]); response(400, cancelled_request);
    check(user_auth_coordinator_pump(&coordinator, &event).ok() &&
        user_auth_coordinator_captcha_snapshot(&coordinator).active && runtime->captcha_invisible,
        "recovery coordinator: cancellation fixture owns a server challenge and invisible hint");
    fixture.fail_stop = true;
    check(user_auth_coordinator_stop(&coordinator, 1).error == UserAuthCoordinatorError::stop &&
        coordinator.runtime == runtime && erased(*runtime) && !runtime->active_request_id && !runtime->captcha_invisible &&
        !user_auth_coordinator_captcha_snapshot(&coordinator).active,
        "recovery coordinator: failed stop quarantines owner after invalidating admission and erasing retained bytes");
    body(utf8_literal("{}")); response(200, cancelled_request);
    user_auth_coordinator_pump(&coordinator, &event);
    check(event.kind == UserAuthCoordinatorEventKind::none && erased(*runtime) &&
        runtime->flow.phase == UserAuthPhase::idle, "recovery coordinator: late canceled sent event is ignored even if consumer is called");
    fixture.fail_stop = false;
    check(user_auth_coordinator_stop(&coordinator, 1).phase == UserAuthCoordinatorPhase::stopped && !coordinator.runtime,
        "recovery coordinator: explicit retry releases quarantined owner");
    secure_buffer_release(&identifier); secure_buffer_release(&solution);
    secure_buffer_release(&fixture.request); secure_buffer_release(&fixture.response); secure_buffer_release(&fixture.headers);
}
} // namespace maicord::user_auth_coordinator_test::recovery

namespace maicord::user_auth_coordinator_test::reset {
constexpr auto initial = utf8_literal(R"({"token":"reset-link","password":"new-password","source":"/reset"})");
constexpr auto mfa = utf8_literal(R"({"mfa":true,"totp":true,"sms":true,"backup":true,"webauthn":"challenge","ticket":"mfa-ticket"})");
constexpr auto challenge = utf8_literal(R"({"captcha_key":["required"],"captcha_service":"hcaptcha","captcha_sitekey":"site","captcha_rqtoken":"rq-token","captcha_session_id":"session"})");
constexpr auto assertion = utf8_literal(R"({"id":"AQID","rawId":"AQID","response":{"authenticatorData":"AQID","clientDataJSON":"AQID","signature":"AQID","userHandle":null},"type":"public-key","clientExtensionResults":{},"authenticatorAttachment":null})");
bool assign(SecureBuffer* output, Utf8View value) noexcept {
    return secure_buffer_assign(output, {reinterpret_cast<const u8*>(value.data), value.bytes}).ok();
}
bool exact(Utf8View value) noexcept {
    return fixture.request.bytes == value.bytes && bytes_equal(fixture.request.data, value.data, value.bytes);
}
bool base_intact(const UserAuthCoordinatorRuntime& runtime) noexcept {
    if (runtime.continuation_base_bytes != initial.bytes || !bytes_equal(runtime.secrets.data, initial.data, initial.bytes)) return false;
    for (u32 i = initial.bytes; i < runtime.request_capacity; ++i) if (runtime.secrets.data[i]) return false;
    return runtime.ticket_bytes == 10 && bytes_equal(secret(&runtime, kTicketOffset), "mfa-ticket", 10);
}
void deliver(UserAuthCoordinator* coordinator, UserAuthCoordinatorEvent* event, u16 status, Utf8View value,
    u64 request_id = 0, u64 retry_at = 0, RestClientError error = RestClientError::none) noexcept {
    check(body(value), "reset coordinator: response stored only in secure mock memory");
    response(status, request_id ? request_id : fixture.request_id, retry_at, error);
    user_auth_coordinator_pump(coordinator, event);
}
bool start_fixture(UserAuthCoordinator* coordinator) noexcept {
    const auto result = user_auth_coordinator_start_reset(coordinator);
    const auto* runtime = runtime_of(coordinator);
    if (result.ok() && runtime && runtime->secrets.data) return true;
    check(false, "reset coordinator: actual reset owner starts");
    test_write_metric("start_error=", static_cast<u32>(result.error));
    test_write_metric("native_error=", result.native_error);
    test_write_metric("phase=", static_cast<u32>(result.phase));
    test_write_metric("caller_and_fixture_locked_bytes=",
                      fixture.request.capacity + fixture.response.capacity + fixture.headers.capacity + 32 * 1024);
    return false;
}
void run() noexcept {
    if (!fixture_ready(kUserAuthResetCoordinatorRequestBytes, 32 * 1024, 12 * 1024)) return;
    SecureBuffer token{}, password{}, code{}, solution{};
    const bool callers_initialized = secure_buffer_initialize(&token, 4096).ok() && secure_buffer_initialize(&password, 4096).ok() &&
        secure_buffer_initialize(&code, 20 * 1024).ok() && secure_buffer_initialize(&solution, 4096).ok();
    check(callers_initialized, "reset coordinator: caller secure buffers initialize");
    if (!callers_initialized) return;
    assign(&token, utf8_literal("reset-link")); assign(&password, utf8_literal("new-password"));
    assign(&solution, utf8_literal("provider-solution"));
    UserAuthCoordinator coordinator{}; UserAuthCoordinatorEvent event{}; AccountProfile profile{};
    constexpr UserAuthMfaType methods[]{UserAuthMfaType::totp, UserAuthMfaType::backup, UserAuthMfaType::sms, UserAuthMfaType::webauthn};
    constexpr Utf8View codes[]{utf8_literal("123456"), utf8_literal("ab-cd-efgh"), utf8_literal("654321"), assertion};
    constexpr Utf8View expected[]{
        utf8_literal(R"({"token":"reset-link","password":"new-password","source":"/reset","code":"123456","ticket":"mfa-ticket","method":"totp"})"),
        utf8_literal(R"({"token":"reset-link","password":"new-password","source":"/reset","code":"abcdefgh","ticket":"mfa-ticket","method":"backup"})"),
        utf8_literal(R"({"token":"reset-link","password":"new-password","source":"/reset","code":"654321","ticket":"mfa-ticket","method":"sms"})"),
        utf8_literal(R"({"token":"reset-link","password":"new-password","source":"/reset","code":"{\"id\":\"AQID\",\"rawId\":\"AQID\",\"response\":{\"authenticatorData\":\"AQID\",\"clientDataJSON\":\"AQID\",\"signature\":\"AQID\",\"userHandle\":null},\"type\":\"public-key\",\"clientExtensionResults\":{},\"authenticatorAttachment\":null}","ticket":"mfa-ticket","method":"webauthn"})")};
    for (u32 method = 0; method < 4; ++method) {
        if (!start_fixture(&coordinator)) return;
        auto* runtime = runtime_of(&coordinator);
        check(runtime && fixture.request_capacity == 72 * 1024,
            "reset coordinator: scoped 72 KiB transport body");
        check(user_auth_coordinator_submit_reset(&coordinator, &token, &password).ok() && exact(initial) &&
            fixture.operation == UserAuthOperation::reset_password, "reset coordinator: initial exact wire body synchronously copied");
        const auto old_request = fixture.request_id;
        deliver(&coordinator, &event, 200, mfa);
        check(event.kind == UserAuthCoordinatorEventKind::mfa_required && base_intact(*runtime) && !runtime->token_bytes,
            "reset coordinator: MFA retains base and challenge without authenticating");
        check(!user_auth_coordinator_take_profile(&coordinator, 1, &profile, 1).ok() && !profile.credential.data,
            "reset coordinator: initial MFA cannot promote a profile");
        assign(&code, codes[method]);
        check(user_auth_coordinator_submit_mfa(&coordinator, {&code, nullptr, methods[method]}).ok() && exact(expected[method]) &&
            fixture.operation == UserAuthOperation::reset_mfa && coordinator.state.phase == UserAuthCoordinatorPhase::reset_mfa_pending,
            "reset coordinator: all four methods append exact reset suffix and use reset endpoint");
        const auto admitted = fixture.request_id;
        const auto prior = coordinator.state;
        deliver(&coordinator, &event, 200, utf8_literal(R"({"token":"stale-token"})"), old_request);
        check(event.kind == UserAuthCoordinatorEventKind::none && same_metadata(prior, coordinator.state) &&
            !runtime->token_bytes, "reset coordinator: stale request cannot decode or change secrets");
        deliver(&coordinator, &event, 400, utf8_literal(R"({"code":60008,"ticket":"untrusted-new-ticket"})"));
        check(event.kind == UserAuthCoordinatorEventKind::rejected && coordinator.state.phase == UserAuthCoordinatorPhase::mfa_required &&
            base_intact(*runtime),
            "reset coordinator: invalid code erases suffix and preserves original base ticket capabilities and challenge");
        const auto after_rejection = coordinator.state;
        deliver(&coordinator, &event, 200, utf8_literal(R"({"token":"duplicate-token"})"), admitted);
        check(event.kind == UserAuthCoordinatorEventKind::none && same_metadata(after_rejection, coordinator.state) && base_intact(*runtime),
            "reset coordinator: duplicate completion cannot authenticate or erase context");
        check(user_auth_coordinator_submit_mfa(&coordinator, {&code, nullptr, methods[method]}).ok() && exact(expected[method]),
            "reset coordinator: explicit retry retains exact original password and token");
        deliver(&coordinator, &event, 200, utf8_literal(R"({"token":"session-token"})"));
        check(event.kind == UserAuthCoordinatorEventKind::authenticated,
            "reset coordinator: final authenticated response erases reset context");
        bool wiped = true;
        for (u32 i = 0; i < runtime->request_capacity; ++i) wiped = !runtime->secrets.data[i] && wiped;
        check(wiped, "reset coordinator: initial and transient secret bytes wiped");
        check(user_auth_coordinator_take_profile(&coordinator, 1, &profile, 1).ok() && profile.credential.bytes == 13 &&
            bytes_equal(profile.credential.data, "session-token", 13), "reset coordinator: only final session enters protected profile handoff");
        secure_buffer_release(&profile.credential); profile = {};
        user_auth_coordinator_stop(&coordinator, 1);
    }
    const Utf8View stage_challenges[]{
        utf8_literal(R"({"captcha_key":["required"],"captcha_service":"hcaptcha","captcha_sitekey":"site","captcha_rqtoken":"rq-token","captcha_session_id":"session","should_serve_invisible":true})"),
        utf8_literal(R"({"captcha_key":["required"],"captcha_service":"ReCAPTCHA_ENTERPRISE","captcha_sitekey":"site","captcha_rqtoken":"rq-token","captcha_session_id":"session"})"),
        utf8_literal(R"({"captcha_key":["required"],"captcha_service":"turnstile","captcha_sitekey":"site","captcha_rqtoken":"rq-token","captcha_session_id":"session","should_serve_invisible":false})")};
    const CaptchaProvider stage_providers[]{CaptchaProvider::hcaptcha, CaptchaProvider::recaptcha_enterprise, CaptchaProvider::turnstile};
    for (u32 stage = 0; stage < 3; ++stage) {
        if (!start_fixture(&coordinator)) return; user_auth_coordinator_submit_reset(&coordinator, &token, &password);
        auto* runtime = runtime_of(&coordinator);
        if (stage) deliver(&coordinator, &event, 200, mfa);
        if (stage == 1) { assign(&code, codes[0]); user_auth_coordinator_submit_mfa(&coordinator, {&code, nullptr, methods[0]}); }
        if (stage == 2) check(user_auth_coordinator_submit_sms_send(&coordinator).ok() &&
            exact(utf8_literal(R"({"ticket":"mfa-ticket"})")), "reset coordinator: SMS writes a protected tail while preserving reset base");
        const auto old_request = fixture.request_id;
        const auto operation = fixture.operation;
        const auto expected_body = stage == 0 ? initial : stage == 1 ? expected[0] : utf8_literal(R"({"ticket":"mfa-ticket"})");
        deliver(&coordinator, &event, 400, stage_challenges[stage]);
        check(event.kind == UserAuthCoordinatorEventKind::captcha_required,
            "reset coordinator: challenged body retained for initial final and SMS operations");
        const auto captcha = user_auth_coordinator_captcha_snapshot(&coordinator);
        check(captcha.active && captcha.provider == stage_providers[stage] && captcha.invisible == (stage == 0) &&
            captcha.sitekey_bytes == 4 && captcha.rqtoken_bytes == 8 && captcha.session_id_bytes == 7,
            "reset coordinator: initial final and SMS challenges project actual provider optional hint and retained lengths");
        check(user_auth_coordinator_submit_captcha(&coordinator, &solution).ok() && fixture.operation == operation &&
            fixture.request_id != old_request && exact(expected_body) && fixture.headers.bytes != 0,
            "reset coordinator: CAPTCHA synchronously replays exact body operation and protected headers");
        check(!user_auth_coordinator_captcha_snapshot(&coordinator).active,
            "reset coordinator: admitted replay clears invisible hint and CAPTCHA projection without losing reset context");
        if (stage == 2) {
            deliver(&coordinator, &event, 200, utf8_literal("{}"));
            check(event.kind == UserAuthCoordinatorEventKind::sms_code_sent && base_intact(*runtime) && !runtime->token_bytes,
                "reset coordinator: solved SMS returns to editing and cannot promote session");
            user_auth_coordinator_submit_sms_send(&coordinator);
            deliver(&coordinator, &event, 200, utf8_literal(R"({"token":"not-a-session"})"));
            check(event.kind == UserAuthCoordinatorEventKind::protocol_error && erased(*runtime),
                "reset coordinator: auth-shaped SMS success wipes context without promotion");
        } else {
            deliver(&coordinator, &event, 200, stage == 0 ? mfa : utf8_literal(R"({"token":"session-token"})"));
            check(event.kind == (stage == 0 ? UserAuthCoordinatorEventKind::mfa_required : UserAuthCoordinatorEventKind::authenticated),
                "reset coordinator: challenged initial or final request returns to correct stage");
        }
        check(!user_auth_coordinator_captcha_snapshot(&coordinator).active,
            "reset coordinator: MFA editing authenticated or failed completion cannot project a prior challenge");
        user_auth_coordinator_stop(&coordinator, 1);
    }
    // Exercise the real 72 KiB request admission with every maximum expanded
    // secret, while the ordinary transport profile remains 32 KiB.
    if (!start_fixture(&coordinator)) return;
    secure_clear_bytes(token.data, token.capacity); token.bytes = kLoginResetMaximumTokenBytes;
    secure_clear_bytes(password.data, password.capacity); password.bytes = kUserAuthMaximumPasswordBytes;
    check(user_auth_coordinator_submit_reset(&coordinator, &token, &password).ok(),
        "reset coordinator: maximum expanded initial token and password fit protected request arena");
    assign(&fixture.response, utf8_literal(R"({"mfa":true,"totp":true,"sms":true,"backup":true,"webauthn":"challenge","ticket":")"));
    for (u32 i = 0; i < kUserAuthMaximumTicketBytes; ++i) {
        copy_bytes(fixture.response.data + fixture.response.bytes, "\\u0000", 6); fixture.response.bytes += 6;
    }
    copy_bytes(fixture.response.data + fixture.response.bytes, "\"}", 2); fixture.response.bytes += 2;
    response(200, fixture.request_id); user_auth_coordinator_pump(&coordinator, &event);
    constexpr auto assertion_head = utf8_literal(R"({"id":"AQID","rawId":"AQID","response":{"authenticatorData":"AQID","clientDataJSON":"AQID","signature":")");
    constexpr auto assertion_tail = utf8_literal(R"(","userHandle":null},"type":"public-key","clientExtensionResults":{},"authenticatorAttachment":null})");
    assign(&code, assertion_head);
    u32 binary_bytes = kUserAuthMaximumWebauthnCredentialBytes - assertion_head.bytes - assertion_tail.bytes;
    if ((binary_bytes & 3u) == 1) --binary_bytes;
    for (u32 i = 0; i < binary_bytes; ++i) code.data[code.bytes++] = 'A';
    copy_bytes(code.data + code.bytes, assertion_tail.data, assertion_tail.bytes); code.bytes += assertion_tail.bytes;
    check(user_auth_coordinator_submit_mfa(&coordinator, {&code, nullptr, UserAuthMfaType::webauthn}).ok() &&
        fixture.request.bytes > 32 * 1024 && fixture.request.bytes <= 72 * 1024 &&
        fixture.operation == UserAuthOperation::reset_mfa,
        "reset coordinator: actual maximum native assertion expanded context fits scoped 72 KiB synchronous transport");
    code.bytes = kUserAuthMaximumWebauthnCredentialBytes + 1;
    check(!user_auth_coordinator_submit_mfa(&coordinator, {&code, nullptr, UserAuthMfaType::webauthn}).ok(),
        "reset coordinator: oversized assertion is rejected");
    user_auth_coordinator_stop(&coordinator, 1);
    assign(&token, utf8_literal("reset-link")); assign(&password, utf8_literal("new-password"));
    if (!start_fixture(&coordinator)) return; user_auth_coordinator_submit_reset(&coordinator, &token, &password);
    auto* runtime = runtime_of(&coordinator);
    const auto prefix = runtime->continuation_token_bytes;
    deliver(&coordinator, &event, 400, utf8_literal(R"({"code":50035})"));
    check(coordinator.state.phase == UserAuthCoordinatorPhase::reset_rejected,
        "reset coordinator: explicit rejection retains only encoded token prefix");
    bool rejected_wiped = true;
    for (u32 i = prefix; i < runtime->secrets.capacity; ++i) rejected_wiped = !runtime->secrets.data[i] && rejected_wiped;
    check(rejected_wiped, "reset coordinator: rejected password and challenges erased");
    secure_clear_bytes(password.data, password.capacity); password.bytes = kUserAuthMaximumPasswordBytes + 1;
    check(!user_auth_coordinator_submit_reset(&coordinator, nullptr, &password).ok(),
        "reset coordinator: oversized retry rejected atomically before usable prefix changes");
    assign(&password, utf8_literal("new-password")); fixture.fail_submit = true;
    check(!user_auth_coordinator_submit_reset(&coordinator, nullptr, &password).ok(),
        "reset coordinator: failed synchronous admission restores prefix-only retry");
    fixture.fail_submit = false;
    check(user_auth_coordinator_submit_reset(&coordinator, nullptr, &password).ok() && exact(initial),
        "reset coordinator: explicit password retry needs no second token bank");
    deliver(&coordinator, &event, 429, utf8_literal("{"), 0, GetTickCount64() + 60'000);
    const auto submissions = fixture.submissions;
    check(coordinator.state.phase == UserAuthCoordinatorPhase::reset_rate_limited &&
        !user_auth_coordinator_submit_reset(&coordinator, nullptr, &password).ok() && fixture.submissions == submissions,
        "reset coordinator: authoritative 429 deadline prevents premature mutation retry even with malformed body");
    user_auth_coordinator_stop(&coordinator, 1);
    for (u32 terminal = 0; terminal < 4; ++terminal) {
        if (!start_fixture(&coordinator)) return; user_auth_coordinator_submit_reset(&coordinator, &token, &password);
        runtime = runtime_of(&coordinator);
        if (terminal == 0) deliver(&coordinator, &event, 0, utf8_literal("{}"), 0, 0, RestClientError::receive);
        else if (terminal == 1) deliver(&coordinator, &event, 200, utf8_literal("{"));
        else if (terminal == 2) deliver(&coordinator, &event, 403, utf8_literal(R"({"code":50013})"));
        else deliver(&coordinator, &event, 429, utf8_literal("{}"));
        check(erased(*runtime) && !user_auth_coordinator_submit_reset(&coordinator, &token, &password).ok(),
            "reset coordinator: ambiguous malformed terminal or deadline-free response wipes and forbids repeat");
        user_auth_coordinator_stop(&coordinator, 1);
    }
    if (!start_fixture(&coordinator)) return; user_auth_coordinator_submit_reset(&coordinator, &token, &password);
    runtime = runtime_of(&coordinator); const auto cancelled = fixture.request_id;
    deliver(&coordinator, &event, 400, challenge);
    fixture.fail_stop = true;
    check(user_auth_coordinator_stop(&coordinator, 1).phase == UserAuthCoordinatorPhase::stopping && erased(*runtime) &&
        !user_auth_coordinator_notification_handle(&coordinator),
        "reset coordinator: failed join quarantines transport after early admission invalidation and full erasure");
    deliver(&coordinator, &event, 200, utf8_literal(R"({"token":"late-token"})"), cancelled);
    check(event.kind == UserAuthCoordinatorEventKind::none && erased(*runtime) && !profile.credential.data,
        "reset coordinator: canceled CAPTCHA owner cannot adopt late completion or spin notifications");
    fixture.fail_stop = false;
    check(user_auth_coordinator_stop(&coordinator, 1).phase == UserAuthCoordinatorPhase::stopped && !coordinator.runtime,
        "reset coordinator: explicit successful teardown retry releases quarantine");
    secure_buffer_release(&token); secure_buffer_release(&password); secure_buffer_release(&code); secure_buffer_release(&solution);
    secure_buffer_release(&fixture.request); secure_buffer_release(&fixture.response); secure_buffer_release(&fixture.headers);
}
} // namespace maicord::user_auth_coordinator_test::reset

namespace maicord::user_auth_coordinator_test::phone {
bool zero_range(const u8* data, u32 count) noexcept {
    for (u32 i = 0; i < count; ++i) if (data[i]) return false;
    return true;
}
bool ready_phone(UserAuthCoordinator* coordinator, SecureBuffer* identifier) noexcept {
    constexpr auto original = utf8_literal("+1\"\\\xc3\xa9\n");
    if (!secure_buffer_assign(identifier, {reinterpret_cast<const u8*>(original.data), original.bytes}).ok() ||
        !user_auth_coordinator_start(coordinator).ok() ||
        !user_auth_coordinator_submit_recovery(coordinator, identifier).ok()) return false;
    secure_buffer_clear(identifier);
    auto* runtime = runtime_of(coordinator);
    if (!runtime || !body(utf8_literal("{\"code\":70007}"))) return false;
    response(400, runtime->active_request_id);
    UserAuthCoordinatorEvent event{};
    return user_auth_coordinator_pump(coordinator, &event).ok() &&
        event.kind == UserAuthCoordinatorEventKind::recovery_phone_required && runtime->phone_context_active &&
        runtime->continuation_base_bytes && !runtime->active_request_id && !runtime->token_bytes;
}
void run() noexcept {
    if (!fixture_ready(32768, 16384, 16384)) return;
    SecureBuffer identifier{}, code{}, solution{}, token{};
    check(secure_buffer_initialize(&identifier, 512).ok() && secure_buffer_initialize(&code, 16).ok() &&
        secure_buffer_initialize(&solution, 512).ok() && secure_buffer_initialize(&token, 4096).ok(),
        "phone coordinator: separate locked caller buffers initialize");
    constexpr auto digits = utf8_literal("001234");
    constexpr auto base = utf8_literal("{\"phone\":\"+1\\\"\\\\\xc3\xa9\\n\"}");
    constexpr auto exact = utf8_literal("{\"phone\":\"+1\\\"\\\\\xc3\xa9\\n\",\"code\":\"001234\"}");
    constexpr auto challenge = utf8_literal("{\"captcha_key\":[\"required\"],\"captcha_service\":\"recaptcha\",\"captcha_sitekey\":\"site\",\"captcha_rqtoken\":\"opaque\",\"captcha_session_id\":\"session\",\"should_serve_invisible\":true}");
    secure_buffer_assign(&code, {reinterpret_cast<const u8*>(digits.data), digits.bytes});
    constexpr auto solved = utf8_literal("synthetic-provider-solution");
    secure_buffer_assign(&solution, {reinterpret_cast<const u8*>(solved.data), solved.bytes});
    UserAuthCoordinator coordinator{}; UserAuthCoordinatorEvent event{}; AccountProfile profile{};
    check(ready_phone(&coordinator, &identifier), "phone coordinator: actual 70007 enters editable phone flow after caller identifier erased");
    auto* runtime = runtime_of(&coordinator);
    if (!runtime) return;
    check(runtime->continuation_base_bytes == base.bytes && bytes_equal(runtime->secrets.data, base.data, base.bytes) &&
        zero_range(runtime->secrets.data + base.bytes, kPhoneTokenOffset - base.bytes) &&
        zero_range(runtime->secrets.data + kPhoneTokenOffset, 4096),
        "phone coordinator: original exact encoded phone resides in existing 32 KiB request with reserved empty reset stage");
    u8 snapshot[65536]{}; copy_bytes(snapshot, runtime->secrets.data, sizeof(snapshot));
    fixture.fail_submit = true;
    check(!user_auth_coordinator_submit_phone_verify(&coordinator, &code).ok() &&
        bytes_equal(snapshot, runtime->secrets.data, sizeof(snapshot)),
        "phone coordinator: failed verify admission erases suffix and retains exact editable phone");
    fixture.fail_submit = false;
    check(user_auth_coordinator_submit_phone_verify(&coordinator, &code).ok() &&
        fixture.operation == UserAuthOperation::phone_verify && fixture.request.bytes == exact.bytes &&
        bytes_equal(fixture.request.data, exact.data, exact.bytes), "phone coordinator: exact verify body is copied synchronously");
    const auto old_request = runtime->active_request_id;
    body(challenge); response(400, old_request);
    check(user_auth_coordinator_pump(&coordinator, &event).ok() && event.kind == UserAuthCoordinatorEventKind::captcha_required,
        "phone coordinator: verify CAPTCHA retains immutable phone and exact code operation");
    const auto verify_captcha = user_auth_coordinator_captcha_snapshot(&coordinator);
    check(verify_captcha.active && verify_captcha.provider == CaptchaProvider::recaptcha && verify_captcha.invisible &&
        verify_captcha.sitekey_bytes == 4 && verify_captcha.rqtoken_bytes == 6,
        "phone coordinator: verify challenge exposes its actual provider and invisible hint without copying secrets");
    check(user_auth_coordinator_submit_captcha(&coordinator, &solution).ok() && fixture.operation == UserAuthOperation::phone_verify &&
        fixture.request.bytes == exact.bytes && bytes_equal(fixture.request.data, exact.data, exact.bytes) &&
        runtime->active_request_id != old_request && fixture.headers.bytes,
        "phone coordinator: challenge replay preserves exact verify route body with admitted new generation");
    check(!user_auth_coordinator_captcha_snapshot(&coordinator).active,
        "phone coordinator: verify replay clears old provider projection and retained hint");
    const auto admitted = runtime->active_request_id;
    copy_bytes(snapshot, runtime->secrets.data, sizeof(snapshot));
    const auto saved_metadata = coordinator.state;
    body(utf8_literal("{\"token\":\"stale-never-stage\"}")); response(200, old_request);
    check(user_auth_coordinator_pump(&coordinator, &event).ok() && event.kind == UserAuthCoordinatorEventKind::none &&
        bytes_equal(snapshot, runtime->secrets.data, sizeof(snapshot)) && same_metadata(saved_metadata, coordinator.state),
        "phone coordinator: stale request admission rejects before decoder or metadata writes");
    body(utf8_literal("{\"code\":50035}")); response(400, admitted, GetTickCount64() + 60000);
    check(user_auth_coordinator_pump(&coordinator, &event).ok() && event.kind == UserAuthCoordinatorEventKind::phone_rejected &&
        coordinator.state.phase == UserAuthCoordinatorPhase::phone_rejected && runtime->continuation_base_bytes == base.bytes &&
        !event.retry_at_ms && !coordinator.state.retry_at_ms && !runtime->continuation_retry_at_ms &&
        bytes_equal(runtime->secrets.data, base.data, base.bytes) && zero_range(runtime->secrets.data + base.bytes, 32768 - base.bytes),
        "phone coordinator: non-429 rejection restores phone without publishing a manual cooldown");
    const auto before_resend = fixture.submissions;
    check(user_auth_coordinator_submit_phone_resend(&coordinator).ok() && fixture.operation == UserAuthOperation::phone_resend &&
        coordinator.state.phase == UserAuthCoordinatorPhase::phone_resend_pending && fixture.request.bytes == base.bytes &&
        bytes_equal(fixture.request.data, base.data, base.bytes), "phone coordinator: only explicit resend submits original phone without code");
    const auto resend_request = runtime->active_request_id;
    body(utf8_literal(R"({"captcha_key":["required"],"captcha_service":"future-provider","captcha_sitekey":"resend","captcha_rqtoken":"new-opaque"})"));
    response(400, resend_request);
    user_auth_coordinator_pump(&coordinator, &event);
    const auto resend_captcha = user_auth_coordinator_captcha_snapshot(&coordinator);
    check(resend_captcha.active && resend_captcha.provider == CaptchaProvider::unknown && !resend_captcha.invisible &&
        resend_captcha.sitekey_bytes == 6 && resend_captcha.rqtoken_bytes == 10 && !resend_captcha.session_id_bytes,
        "phone coordinator: resend replaces verify metadata and missing invisible hint defaults false for unknown provider");
    check(user_auth_coordinator_submit_captcha(&coordinator, &solution).ok() && fixture.operation == UserAuthOperation::phone_resend &&
        fixture.request.bytes == base.bytes && bytes_equal(fixture.request.data, base.data, base.bytes),
        "phone coordinator: resend CAPTCHA replays resend rather than verify");
    body(utf8_literal("{}")); const u64 due = GetTickCount64() + 60000;
    response(429, runtime->active_request_id, due);
    check(user_auth_coordinator_pump(&coordinator, &event).ok() && coordinator.state.phase == UserAuthCoordinatorPhase::phone_rate_limited &&
        event.retry_at_ms == due && coordinator.state.retry_at_ms == due && runtime->continuation_retry_at_ms == due &&
        !user_auth_coordinator_submit_phone_resend(&coordinator).ok() && !user_auth_coordinator_submit_phone_verify(&coordinator, &code).ok() &&
        fixture.submissions == before_resend + 2, "phone coordinator: admitted 429 deadline gates explicit attempts without automatic resend");
    check(!user_auth_coordinator_captcha_snapshot(&coordinator).active,
        "phone coordinator: rate-limited editing cannot project the cleared resend challenge");
    runtime->continuation_retry_at_ms = GetTickCount64();
    check(user_auth_coordinator_submit_phone_resend(&coordinator).ok(), "phone coordinator: explicit resend admitted after deadline");
    secure_buffer_clear(&fixture.response); response(204, runtime->active_request_id, GetTickCount64() + 60000);
    check(user_auth_coordinator_pump(&coordinator, &event).ok() && event.kind == UserAuthCoordinatorEventKind::phone_code_sent &&
        coordinator.state.phase == UserAuthCoordinatorPhase::recovery_phone_required && !runtime->token_bytes &&
        !event.retry_at_ms && !coordinator.state.retry_at_ms && !runtime->continuation_retry_at_ms,
        "phone coordinator: successful resend ignores Retry-After and stays manually editable");
    check(user_auth_coordinator_submit_phone_verify(&coordinator, &code).ok(), "phone coordinator: retry verify admitted");
    char full_token[4108]{}; copy_bytes(full_token, "{\"token\":\"", 10);
    for (u32 i = 0; i < 4096; ++i) full_token[10 + i] = 'x';
    copy_bytes(full_token + 4106, "\"}", 2);
    // An account-slot sentinel must be erased, never replaced by phone data.
    for (u32 i = 0; i < kTokenCapacity; ++i) secret(runtime, kTokenOffset)[i] = 0xa5;
    body({full_token, sizeof(full_token)}); response(200, runtime->active_request_id);
    check(user_auth_coordinator_pump(&coordinator, &event).ok() && event.kind == UserAuthCoordinatorEventKind::phone_verified_reset &&
        coordinator.state.phase == UserAuthCoordinatorPhase::phone_token_ready && runtime->continuation_token_bytes == 4096 &&
        zero_range(runtime->secrets.data, kPhoneTokenOffset) && !runtime->continuation_base_bytes &&
        zero_range(secret(runtime, kTokenOffset), kTokenCapacity) && !runtime->token_bytes &&
        !user_auth_coordinator_take_profile(&coordinator, 1, &profile, 1).ok() && !profile.credential.data,
        "phone coordinator: full reset token wipes phone body and cannot enter account slot or profile promotion");
    copy_bytes(snapshot, runtime->secrets.data, sizeof(snapshot));
    const auto token_generation = runtime->flow.generation;
    const auto unchanged = [&]() noexcept { return runtime->flow.generation == token_generation &&
        bytes_equal(snapshot, runtime->secrets.data, sizeof(snapshot)) && runtime->continuation_token_bytes == 4096; };
    check(!user_auth_coordinator_take_phone_reset_token(&coordinator, token_generation - 1, &token).ok() && unchanged(),
        "phone coordinator: wrong-generation take preserves complete stage");
    check(user_auth_coordinator_take_phone_reset_token(&coordinator, token_generation, &token).ok() && token.bytes == 4096 &&
        token.data[4095] == 'x' && erased(*runtime) && runtime->flow.phase == UserAuthPhase::phone_token_taken &&
        coordinator.state.phase == UserAuthCoordinatorPhase::phone_token_taken && runtime->flow.generation != token_generation &&
        !user_auth_coordinator_take_phone_reset_token(&coordinator, token_generation, &token).ok(),
        "phone coordinator: one-shot transfer clears complete arena and invalidates token generation");
    secure_buffer_clear(&token);
    fixture.phase = RestClientPhase::stopping; fixture.error = RestClientError::worker;
    check(!user_auth_coordinator_pump(&coordinator, &event).ok() && event.kind == UserAuthCoordinatorEventKind::transport_error &&
        erased(*runtime), "phone coordinator: fatal worker is admitted after zero-ID one-shot taken phase");
    user_auth_coordinator_stop(&coordinator, 1);

    check(ready_phone(&coordinator, &identifier) && user_auth_coordinator_submit_phone_verify(&coordinator, &code).ok(),
        "phone coordinator: over-limit reset fixture admits verify");
    runtime = runtime_of(&coordinator);
    char oversized[4109]{}; copy_bytes(oversized, "{\"token\":\"", 10);
    for (u32 i = 0; i < 4097; ++i) oversized[10 + i] = 'y';
    copy_bytes(oversized + 4107, "\"}", 2);
    body({oversized, sizeof(oversized)}); response(200, runtime->active_request_id);
    check(!user_auth_coordinator_pump(&coordinator, &event).ok() && event.decode_error == UserAuthDecodeError::value_too_large &&
        event.kind == UserAuthCoordinatorEventKind::protocol_error && erased(*runtime),
        "phone coordinator: over-limit 4097 byte response cannot stage or promote a token");
    user_auth_coordinator_stop(&coordinator, 1);

    char largest_phone[512]; for (auto& byte : largest_phone) byte = 1;
    secure_buffer_assign(&identifier, {reinterpret_cast<const u8*>(largest_phone), sizeof(largest_phone)});
    check(user_auth_coordinator_start(&coordinator).ok() && user_auth_coordinator_submit_recovery(&coordinator, &identifier).ok(),
        "phone coordinator: worst case escaped original identifier admits");
    runtime = runtime_of(&coordinator); secure_buffer_clear(&identifier);
    body(utf8_literal("{\"code\":70007}")); response(400, runtime->active_request_id); user_auth_coordinator_pump(&coordinator, &event);
    check(user_auth_coordinator_submit_phone_verify(&coordinator, &code).ok() &&
        fixture.request.bytes == 3100 && bytes_equal(fixture.request.data, "{\"phone\":\"", 10) &&
        bytes_equal(fixture.request.data + 10, "\\u0001", 6) &&
        bytes_equal(fixture.request.data + 10 + 511 * 6, "\\u0001", 6),
        "phone coordinator: exact 512 byte phone encoding survives caller erasure and verify suffix");
    user_auth_coordinator_stop(&coordinator, 1);

    for (u32 mode = 0; mode < 4; ++mode) {
        check(ready_phone(&coordinator, &identifier), "phone coordinator: isolated fatal/stop fixture enters phone editing");
        runtime = runtime_of(&coordinator);
        if (mode == 1) {
            user_auth_coordinator_submit_phone_verify(&coordinator, &code); body(challenge); response(400, runtime->active_request_id);
            user_auth_coordinator_pump(&coordinator, &event);
        } else if (mode >= 2) {
            user_auth_coordinator_submit_phone_verify(&coordinator, &code); body(utf8_literal("{\"token\":\"private-reset\"}"));
            response(200, runtime->active_request_id); user_auth_coordinator_pump(&coordinator, &event);
        }
        if (mode < 3) {
            fixture.phase = RestClientPhase::stopping; fixture.error = RestClientError::worker;
            check(!user_auth_coordinator_pump(&coordinator, &event).ok() && event.kind == UserAuthCoordinatorEventKind::transport_error &&
                erased(*runtime) && !runtime->phone_context_active && !user_auth_coordinator_notification_handle(&coordinator),
                "phone coordinator: fatal worker with zero active ID wipes editing challenge and staged-token lifetimes");
        }
        fixture.fail_stop = true;
        check(user_auth_coordinator_stop(&coordinator, 1).error == UserAuthCoordinatorError::stop && coordinator.runtime == runtime &&
            coordinator.transport.runtime && coordinator.transport.worker.thread && erased(*runtime),
            "phone coordinator: failed join retains quarantined owner after every phone secret is erased");
        fixture.fail_stop = false; fixture.joined_error = true;
        check(user_auth_coordinator_stop(&coordinator, 1).phase == UserAuthCoordinatorPhase::stopped && !coordinator.runtime &&
            !coordinator.transport.runtime && !coordinator.transport.worker.thread,
            "phone coordinator: explicit joined-error retry releases only after actual transport ownership ends");
        fixture.joined_error = false;
    }
    check(ready_phone(&coordinator, &identifier) && user_auth_coordinator_submit_phone_resend(&coordinator).ok(),
        "phone coordinator: auth-shaped resend fixture admits");
    runtime = runtime_of(&coordinator); body(utf8_literal("{\"token\":\"never-stage\"}")); response(200, runtime->active_request_id);
    check(!user_auth_coordinator_pump(&coordinator, &event).ok() && event.kind == UserAuthCoordinatorEventKind::protocol_error && erased(*runtime),
        "phone coordinator: resend auth-shaped success fails and wipes full continuation");
    user_auth_coordinator_stop(&coordinator, 1);
    secure_buffer_release(&identifier); secure_buffer_release(&code); secure_buffer_release(&solution); secure_buffer_release(&token);
    secure_buffer_release(&fixture.request); secure_buffer_release(&fixture.response); secure_buffer_release(&fixture.headers);
}
} // namespace maicord::user_auth_coordinator_test::phone

#if defined(_WIN32)
namespace maicord {
void test_browser_handoff_exchange_protocol(void (*check)(bool, const char*) noexcept) noexcept;
} // namespace maicord
namespace maicord::user_auth_coordinator_test::browser {
bool wait_browser(BrowserLogin* owner, BrowserSignInReceiverPhase phase, u32 timeout = 3000) noexcept {
    const u64 end = GetTickCount64() + timeout;
    while (browser_login_status(owner).phase != phase) {
        const u64 now = GetTickCount64();
        if (now >= end) return false;
        const auto event = browser_sign_in_receiver_notification_handle(&owner->receiver);
        if (!event || WaitForSingleObject(event, static_cast<DWORD>(end - now)) != WAIT_OBJECT_0) return false;
    }
    return true;
}
bool browser_candidate(BrowserLogin* owner) noexcept {
    const auto status = browser_login_status(owner);
    const SOCKET socket_handle = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (socket_handle == INVALID_SOCKET) return false;
    sockaddr_in address{}; address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK); address.sin_port = htons(status.port);
    const DWORD timeout = 2000;
    setsockopt(socket_handle, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
    bool okay = connect(socket_handle, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0;
    constexpr auto payload = utf8_literal("{\"cmd\":\"BROWSER_HANDOFF\",\"args\":{\"handoffToken\":\"synthetic-handoff\"},\"nonce\":\"fixture\"}");
    u8 wire[512]{}; u32 cursor = 0;
    const auto append = [&](Utf8View value) noexcept { copy_bytes(wire + cursor, value.data, value.bytes); cursor += value.bytes; };
    const auto decimal = [&](u32 value) noexcept {
        u32 divisor = 1; while (value / divisor >= 10) divisor *= 10;
        do { wire[cursor++] = static_cast<u8>('0' + value / divisor); value %= divisor; divisor /= 10; } while (divisor);
    };
    append(utf8_literal("POST /rpc?v=1 HTTP/1.1\r\nHost: 127.0.0.1:")); decimal(status.port);
    append(utf8_literal("\r\nOrigin: https://discord.com\r\nContent-Type: application/json\r\nContent-Length: "));
    decimal(payload.bytes); append(utf8_literal("\r\n\r\n")); append(payload);
    if (okay) okay = send(socket_handle, reinterpret_cast<const char*>(wire), cursor, 0) == static_cast<int>(cursor);
    u8 answer[1024]{};
    if (okay) okay = recv(socket_handle, reinterpret_cast<char*>(answer), sizeof(answer), 0) > 0;
    SecureZeroMemory(wire, sizeof(wire)); SecureZeroMemory(answer, sizeof(answer)); closesocket(socket_handle);
    return okay && wait_browser(owner, BrowserSignInReceiverPhase::candidate_ready);
}
void run_browser_owner() noexcept {
    BrowserLogin owner{}; UserAuthCoordinator coordinator{}; SecureBuffer url{}, expected{};
    struct Cleanup {
        BrowserLogin& owner; UserAuthCoordinator& coordinator; SecureBuffer& url; SecureBuffer& expected;
        ~Cleanup() noexcept {
            browser_login_stop(&owner, 5000); user_auth_coordinator_stop(&coordinator, 5000);
            secure_buffer_release(&url); secure_buffer_release(&expected);
        }
    } cleanup{owner, coordinator, url, expected};
    bool ready = user_auth_coordinator_start(&coordinator).ok() && secure_buffer_initialize(&url, 256).ok() &&
        secure_buffer_initialize(&expected, 8192).ok() && browser_login_start(&owner, 701, 10000).ok() &&
        wait_browser(&owner, BrowserSignInReceiverPhase::waiting);
    check(ready, "browser owner: genuine bounded loopback receiver and protected fake-REST coordinator start");
    if (!ready) return;
    check(browser_sign_in_receiver_copy_url(&owner.receiver, 701, &url).ok() &&
        !browser_sign_in_receiver_copy_url(&owner.receiver, 700, &expected).ok(),
        "browser owner: locked generated URL is available only to exact attempt");
    check(browser_candidate(&owner), "browser owner: controlled native loopback client publishes candidate");
    const auto first = browser_login_status(&owner).candidate_id;
    auto pumped = browser_login_pump(&owner, &coordinator);
    const auto written = browser_sign_in_write_exchange({reinterpret_cast<const char*>(url.data + url.bytes - 36), 36},
        utf8_literal("synthetic-handoff"), {expected.data, expected.capacity});
    check(!pumped.failed && !pumped.accepted && written.ok() && fixture.request.bytes == written.bytes &&
        bytes_equal(fixture.request.data, expected.data, written.bytes) && !fixture.any_captcha &&
        browser_login_status(&owner).phase == BrowserSignInReceiverPhase::exchange_pending,
        "browser owner: exact key/candidate snapshot reaches fake protected exchange with no CAPTCHA replay");
    check(body(utf8_literal("{\"message\":\"Invalid handoff\",\"code\":50035}")), "browser owner: rejection fixture prepares");
    response(400, fixture.request_id);
    pumped = browser_login_pump(&owner, &coordinator);
    check(!pumped.accepted && !pumped.failed && !owner.authenticated &&
        browser_login_status(&owner).phase == BrowserSignInReceiverPhase::waiting,
        "browser owner: rejected candidate never promotes and preserves same bounded listener");
    check(browser_candidate(&owner) && browser_login_status(&owner).candidate_id > first,
        "browser owner: replacement candidate gets a fresh identity");
    browser_login_pump(&owner, &coordinator);
    check(body(utf8_literal("{\"user\":{\"id\":\"123456789012345678\"},\"token\":\"synthetic-session\"}")),
        "browser owner: valid synthetic receipt prepares");
    response(200, fixture.request_id);
    pumped = browser_login_pump(&owner, &coordinator);
    check(pumped.accepted && !pumped.failed && owner.authenticated &&
        browser_login_status(&owner).phase == BrowserSignInReceiverPhase::complete &&
        !browser_sign_in_receiver_copy_url(&owner.receiver, 701, &expected).ok(),
        "browser owner: validated exact receipt closes admission before protected profile transfer");
    AccountProfile profile{}; AccountProfilePromotion promotion{};
    fixture.fail_stop = true;
    check(!user_auth_coordinator_take_profile(&coordinator, pumped.event.response.user_id, &profile, 1).ok() &&
        !profile.credential.data && coordinator.transport.runtime,
        "browser owner: failed exchange join quarantines token and prevents DPAPI profile creation");
    fixture.fail_stop = false;
    const auto taken = user_auth_coordinator_take_profile(&coordinator, pumped.event.response.user_id, &profile, 5000);
    check(taken.ok() && account_profile_promotion_stage(&promotion, &profile).ok() && !profile.credential.data,
        "browser owner: joined normal session transfers into sole protected profile transaction");
    account_profile_release(&profile);
    check(!account_profile_promotion_commit(&promotion, L"").ok() && account_profile_promotion_has_credential(promotion),
        "browser owner: failed profile commit preserves exact staged credential for save retry");
    wchar_t folder[MAX_PATH]{}, path[MAX_PATH]{};
    const bool temporary = GetTempPathW(MAX_PATH, folder) && GetTempFileNameW(folder, L"mcb", 0, path);
    bool committed = temporary && account_profile_promotion_commit(&promotion, path).ok();
    AccountProfile loaded{};
    const bool reloaded = committed && account_profile_load(path, &loaded).ok() && loaded.credential.data &&
        loaded.metadata.profile_id == pumped.event.response.user_id && loaded.credential.bytes == 17 &&
        bytes_equal(loaded.credential.data, "synthetic-session", 17);
    check(reloaded && !account_profile_promotion_has_credential(promotion),
        "browser owner: synthetic receipt completes atomic DPAPI transaction and reloads normal-user session");
    account_profile_release(&loaded); account_profile_promotion_release(&promotion);
    if (temporary) DeleteFileW(path);
    check(browser_login_stop(&owner, 5000).ok() && !owner.receiver.runtime,
        "browser owner: completed receiver joins and releases native handles");
    user_auth_coordinator_stop(&coordinator, 5000); owner = {};
    ready = user_auth_coordinator_start(&coordinator).ok() && browser_login_start(&owner, 702, 1000).ok() &&
        wait_browser(&owner, BrowserSignInReceiverPhase::waiting) && browser_candidate(&owner);
    check(ready, "browser owner: deadline case starts a fresh isolated attempt");
    if (!ready) return;
    browser_login_pump(&owner, &coordinator);
    check(wait_browser(&owner, BrowserSignInReceiverPhase::expired), "browser owner: actual receiver deadline expires pending exchange");
    body(utf8_literal("{\"user\":{\"id\":\"123456789012345678\"},\"token\":\"synthetic-session\"}"));
    response(200, fixture.request_id);
    pumped = browser_login_pump(&owner, &coordinator);
    check(!pumped.accepted && !owner.authenticated &&
        !user_auth_coordinator_take_profile(&coordinator, 1, &profile, 1).ok() && !profile.credential.data,
        "browser owner: late successful receipt after deadline never reaches profile admission");
    browser_login_stop(&owner, 5000); user_auth_coordinator_stop(&coordinator, 5000); owner = {};
    ready = user_auth_coordinator_start(&coordinator).ok() && browser_login_start(&owner, 703, 10000).ok() &&
        wait_browser(&owner, BrowserSignInReceiverPhase::waiting) && browser_candidate(&owner);
    check(ready, "browser owner: cancellation case starts a fresh isolated attempt");
    if (!ready) return;
    browser_login_pump(&owner, &coordinator);
    body(utf8_literal("{\"user\":{\"id\":\"123456789012345678\"},\"token\":\"synthetic-session\"}"));
    response(200, fixture.request_id);
    browser_login_stop(&owner, 0);
    pumped = browser_login_pump(&owner, &coordinator);
    check(!pumped.accepted && !owner.authenticated && !profile.credential.data,
        "browser owner: cancellation invalidates pending candidate before queued success can be consumed");
}
bool request_erased(const UserAuthCoordinatorRuntime& runtime) noexcept {
    for (u32 i = 0; i < runtime.request_capacity; ++i) if (runtime.secrets.data[i]) return false;
    return !runtime.retained_request_bytes && !runtime.active_body_offset;
}
void run_mfa_retry() noexcept {
    SecureBuffer code{};
    check(secure_buffer_initialize(&code, 1024).ok(), "ordinary MFA: protected code fixture initializes");
    if (!code.data) return;
    constexpr auto initial = utf8_literal(R"({"mfa":true,"totp":true,"sms":true,"backup":true,"webauthn":"original-challenge","ticket":"original-ticket","login_instance_id":"original-instance"})");
    constexpr UserAuthMfaType methods[]{UserAuthMfaType::totp, UserAuthMfaType::sms,
        UserAuthMfaType::backup, UserAuthMfaType::webauthn};
    constexpr u8 all_methods = user_auth_mfa_capability_totp | user_auth_mfa_capability_sms |
        user_auth_mfa_capability_backup | user_auth_mfa_capability_webauthn;
    constexpr Utf8View answers[]{utf8_literal("123456"), utf8_literal("654321"),
        utf8_literal("ab-cd-efgh"), utf8_literal(R"({"id":"synthetic-assertion"})")};
    for (u32 i = 0; i < 4; ++i) {
        UserAuthCoordinator coordinator{}; UserAuthCoordinatorEvent event{};
        check(user_auth_coordinator_start(&coordinator).ok() &&
            secure_buffer_assign(&code, {reinterpret_cast<const u8*>(answers[i].data), answers[i].bytes}).ok() &&
            user_auth_coordinator_submit_password(&coordinator, {&code, &code, nullptr, false}).ok() && body(initial),
            "ordinary MFA: password receipt establishes isolated method context");
        auto* runtime = runtime_of(&coordinator);
        if (!runtime) { secure_buffer_release(&code); return; }
        response(200, fixture.request_id);
        check(user_auth_coordinator_pump(&coordinator, &event).phase == UserAuthCoordinatorPhase::mfa_required &&
            user_auth_coordinator_submit_mfa(&coordinator, {&code, nullptr, methods[i]}).ok(),
            "ordinary MFA: original method answer is admitted");
        if (methods[i] == UserAuthMfaType::backup) {
            constexpr auto sent = utf8_literal(R"({"code":"abcdefgh","ticket":"original-ticket",)"
                R"("login_source":null,"gift_code_sku_id":null,"login_instance_id":"original-instance"})");
            check(fixture.operation == UserAuthOperation::mfa_backup && fixture.request.bytes == sent.bytes &&
                bytes_equal(fixture.request.data, sent.data, sent.bytes),
                "ordinary MFA: a backup code is sent without hyphens, with the ticket and instance");
        }
        const auto submissions = fixture.submissions;
        const auto failed_request = fixture.request_id;
        check(body(utf8_literal(R"({"code":60008,"ticket":"foreign-ticket","login_instance_id":"foreign-instance","webauthn":"foreign-challenge","user_id":"999","totp":false})")),
            "ordinary MFA: synthetic invalid-code receipt with unrelated fields prepares");
        response(400, fixture.request_id);
        const auto invalid = user_auth_coordinator_pump(&coordinator, &event);
        check(invalid.ok() && invalid.phase == UserAuthCoordinatorPhase::mfa_required &&
            event.kind == UserAuthCoordinatorEventKind::rejected && event.response.error_code == 60008 &&
            !event.response.has_user_id && event.response.mfa_capabilities == all_methods &&
            !runtime->active_request_id &&
            runtime->ticket_bytes == 15 && bytes_equal(secret(runtime, kTicketOffset), "original-ticket", 15) &&
            runtime->login_instance_bytes == 17 && bytes_equal(secret(runtime, kLoginInstanceOffset), "original-instance", 17) &&
            runtime->webauthn_bytes == 18 && bytes_equal(secret(runtime, kWebauthnOffset), "original-challenge", 18) &&
            request_erased(*runtime) && !runtime->token_bytes && fixture.submissions == submissions,
            "ordinary MFA: invalid code erases attempted request but retains original ticket identity challenge and capabilities");
        check(user_auth_coordinator_pump(&coordinator, &event).phase == UserAuthCoordinatorPhase::mfa_required &&
            event.kind == UserAuthCoordinatorEventKind::none && fixture.submissions == submissions,
            "ordinary MFA: repeated pump does not replay an invalid answer");
        secure_buffer_assign(&code, {reinterpret_cast<const u8*>(answers[(i + 1) % 4].data), answers[(i + 1) % 4].bytes});
        check(user_auth_coordinator_submit_mfa(&coordinator, {&code, nullptr, methods[(i + 1) % 4]}).ok() &&
            fixture.submissions == submissions + 1 && runtime->active_request_id,
            "ordinary MFA: explicit alternate-method retry starts a fresh request without password resubmission");
        const auto retry_request = runtime->active_request_id;
        response(400, failed_request);
        check(user_auth_coordinator_pump(&coordinator, &event).phase == UserAuthCoordinatorPhase::mfa_pending &&
            event.kind == UserAuthCoordinatorEventKind::none && runtime->active_request_id == retry_request,
            "ordinary MFA: late invalid receipt from the prior answer cannot replace the new pending request");
        if (i == 0) {
            check(body(utf8_literal(R"({"token":"synthetic-session"})")), "ordinary MFA: successful explicit retry prepares");
            response(200, fixture.request_id);
            AccountProfile profile{};
            check(user_auth_coordinator_pump(&coordinator, &event).phase == UserAuthCoordinatorPhase::authenticated &&
                event.kind == UserAuthCoordinatorEventKind::authenticated && !runtime->ticket_bytes &&
                !runtime->login_instance_bytes && !runtime->webauthn_bytes &&
                user_auth_coordinator_take_profile(&coordinator, 42, &profile, 1000).ok() &&
                profile.credential.data && profile.credential.bytes == 17 &&
                bytes_equal(profile.credential.data, "synthetic-session", 17) && !runtime->token_bytes,
                "ordinary MFA: valid explicit retry promotes one protected session and clears original method context");
            account_profile_release(&profile);
        } else {
            check(body(utf8_literal(R"({"code":50013})")), "ordinary MFA: unrelated terminal rejection prepares");
            response(403, fixture.request_id);
            check(user_auth_coordinator_pump(&coordinator, &event).phase == UserAuthCoordinatorPhase::rejected &&
                !runtime->ticket_bytes && !runtime->login_instance_bytes && !runtime->webauthn_bytes &&
                !user_auth_coordinator_submit_mfa(&coordinator, {&code, nullptr, methods[i]}).ok(),
                "ordinary MFA: unrelated rejection clears context and cannot reuse the MFA owner");
        }
        check(user_auth_coordinator_stop(&coordinator, 1000).ok(), "ordinary MFA: isolated owner releases");
    }
    UserAuthCoordinator coordinator{}; UserAuthCoordinatorEvent event{};
    check(user_auth_coordinator_start(&coordinator).ok() &&
        user_auth_coordinator_submit_password(&coordinator, {&code, &code, nullptr, false}).ok() &&
        body(utf8_literal(R"({"code":60008})")), "ordinary MFA: endpoint scope fixture prepares");
    response(400, fixture.request_id);
    check(user_auth_coordinator_pump(&coordinator, &event).phase == UserAuthCoordinatorPhase::rejected,
        "ordinary MFA: invalid-code number outside an admitted MFA request does not create retry context");
    user_auth_coordinator_stop(&coordinator, 1000);
    constexpr u16 terminal_statuses[]{403, 400};
    constexpr Utf8View terminal_receipts[]{utf8_literal(R"({"code":60008})"),
        utf8_literal(R"({"code":60008,"suspended_user_token":"synthetic-suspended"})")};
    secure_buffer_assign(&code, {reinterpret_cast<const u8*>(answers[0].data), answers[0].bytes});
    for (u32 i = 0; i < 2; ++i) {
        coordinator = {};
        check(user_auth_coordinator_start(&coordinator).ok() &&
            user_auth_coordinator_submit_password(&coordinator, {&code, &code, nullptr, false}).ok() && body(initial),
            "ordinary MFA: non-reusable receipt fixture establishes original context");
        response(200, fixture.request_id); user_auth_coordinator_pump(&coordinator, &event);
        check(user_auth_coordinator_submit_mfa(&coordinator, {&code, nullptr, UserAuthMfaType::totp}).ok() &&
            body(terminal_receipts[i]), "ordinary MFA: non-reusable rejection prepares");
        response(terminal_statuses[i], fixture.request_id);
        const auto rejected = user_auth_coordinator_pump(&coordinator, &event);
        const auto* runtime = runtime_of(&coordinator);
        check(rejected.phase == UserAuthCoordinatorPhase::rejected && runtime && !runtime->ticket_bytes &&
            !runtime->login_instance_bytes && !runtime->webauthn_bytes,
            "ordinary MFA: forbidden status or suspended-account receipt never preserves invalid-code retry context");
        user_auth_coordinator_stop(&coordinator, 1000);
    }
    // A passkey account: Discord refuses the security key's answer with another code than 60008. The step keeps its
    // ticket, and a backup code typed in its groups goes to /auth/mfa/backup without its separators.
    coordinator = {};
    secure_buffer_assign(&code, {reinterpret_cast<const u8*>(answers[3].data), answers[3].bytes});
    check(user_auth_coordinator_start(&coordinator).ok() &&
              user_auth_coordinator_submit_password(&coordinator, {&code, &code, nullptr, false}).ok() && body(initial),
          "passkey MFA: password receipt offers the key and backup codes");
    response(200, fixture.request_id);
    check(user_auth_coordinator_pump(&coordinator, &event).phase == UserAuthCoordinatorPhase::mfa_required &&
              user_auth_coordinator_submit_mfa(&coordinator, {&code, nullptr, UserAuthMfaType::webauthn}).ok() &&
              fixture.operation == UserAuthOperation::mfa_webauthn &&
              body(utf8_literal(R"({"message":"Invalid Form Body","code":50035})")),
          "passkey MFA: the key's answer is sent");
    response(400, fixture.request_id);
    const auto refused = user_auth_coordinator_pump(&coordinator, &event);
    const auto* key_runtime = runtime_of(&coordinator);
    check(refused.ok() && refused.phase == UserAuthCoordinatorPhase::mfa_required &&
              event.kind == UserAuthCoordinatorEventKind::rejected && event.response.error_code == 50035 &&
              key_runtime && key_runtime->ticket_bytes == 15 &&
              bytes_equal(secret(key_runtime, kTicketOffset), "original-ticket", 15),
          "passkey MFA: a refused key answer keeps the step and its ticket");
    constexpr auto grouped = utf8_literal("abcd efgh");
    constexpr auto backup_sent = utf8_literal(R"({"code":"abcdefgh","ticket":"original-ticket",)"
        R"("login_source":null,"gift_code_sku_id":null,"login_instance_id":"original-instance"})");
    secure_buffer_assign(&code, {reinterpret_cast<const u8*>(grouped.data), grouped.bytes});
    check(user_auth_coordinator_submit_mfa(&coordinator, {&code, nullptr, UserAuthMfaType::backup}).ok() &&
              fixture.operation == UserAuthOperation::mfa_backup &&
              user_auth_target(fixture.operation).bytes == 23 &&
              bytes_equal(user_auth_target(fixture.operation).data, "/api/v9/auth/mfa/backup", 23) &&
              fixture.request.bytes == backup_sent.bytes &&
              bytes_equal(fixture.request.data, backup_sent.data, backup_sent.bytes),
          "passkey MFA: the backup code then goes to its endpoint with the original ticket and instance");
    user_auth_coordinator_stop(&coordinator, 1000);
    constexpr Utf8View ticket_ends[]{utf8_literal(R"({"code":60006})"), utf8_literal(R"({"code":60009})")};
    for (const Utf8View ended : ticket_ends) {
        coordinator = {};
        secure_buffer_assign(&code, {reinterpret_cast<const u8*>(answers[0].data), answers[0].bytes});
        check(user_auth_coordinator_start(&coordinator).ok() &&
                  user_auth_coordinator_submit_password(&coordinator, {&code, &code, nullptr, false}).ok() &&
                  body(initial),
              "MFA ticket end: fixture establishes the step");
        response(200, fixture.request_id);
        user_auth_coordinator_pump(&coordinator, &event);
        check(user_auth_coordinator_submit_mfa(&coordinator, {&code, nullptr, UserAuthMfaType::totp}).ok() && body(ended),
              "MFA ticket end: the answer is sent");
        response(400, fixture.request_id);
        const auto* ended_runtime = runtime_of(&coordinator);
        check(user_auth_coordinator_pump(&coordinator, &event).phase == UserAuthCoordinatorPhase::rejected &&
                  ended_runtime && !ended_runtime->ticket_bytes,
              "MFA ticket end: an invalid ticket or session ends the sign-in");
        user_auth_coordinator_stop(&coordinator, 1000);
    }
    // A step that came without a login instance: the backup code goes to /auth/mfa/backup without the member. An
    // answer that got no reply, an unreadable one, a server fault or a rate limit keeps the step and its ticket, and
    // the same code can go again.
    constexpr auto bare = utf8_literal(R"({"mfa":true,"backup":true,"ticket":"original-ticket"})");
    constexpr auto grouped_code = utf8_literal("abcd-efgh");
    constexpr auto bare_sent = utf8_literal(
        R"({"code":"abcdefgh","ticket":"original-ticket","login_source":null,"gift_code_sku_id":null})");
    struct Unchecked {
        u16 status;
        RestClientError error;
        Utf8View body;
        UserAuthCoordinatorEventKind kind;
    };
    const Unchecked unchecked[]{
        {0, RestClientError::receive, utf8_literal("{}"), UserAuthCoordinatorEventKind::transport_error},
        {502, RestClientError::none, utf8_literal("<html>"), UserAuthCoordinatorEventKind::protocol_error},
        {503, RestClientError::none, utf8_literal(R"({"message":"unavailable","code":0})"),
         UserAuthCoordinatorEventKind::rejected},
        {429, RestClientError::none, utf8_literal(R"({"message":"You are being rate limited.","retry_after":1.5})"),
         UserAuthCoordinatorEventKind::rejected},
    };
    const auto sent_bare = [&]() noexcept {
        return fixture.operation == UserAuthOperation::mfa_backup && fixture.request.bytes == bare_sent.bytes &&
               bytes_equal(fixture.request.data, bare_sent.data, bare_sent.bytes);
    };
    for (const Unchecked& answer : unchecked) {
        coordinator = {};
        secure_buffer_assign(&code, {reinterpret_cast<const u8*>(answers[0].data), answers[0].bytes});
        check(user_auth_coordinator_start(&coordinator).ok() &&
                  user_auth_coordinator_submit_password(&coordinator, {&code, &code, nullptr, false}).ok() && body(bare),
              "MFA without login instance: password receipt offers backup codes");
        response(200, fixture.request_id);
        secure_buffer_assign(&code, {reinterpret_cast<const u8*>(grouped_code.data), grouped_code.bytes});
        check(user_auth_coordinator_pump(&coordinator, &event).phase == UserAuthCoordinatorPhase::mfa_required &&
                  user_auth_coordinator_submit_mfa(&coordinator, {&code, nullptr, UserAuthMfaType::backup}).ok() &&
                  sent_bare() && body(answer.body),
              "MFA without login instance: the backup code is sent without the member");
        response(answer.status, fixture.request_id, 0, answer.error);
        const auto kept = user_auth_coordinator_pump(&coordinator, &event);
        const auto* kept_runtime = runtime_of(&coordinator);
        const auto submissions = fixture.submissions;
        check(kept.ok() && kept.phase == UserAuthCoordinatorPhase::mfa_required && event.kind == answer.kind &&
                  event.response.mfa_capabilities == user_auth_mfa_capability_backup && kept_runtime &&
                  !kept_runtime->active_request_id && request_erased(*kept_runtime) &&
                  kept_runtime->ticket_bytes == 15 &&
                  bytes_equal(secret(kept_runtime, kTicketOffset), "original-ticket", 15) &&
                  user_auth_coordinator_submit_mfa(&coordinator, {&code, nullptr, UserAuthMfaType::backup}).ok() &&
                  fixture.submissions == submissions + 1 && sent_bare(),
              "MFA unchecked answer: no reply, an unreadable one, a server fault or a rate limit keeps the step");
        user_auth_coordinator_stop(&coordinator, 1000);
    }
    secure_buffer_release(&code);
}
void run() noexcept {
    test_browser_handoff_exchange_protocol(check);
    if (!fixture_ready(kBrowserSignInMaximumBodyBytes, kUserAuthBrowserExchangeMaximumResponseBytes, 1024)) return;
    SecureBuffer input{}, solution{};
    check(secure_buffer_initialize(&input, kBrowserSignInMaximumBodyBytes).ok() &&
        secure_buffer_initialize(&solution, 512).ok(), "browser coordinator: independent locked inputs initialize");
    if (!input.data || !solution.data) return;
    constexpr auto exact = utf8_literal("{\"key\":\"00000000-0000-4000-8000-000000000000\",\"handoff_token\":\"synthetic-handoff\"}");
    const auto assign = [&]() noexcept { return secure_buffer_assign(&input,
        {reinterpret_cast<const u8*>(exact.data), exact.bytes}).ok(); };
    const auto caller_intact = [&]() noexcept { return input.bytes == exact.bytes && bytes_equal(input.data, exact.data, exact.bytes); };
    constexpr auto success = utf8_literal("{\"user\":{\"id\":\"123456789012345678\"},\"token\":\"synthetic-session\"}");
    constexpr auto solved = utf8_literal("synthetic-solution");
    secure_buffer_assign(&solution, {reinterpret_cast<const u8*>(solved.data), solved.bytes});
    UserAuthCoordinator coordinator{}; UserAuthCoordinatorEvent event{};
    check(assign() && user_auth_coordinator_start(&coordinator).ok(), "browser coordinator: native lazy owner starts");
    auto* runtime = runtime_of(&coordinator); if (!runtime) return;
    fixture.fail_submit = true;
    check(!user_auth_coordinator_submit_browser_handoff_exchange(&coordinator, &input).ok() &&
        !runtime->active_request_id && erased(*runtime) && caller_intact(),
        "browser coordinator: failed admission erases staging, preserves caller and leaves generation uncommitted");
    fixture.fail_submit = false;
    check(user_auth_coordinator_submit_browser_handoff_exchange(&coordinator, &input).ok() &&
        fixture.operation == UserAuthOperation::browser_handoff_exchange && fixture.submissions == 1 &&
        !fixture.any_captcha && !fixture.headers.bytes && caller_intact() && request_erased(*runtime) &&
        fixture.request.bytes == exact.bytes && bytes_equal(fixture.request.data, exact.data, exact.bytes) &&
        coordinator.state.phase == UserAuthCoordinatorPhase::browser_exchange_pending,
        "browser coordinator: exact protected handoff snapshot copies synchronously without retained replay or CAPTCHA tuple");
    const auto active_request = runtime->active_request_id;
    const auto pending_metadata = coordinator.state;
    check(!user_auth_coordinator_submit_browser_handoff_exchange(&coordinator, &input).ok() &&
        !user_auth_coordinator_submit_captcha(&coordinator, &solution).ok() &&
        !user_auth_coordinator_submit_password(&coordinator, {&solution, &solution, nullptr, false}).ok() &&
        fixture.submissions == 1 && runtime->active_request_id == active_request &&
        same_metadata(coordinator.state, pending_metadata) && caller_intact(),
        "browser coordinator: busy duplicate, password and CAPTCHA attempts preserve admitted owner and caller");
    check(body(success), "browser coordinator: synthetic strict receipt prepares");
    response(200, active_request + 1);
    check(user_auth_coordinator_pump(&coordinator, &event).ok() && event.kind == UserAuthCoordinatorEventKind::none &&
        runtime->active_request_id == active_request && !runtime->token_bytes && fixture.submissions == 1,
        "browser coordinator: mismatched completion cannot adopt a token or replay");
    check(body(success), "browser coordinator: cancelled receipt prepares");
    user_auth_state_cancel(&runtime->flow); response(200, active_request);
    check(user_auth_coordinator_pump(&coordinator, &event).ok() && event.kind == UserAuthCoordinatorEventKind::none &&
        !runtime->token_bytes && fixture.submissions == 1, "browser coordinator: cancelled generation ignores late completion");
    fixture.fail_stop = true;
    const auto stop = user_auth_coordinator_stop(&coordinator, 1);
    check(stop.phase == UserAuthCoordinatorPhase::stopping && coordinator.runtime && coordinator.transport.runtime &&
        coordinator.transport.worker.thread && erased(*runtime) && !user_auth_coordinator_notification_handle(&coordinator) &&
        !user_auth_coordinator_submit_browser_handoff_exchange(&coordinator, &input).ok(),
        "browser coordinator: failed join erases credentials and retains native owners in quarantine");
    fixture.fail_stop = false;
    check(user_auth_coordinator_stop(&coordinator, 1).phase == UserAuthCoordinatorPhase::stopped && !coordinator.runtime,
        "browser coordinator: explicit stop retry releases quarantined owners");

    const u16 statuses[]{400, 429, 400, 200, 200, 200};
    const Utf8View results[]{utf8_literal("{\"code\":50035,\"message\":\"invalid\"}"), utf8_literal("{}"),
        utf8_literal("{\"captcha_key\":[\"challenge\"]}"), utf8_literal("{\"token\":\"foreign\"}"),
        utf8_literal("{\"user\":{\"id\":\"1\",\"id\":\"2\"},\"token\":\"foreign\"}"), success};
    AccountProfile profile{};
    for (u32 i = 0; i < 6; ++i) {
        check(user_auth_coordinator_start(&coordinator).ok() && assign() &&
            user_auth_coordinator_submit_browser_handoff_exchange(&coordinator, &input).ok() && body(results[i]),
            "browser coordinator: isolated response case prepares");
        runtime = runtime_of(&coordinator); if (!runtime) return;
        const u32 submissions = fixture.submissions;
        const auto request_id = runtime->active_request_id;
        response(statuses[i], request_id, i == 1 ? 123456 : 0,
            i == 5 ? RestClientError::worker : RestClientError::none);
        const auto consumed = user_auth_coordinator_pump(&coordinator, &event);
        check(erased(*runtime) && !runtime->active_request_id && fixture.submissions == submissions &&
            (i < 2 ? consumed.ok() && event.kind == UserAuthCoordinatorEventKind::rejected &&
                consumed.phase == UserAuthCoordinatorPhase::rejected :
             i == 5 ? event.kind == UserAuthCoordinatorEventKind::transport_error :
                event.kind == UserAuthCoordinatorEventKind::protocol_error) &&
            !user_auth_coordinator_take_profile(&coordinator, 1, &profile, 1).ok() && !profile.credential.data,
            "browser coordinator: rejection, rate-limit, challenge, malformed and transport failure erase secrets without promotion or replay");
        check(user_auth_coordinator_pump(&coordinator, &event).phase == consumed.phase &&
            event.kind == UserAuthCoordinatorEventKind::none && fixture.submissions == submissions &&
            !user_auth_coordinator_submit_captcha(&coordinator, &solution).ok(),
            "browser coordinator: repeated pump and CAPTCHA cannot replay terminal handoff credential");
        check(user_auth_coordinator_stop(&coordinator, 1).phase == UserAuthCoordinatorPhase::stopped,
            "browser coordinator: terminal fixture releases actual owner");
    }

    check(user_auth_coordinator_start(&coordinator).ok() && assign() &&
        user_auth_coordinator_submit_browser_handoff_exchange(&coordinator, &input).ok() && body(success),
        "browser coordinator: successful profile case prepares");
    runtime = runtime_of(&coordinator); if (!runtime) return;
    response(200, runtime->active_request_id);
    check(user_auth_coordinator_pump(&coordinator, &event).ok() && event.kind == UserAuthCoordinatorEventKind::authenticated &&
        event.response.user_id == 123456789012345678ull && event.response.has_user_id &&
        !runtime->active_request_id && request_erased(*runtime) && !runtime->ticket_bytes &&
        !runtime->captcha_rqtoken_bytes,
        "browser coordinator: valid dedicated receipt retains only bounded session token and nested identity metadata");
    fixture.fail_stop = true;
    check(user_auth_coordinator_take_profile(&coordinator, 77, &profile, 1).phase == UserAuthCoordinatorPhase::stopping &&
        coordinator.transport.runtime && runtime->token_bytes == 17 && !profile.credential.data,
        "browser coordinator: failed promotion join preserves protected session and creates no profile");
    fixture.fail_stop = false;
    check(user_auth_coordinator_take_profile(&coordinator, 77, &profile, 1).ok() &&
        profile.metadata.profile_id == 77 && profile.credential.data && profile.credential.bytes == 17 &&
        bytes_equal(profile.credential.data, "synthetic-session", 17) && !runtime->token_bytes &&
        !coordinator.transport.runtime && !coordinator.transport.worker.thread,
        "browser coordinator: joined transport transfers session to independent locked normal-user profile");
    check(!user_auth_coordinator_take_profile(&coordinator, 78, &profile, 1).ok(),
        "browser coordinator: profile promotion is one shot");
    account_profile_release(&profile);
    user_auth_coordinator_stop(&coordinator, 1);

    check(user_auth_coordinator_start_reset(&coordinator).ok() && assign(), "browser coordinator: reset owner isolation prepares");
    runtime = runtime_of(&coordinator);
    const auto reset_submissions = fixture.submissions;
    check(!user_auth_coordinator_submit_browser_handoff_exchange(&coordinator, &input).ok() && runtime && runtime->reset_owner &&
        erased(*runtime) && fixture.submissions == reset_submissions && caller_intact(),
        "browser coordinator: dedicated reset arena never adopts handoff input");
    user_auth_coordinator_stop(&coordinator, 1);
    check(user_auth_coordinator_start(&coordinator).ok() &&
        user_auth_coordinator_submit_password(&coordinator, {&solution, &solution, nullptr, false}).ok(),
        "browser coordinator: ordinary password owner prepares");
    runtime = runtime_of(&coordinator); const auto ordinary_request = runtime ? runtime->active_request_id : 0;
    const auto ordinary_submissions = fixture.submissions;
    check(!user_auth_coordinator_submit_browser_handoff_exchange(&coordinator, &input).ok() && runtime &&
        runtime->active_request_id == ordinary_request && fixture.submissions == ordinary_submissions &&
        fixture.operation == UserAuthOperation::password && caller_intact(),
        "browser coordinator: ordinary admitted password request retains operation and protected ownership");
    user_auth_coordinator_stop(&coordinator, 1);
    for (u32 scenario = 0; scenario < 8; ++scenario) {
        UserAuthCoordinator stopping{};
        check(user_auth_coordinator_start(&stopping).ok() &&
                  user_auth_coordinator_submit_password(&stopping, {&solution, &solution, nullptr, false})
                      .ok(),
              "ordinary Stop: exact protected password request prepares");
        auto* pending = runtime_of(&stopping);
        if (!pending) continue;
        const u64 request_id = pending->active_request_id;
        fixture.stop_receipt = {};
        fixture.stop_receipt.request_id = request_id + (scenario == 4 ? 1 : 0);
        fixture.stop_receipt.status_code = scenario == 3 ? 200 : 429;
        fixture.stop_receipt.retry_at_ms = scenario == 2 ? 0 : 900'000'123;
        fixture.stop_receipt.error = scenario == 5 ? RestClientError::receive : RestClientError::none;
        check(body(utf8_literal(R"({"token":"synthetic-late-session"})")),
              "ordinary Stop: untrusted body remains protected until destruction");
        fixture.publish_during_stop = scenario != 0 && scenario != 7;
        if (scenario == 0) {
            fixture.metadata = fixture.stop_receipt;
            fixture.ready = true;
        }
        fixture.fail_stop = scenario == 6 || scenario == 7;
        const u32 visits = fixture.body_visits, submissions = fixture.submissions;
        auto stopped = user_auth_coordinator_stop(&stopping, 1);
        if (scenario == 6 || scenario == 7) {
            if (scenario == 7) {
                check(
                    stopped.phase == UserAuthCoordinatorPhase::stopping && !stopped.http_status &&
                        stopped.request_id == request_id && erased(*pending),
                    "ordinary Stop: empty failed join retains the admitted request identity for its retry");
                fixture.publish_during_stop = true;
            } else {
                check(stopped.phase == UserAuthCoordinatorPhase::stopping && stopped.http_status == 429 &&
                          stopped.retry_at_ms == 900'000'123 && stopping.runtime && erased(*pending) &&
                          !pending->active_request_id,
                      "ordinary Stop: failed join retains only matching cooldown and quarantined empty "
                      "secret owner");
            }
            fixture.fail_stop = false;
            fixture.ready = false;
            stopped = user_auth_coordinator_stop(&stopping, 1);
        }
        const bool limited = scenario != 3 && scenario != 4 && scenario != 5;
        check(stopped.ok() && stopped.phase == UserAuthCoordinatorPhase::stopped && !stopping.runtime &&
                  stopped.http_status == (limited ? 429 : 0) &&
                  stopped.retry_at_ms == (limited && scenario != 2 ? 900'000'123 : 0) &&
                  fixture.body_visits == visits && fixture.submissions == submissions,
              "ordinary Stop: preserves exact ready/join-time429 including missing deadline, never visits "
              "body or resubmits");
    }
    run_mfa_retry();
    run_browser_owner();
    secure_buffer_release(&input); secure_buffer_release(&solution);
    secure_buffer_release(&fixture.request); secure_buffer_release(&fixture.response); secure_buffer_release(&fixture.headers);
}
} // namespace maicord::user_auth_coordinator_test::browser
#endif

extern "C" __declspec(noreturn) void WINAPI maicord_password_recovery_coordinator_entry() noexcept {
    maicord::user_auth_coordinator_test::recovery::run();
    maicord::test_process_exit(maicord::g_failures ? 1 : 0);
}
extern "C" __declspec(noreturn) void WINAPI maicord_password_reset_coordinator_entry() noexcept {
    maicord::user_auth_coordinator_test::reset::run();
    maicord::test_process_exit(maicord::g_failures ? 1 : 0);
}
extern "C" __declspec(noreturn) void WINAPI maicord_phone_recovery_coordinator_entry() noexcept {
    maicord::user_auth_coordinator_test::phone::run();
    maicord::test_process_exit(maicord::g_failures ? 1 : 0);
}
#if defined(_WIN32)
extern "C" __declspec(noreturn) void WINAPI maicord_browser_handoff_exchange_coordinator_entry() noexcept {
    maicord::user_auth_coordinator_test::browser::run();
    maicord::test_process_exit(maicord::g_failures ? 1 : 0);
}
#endif
