#include "maicord/app/account/login/mfa_policy.hpp"
#include "maicord/core/ascii.hpp"

#include "maicord/core/memory.hpp"

namespace maicord {
namespace {

// The separators of a backup code as Discord shows it ("abcd-efgh") or as it is copied in groups: not sent.
constexpr bool backup_separator(u8 value) noexcept { return value == '-' || value == ' '; }

inline constexpr UserAuthMfaType kLoginMfaOrder[kLoginMfaMethodCount] = {
    UserAuthMfaType::webauthn,
    UserAuthMfaType::totp,
    UserAuthMfaType::backup,
    UserAuthMfaType::sms,
};

}

u8 login_mfa_capability(UserAuthMfaType type) noexcept {
    // Each type's capability is the bit at its position.
    static_assert(user_auth_mfa_capability_webauthn == 1u << static_cast<u32>(UserAuthMfaType::webauthn) &&
                  user_auth_mfa_capability_backup == 1u << static_cast<u32>(UserAuthMfaType::backup) &&
                  user_auth_mfa_capability_sms == 1u << static_cast<u32>(UserAuthMfaType::sms));
    return static_cast<u8>(1u << static_cast<u32>(type));
}

bool login_mfa_first_supported(u8 capabilities, UserAuthMfaType* type) noexcept {
    for (const UserAuthMfaType candidate : kLoginMfaOrder) {
        if ((capabilities & login_mfa_capability(candidate)) != 0) {
            *type = candidate;
            return true;
        }
    }
    return false;
}

u32 login_mfa_backup_acknowledgement_seconds(u64 now_ms, u64 ready_at_ms) noexcept {
    if (ready_at_ms == 0 || now_ms >= ready_at_ms) return 0;
    const u64 remaining = ready_at_ms - now_ms;
    return static_cast<u32>(minimum<u64>((remaining + 999) / 1'000, 10));
}

u32 login_mfa_validate_code(UserAuthMfaType type, ConstSlice<u8> input) noexcept {
    if (type == UserAuthMfaType::totp || type == UserAuthMfaType::sms) {
        if (input.count != kLoginMfaCodeDigits) return 0;
        for (u32 index = 0; index < input.count; ++index)
            if (!ascii_is_digit(input.data[index])) return 0;
        return input.count;
    }
    if (type != UserAuthMfaType::backup || input.count < kLoginMfaBackupMinimumCharacters ||
        input.count > kLoginMfaBackupMaximumCharacters)
        return 0;
    u32 normalized_bytes = 0;
    for (u32 index = 0; index < input.count; ++index) {
        const u8 value = input.data[index];
        if (value < 0x20u || value > 0x7Eu) return 0;
        normalized_bytes += !backup_separator(value);
    }
    return normalized_bytes;
}

bool login_mfa_prepare_code(UserAuthMfaType type, ConstSlice<u8> input, SecureBuffer* destination) noexcept {
    if (!login_mfa_validate_code(type, input)) return false;
    // Six digits hold no separator, so one copy serves every type.
    u32 output = 0;
    for (u32 index = 0; index < input.count; ++index)
        if (!backup_separator(input.data[index])) destination->data[output++] = input.data[index];
    destination->bytes = output;
    return true;
}

}
