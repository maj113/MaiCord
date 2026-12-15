// The desktop services Android gets only through the Java adapter, which do not exist in this release yet. Each reports
// unavailable, as a Linux desktop without the matching portal or library does:
//   - the eyedropper: no screen colour pick for an app
//   - security keys and passkeys (Credential Manager answers in a callback): no WebAuthn ceremony, so sign-in offers
//     the other second factors
#include "maicord/platform/desktop/screen_color.hpp"
#include "maicord/platform/desktop/webauthn.hpp"

namespace maicord {

bool screen_color_pick_start(void (*)() noexcept) noexcept { return false; }

ScreenColorState screen_color_pick_state(u32*) noexcept { return ScreenColorState::idle; }

void screen_color_pick_end() noexcept {}

bool webauthn_platform_available() noexcept { return false; }

bool webauthn_ceremony_start(const WebAuthnMfaRequestOptions&, const Waker&, u64) noexcept { return false; }

bool webauthn_ceremony_start_creation(const WebAuthnMfaCreationOptions&, const Waker&, u64) noexcept {
    return false;
}

WebAuthnCeremonyState webauthn_ceremony_state() noexcept { return WebAuthnCeremonyState::idle; }

WebAuthnPinPrompt webauthn_ceremony_pin_prompt() noexcept { return {false, -1}; }

bool webauthn_ceremony_submit_pin(ConstSlice<u8>) noexcept { return false; }

void webauthn_ceremony_cancel() noexcept {}

WebAuthnCeremonyResult webauthn_ceremony_finish(SecureBuffer*) noexcept {
    return {WebAuthnCeremonyError::failed, 0};
}

void webauthn_ceremony_release() noexcept {}

} // namespace maicord
