#pragma once
// Shared by auth.cpp and its parts (auth_*.cpp); private to them.
#include "auth.hpp"

#include "../application_account_module.hpp"
#include "../application_account_logout.hpp"
#include "input.hpp"
#include "ui.hpp"
#include "../../shell/state.hpp"

#include "maicord/app/account/login/continuations.hpp"
#include "maicord/protocol/auth/login_continuations.hpp"
#include "maicord/core/log.hpp"

namespace maicord::app_detail {
namespace auth_detail {}
using namespace auth_detail;
namespace auth_detail {

void retain_auth_retry(const AccountLoginStatus& status) noexcept;
AccountLoginStatus stop_login_owner() noexcept;
void invalidate_auth() noexcept;
bool present(LoginStatus status) noexcept;
bool present(LoginStatus status, LoginControl focus) noexcept;
bool present_focus(LoginControl focus) noexcept;
// The MFA step again after a failed answer: a security key's failure, else `code_status` with `notice`.
bool present_mfa_retry(LoginStatus code_status, LoginNotice notice = LoginNotice::none) noexcept;
bool request_throttled() noexcept;
bool phone_request_blocked() noexcept;
bool reset_failed() noexcept;

struct VerificationInput {
    SecureBuffer token;
    ~VerificationInput() noexcept { secure_buffer_release(&token); }
};

bool quiesce_recovery_owner() noexcept;
// token: a secure buffer of kLoginResetMaximumTokenBytes holding 1 to that many bytes, taken after the login owner
// stopped and the module was released (both callers test that first).
bool adopt_reset_token(SecureBuffer* token) noexcept;
void restore_identifier_bound() noexcept;

}
}
