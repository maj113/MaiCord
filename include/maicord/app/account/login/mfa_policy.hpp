#pragma once

#include "maicord/platform/crypto/secure_buffer.hpp"
#include "maicord/protocol/auth/user_auth.hpp"

namespace maicord {

inline constexpr u32 kLoginMfaMethodCount = 4;
inline constexpr u32 kLoginMfaCodeDigits = 6;
inline constexpr u32 kLoginMfaBackupMinimumCharacters = 8;
inline constexpr u32 kLoginMfaBackupMaximumCharacters = 11;
inline constexpr u32 kLoginMfaNormalizedCodeBytes = kLoginMfaBackupMaximumCharacters;
inline constexpr u32 kLoginMfaBackupAcknowledgementMilliseconds = 10'000;
// Discord's error code for a wrong MFA code.
inline constexpr u64 kLoginMfaInvalidCode = 60008;
// Discord's error codes for an MFA ticket that it no longer takes (MFA_INVALID_TICKET, MFA_INVALID_SESSION): the
// sign-in starts again. Any other refusal of an answer keeps the step and its ticket.
constexpr bool login_mfa_ticket_ended(u64 error_code) noexcept { return error_code == 60006 || error_code == 60009; }

// Login MFA is separate from protected-action MFA. This policy follows
// the official client's fixed login order and never exposes password as a login-MFA
// method.
u8 login_mfa_capability(UserAuthMfaType type) noexcept;
bool login_mfa_first_supported(u8 capabilities, UserAuthMfaType* type) noexcept;
u32 login_mfa_backup_acknowledgement_seconds(u64 now_ms, u64 ready_at_ms) noexcept;

// The methods the sign-in shows of the account's `capabilities`: all of them, but a security key that the system cannot
// use (`key_usable` false: Android, with no security-key ceremony) while the account has another method. A key that is
// the only method stays, so the sign-in can say why it cannot be used.
constexpr u8 login_mfa_offered(u8 capabilities, bool key_usable) noexcept {
    constexpr u8 key = static_cast<u8>(user_auth_mfa_capability_webauthn);
    return !key_usable && (capabilities & ~key) != 0 ? static_cast<u8>(capabilities & ~key) : capabilities;
}

// TOTP/SMS are six ASCII digits. Backup input is a printable-ASCII
// recovery-code field; hyphens and spaces (a code copied in its groups) are
// removed for the wire value. The bytes of the wire value, or 0 when the input
// is not a code of `type`.
u32 login_mfa_validate_code(UserAuthMfaType type, ConstSlice<u8> input) noexcept;
// Writes the wire value to `destination` (a secure buffer of at least kLoginMfaNormalizedCodeBytes); false, with nothing
// written, when the input is not a code of `type`.
bool login_mfa_prepare_code(UserAuthMfaType type, ConstSlice<u8> input, SecureBuffer* destination) noexcept;

}
