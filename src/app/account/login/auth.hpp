#pragma once

#include "maicord/core/base.hpp"
#include "maicord/protocol/auth/user_auth.hpp"

#include "maicord/platform/window/event.hpp"

namespace maicord {
enum class LoginRemoteStatus : u8;
enum class AccountPathsError : u8;
struct AccountPaths;
}

namespace maicord::app_detail {

// Forgets the QR/phone-approval session, wiping its code and user preview.
void application_login_reset_remote_session() noexcept;
// Forgets SMS, WebAuthn, backup-code, CAPTCHA and password-reveal progress.
void application_login_reset_attempt() noexcept;
// Resolves the profile paths, creates their directories and loads the account module.
// `error` receives the path failure; it stays none when only the module failed to load.
bool application_login_prepare_owner(AccountPaths* paths, AccountPathsError* error = nullptr) noexcept;
void application_login_schedule_remote_restart(LoginRemoteStatus status) noexcept;
// When the backup code's countdown ends (0: none runs): on its acknowledgement, or on a phone's code screen.
u64 application_login_backup_deadline() noexcept;
bool application_login_tick_backup_acknowledgement(u64 now_ms) noexcept;
bool application_login_auth_cooldown_active() noexcept;
void application_login_retain_auth_retry() noexcept;
u64 application_login_auth_deadline() noexcept;
bool application_login_tick_auth_cooldown(u64 now_ms) noexcept;
u64 application_login_recovery_deadline() noexcept;
bool application_login_tick_recovery(u64 now_ms) noexcept;
bool application_login_begin_recovery() noexcept;
bool application_login_submit_recovery() noexcept;
bool application_login_submit_phone_verify() noexcept;
bool application_login_submit_phone_resend() noexcept;
bool application_login_run_phone_verify(u64 posted_epoch, u32 posted_revision) noexcept;
u64 application_login_phone_deadline() noexcept;
bool application_login_tick_phone(u64 now_ms) noexcept;
bool application_login_begin_reset() noexcept;
bool application_login_submit_reset() noexcept;
u64 application_login_reset_deadline() noexcept;
bool application_login_tick_reset(u64 now_ms) noexcept;
bool application_login_select_mfa(UserAuthMfaType type, bool allow_resend) noexcept;
bool application_login_run_webauthn(u64 posted_epoch = 0) noexcept;
#if !defined(_WIN32)
// The security-key ceremony's wakes on Linux (platform/desktop/webauthn.hpp): the key wants a PIN, or the ceremony ended.
bool application_login_webauthn_progress(u64 token, u64 kind) noexcept;
// Cancels and joins a ceremony in flight (the sign-in screen goes away, the application exits).
void application_login_webauthn_release() noexcept;
#endif
bool application_login_submit_mfa() noexcept;
bool application_login_pump() noexcept;
bool application_login_begin_remote_auth() noexcept;
bool application_login_cancel_blocked() noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// The login screen has a page to leave with Escape (browser sign-in, captcha, recovery, a phone code, ...).
bool application_login_back_available() noexcept;
#endif
bool application_login_handle_click(const WindowEvent& event) noexcept;
bool application_login_handle_key(u32 key, bool repeated = false) noexcept;

}
