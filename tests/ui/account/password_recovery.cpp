// Password recovery: the POST /auth/forgot request bytes, its responses (never an authentication), the CAPTCHA
// challenge it can return, and the generations that keep a late or replayed response out.
#include "maicord/protocol/auth/user_auth.hpp"
#include "maicord/core/memory.hpp"

namespace maicord {
void test_password_recovery(void (*check)(bool, const char*) noexcept) noexcept {
    u8 bytes[4096]{};
    constexpr auto identifier = utf8_literal("a\"b\\c\xc3\xa9@example.test");
    constexpr auto expected = utf8_literal("{\"login\":\"a\\\"b\\\\c\xc3\xa9@example.test\"}");
    auto written = user_auth_write_recovery_request(identifier, {bytes, sizeof(bytes)});
    check(written.ok() && written.bytes == expected.bytes && bytes_equal(bytes, expected.data, expected.bytes),
        "recovery writer emits only exact escaped Unicode identifier");
    for (auto& byte : bytes) byte = 0xa5;
    written = user_auth_write_recovery_request(identifier, {bytes, expected.bytes - 1});
    bool untouched = true; for (const auto byte : bytes) untouched = untouched && byte == 0xa5;
    check(written.error == UserAuthWriteError::output_too_small && untouched,
        "recovery writer capacity failure leaves output untouched");
    check(!user_auth_write_recovery_request({}, {bytes, sizeof(bytes)}).ok() &&
        !user_auth_write_recovery_request(utf8_literal("https://discord.com/reset#secret"), {bytes, sizeof(bytes)}).ok() &&
        !user_auth_recovery_identifier_valid(utf8_literal("discord://verify?token=secret")),
        "recovery rejects empty identifiers and unsupported token links");
    written = user_auth_write_request_head(UserAuthOperation::recovery, expected.bytes, {}, {bytes, sizeof(bytes)});
    constexpr auto head = utf8_literal("POST /api/v9/auth/forgot HTTP/1.1\r\n");
    check(written.ok() && bytes_equal(bytes, head.data, head.bytes), "recovery actual allowlisted request head uses forgot route");
    u32 scratch[256]{};
    char secrets[4096]{};
    UserAuthResponseStorage storage{};
    storage.captcha_service = {secrets, 128}; storage.captcha_sitekey = {secrets + 128, 256};
    storage.captcha_rqdata = {secrets + 384, 512}; storage.captcha_rqtoken = {secrets + 896, 512};
    storage.captcha_session_id = {secrets + 1408, 256}; storage.captcha_user_flow = {secrets + 1664, 128};
    const auto decode = [&](u16 status, Utf8View body, UserAuthResponse* out) noexcept {
        return user_auth_decode_recovery_response(status, body, {scratch, 256}, 16, storage, out);
    };
    const Utf8View accepted[]{utf8_literal("{}"), utf8_literal("{\"method\":null}"),
        utf8_literal("{\"method\":\"unverified-value\"}"), utf8_literal("{\"method\":17}")};
    UserAuthResponse response{};
    for (auto body : accepted)
        check(decode(200, body, &response).ok() && response.kind == UserAuthResponseKind::recovery_sent &&
            !response.token_bytes && !response.has_user_id && !response.mfa_capabilities,
            "recovery unknown absent null or numeric delivery method remains neutral non-auth success");
    check(decode(400, utf8_literal("{\"code\":70007}"), &response).ok() &&
        response.kind == UserAuthResponseKind::recovery_phone_required && response.error_code == 70007,
        "recovery phone verification required is distinct from sent");
    check(decode(400, utf8_literal("{\"code\":50035,\"errors\":{\"login\":{\"_errors\":[{\"message\":\"bad identifier\"}]}}}"), &response).ok() &&
        response.kind == UserAuthResponseKind::rejected, "recovery nested form rejection stays a non-auth rejection");
    check(decode(400, utf8_literal("{\"captcha_key\":[\"required\"],\"captcha_service\":\"hcaptcha\",\"captcha_sitekey\":\"site\",\"captcha_rqtoken\":\"opaque\"}"), &response).ok() &&
        response.kind == UserAuthResponseKind::captcha_required && response.captcha_rqtoken_bytes == 6,
        "recovery consumes existing CAPTCHA challenge schema without authenticating");
    check(!decode(200, utf8_literal("{\"token\":\"never-adopt\"}"), &response).ok() &&
        !decode(200, utf8_literal("{\"mfa\":true,\"ticket\":\"never-adopt\"}"), &response).ok() &&
        !decode(200, utf8_literal("{\"method\":1,\"method\":2}"), &response).ok() &&
        !decode(200, utf8_literal("{\"method\":"), &response).ok(),
        "recovery rejects auth-shaped duplicate or malformed success without output adoption");
    UserAuthState state{}; user_auth_state_initialize(&state);
    check(user_auth_state_begin(&state, UserAuthPhase::recovery_pending).ok(), "recovery generation begins in its own phase");
    response = {}; response.kind = UserAuthResponseKind::authenticated; response.token_bytes = 5;
    check(!user_auth_state_apply(&state, state.generation, response).ok() && state.phase == UserAuthPhase::recovery_pending,
        "recovery transition cannot promote an authenticated response");
    response.kind = UserAuthResponseKind::captcha_required;
    check(user_auth_state_apply(&state, state.generation, response).ok() &&
        state.captcha_return_phase == UserAuthPhase::recovery_pending && user_auth_state_resume_captcha(&state).ok(),
        "recovery CAPTCHA replay returns to exact recovery operation generation");
    const auto old = state.generation; user_auth_state_cancel(&state);
    response.kind = UserAuthResponseKind::recovery_sent;
    check(!user_auth_state_apply(&state, old, response).ok(), "recovery cancellation rejects late response generation");
}
} // namespace maicord
