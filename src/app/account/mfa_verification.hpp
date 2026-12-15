#pragma once
#include "maicord/app/net/rest_client.hpp"
#include "maicord/platform/desktop/webauthn.hpp"

namespace maicord::app_detail {
// MFA verification (https://docs.discord.food/authentication#mfa-verification): Discord answers a sensitive request
// with HTTP 401 and code 60003, an MFA ticket and the methods it takes. The user confirms it is them: the account
// password (an account without MFA has only that method), an authenticator code, an SMS code (sent on request), a
// backup code or a security key (where this system has a security-key ceremony). POST /mfa/finish sends the ticket,
// the method and what the user entered, and answers with a token that the request then carries in
// X-Discord-MFA-Authorization. One verification runs at a time; its owner submits its requests (/mfa/finish, and
// /auth/mfa/sms/send for an SMS code) and hands back their answers, so they stay on the owner's lane. Passwords,
// codes, credentials and the token are never logged.
struct MfaVerificationClient {
    void (*wake)() noexcept;  // a request waits: the owner submits it at its next turn
    void (*ended)() noexcept; // the user dismissed the dialog
};

// A refusal that asks for MFA verification: HTTP 401 with code 60003.
constexpr bool mfa_verification_requested(const RestClientResponse& response) noexcept {
    return response.transport_ok() && response.status_code == 401 && response.rejection.has_code &&
           response.rejection.code == 60003;
}
// Opens the dialog for a refusal mfa_verification_requested accepts. False (and no dialog) when the challenge is
// malformed or offers no method this system has, or a dialog already shows.
bool application_mfa_verification_begin(Utf8View body, Slice<u32> structurals,
                                         const MfaVerificationClient& client) noexcept;
// True while a request of the verification waits for application_mfa_verification_submit.
bool application_mfa_verification_ready() noexcept;
// Sends the waiting request on the account's settings lane; what the user entered is wiped whether it goes or not.
RestClientSubmitResult application_mfa_verification_submit(void* account, u64 request_id) noexcept;
enum class MfaVerificationOutcome : u8 {
    verified, // the token is in `token`; the dialog closed
    pending,  // the dialog goes on: Discord refused the entry (it says why), or sent the SMS code
    ended,    // the verification cannot go on: the dialog closed
};
MfaVerificationOutcome application_mfa_verification_response(const RestClientResponse& response, Utf8View body,
                                                             Slice<u32> structurals, Slice<char> token,
                                                             u32* token_bytes) noexcept;
// Closes the dialog without calling `ended`, and wipes the verification.
void application_mfa_verification_end() noexcept;
#if !defined(_WIN32)
// A wake of the security-key ceremony (platform/desktop/webauthn.hpp): false when it is not the verification's.
bool application_mfa_verification_webauthn_progress(u64 token, u64 kind) noexcept;
#endif

// What went wrong with a security key, as a dialog says it: for a key being registered or verified.
enum class SecurityKeyFailure : u8 {
    generic,
    unavailable,
    cancelled,
    timed_out,
    excluded,
    unsupported,
    no_device,
    cannot_open,
    pin_blocked,
    pin_not_set,
    key_full,
};
Utf8View security_key_failure_text(SecurityKeyFailure failure, bool registering) noexcept;
#if !defined(_WIN32)
SecurityKeyFailure security_key_failure_of(WebAuthnCeremonyError error) noexcept;
// What the PIN dialog says when the key refused the last PIN ("Wrong PIN. 3 attempts left."), into `output`; empty
// for a first PIN.
Utf8View security_key_pin_status(const WebAuthnPinPrompt& prompt, Slice<char> output) noexcept;
#endif
} // namespace maicord::app_detail
