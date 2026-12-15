#include "mfa_verification.hpp"
#include "../chat/composer/text_form.hpp"
#include "../chat/composer/text_form_state.hpp"
#include "../shell/state.hpp"
#include "maicord/app/account/account_module_api.hpp"
#include "maicord/core/decimal.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/os_text.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "maicord/core/utf.hpp"
#include "maicord/platform/window/event.hpp"
#include "maicord/protocol/user/account_settings.hpp"

namespace maicord::app_detail {
namespace {
constexpr u64 kOwner = 0x4D41494D46415652ull; // "MAIMFAVR"
constexpr u32 kStatusBytes = 512;

// The methods the dialog offers, as /mfa/finish names them; it lists them in Discord's order (AccountMfaChallenge::
// order) and opens on the first.
constexpr u8 kChoiceMethods[]{kAccountMfaMethodPassword, kAccountAuthenticatorTotp, kAccountAuthenticatorSms,
                              kAccountMfaMethodBackup, kAccountAuthenticatorWebauthn};
constexpr Utf8View kChoiceLabels[]{utf8_literal("Password"), utf8_literal("Authenticator app"), utf8_literal("SMS code"),
                                   utf8_literal("Backup code"), utf8_literal("Security key")};
constexpr Utf8View kChoiceTypes[]{utf8_literal("password"), utf8_literal("totp"), utf8_literal("sms"),
                                  utf8_literal("backup"), utf8_literal("webauthn")};
constexpr u32 kChoices = sizeof(kChoiceMethods);

// The dialog: the password (a masked field) or a code, both with the methods to choose from, or a security key's PIN.
enum class Form : u8 { none, password, code, pin };
// The request waiting for the owner, then in flight.
enum class Pending : u8 { none, finish, sms };

struct Verification {
    MfaVerificationClient client;
    AccountMfaChallenge challenge;
    Utf8View choices[kChoices];
    u8 choice_methods[kChoices]; // index into the kChoice tables
    Utf8View type;               // the method of `secret`
    u64 revision, key_token;
    u32 choice_count, choice, secret_bytes, status_bytes, webauthn_bytes; // choice: the one the dialog shows
    Form form, next;          // the dialog shown, and the one that opens when it closes (advance)
    Pending waiting, sent;    // the request for the owner, and the one in flight
    bool shown, advance, closing, busy, ceremony;
    char secret[kAccountSettingsTextBytes]; // a security key's credential JSON is the longest entry
    char status[kStatusBytes];
    char webauthn[4096]; // the challenge's request options for a security key
    u32 structurals[8192];
};
Verification* g;
u64 g_serial; // the verification's dialogs
#if !defined(_WIN32)
u64 g_key_serial; // its security-key ceremonies
#endif

void wipe_secret() noexcept {
    secure_clear_bytes(g->secret, sizeof(g->secret));
    g->secret_bytes = 0;
}
void end_ceremony() noexcept {
#if !defined(_WIN32)
    if (g->ceremony) {
        webauthn_ceremony_release();
        g->ceremony = false;
    }
#endif
}
void release() noexcept {
    end_ceremony();
    secure_clear_bytes(g, sizeof(Verification));
    pages_release(g, sizeof(Verification));
    g = nullptr;
}
void set_status(Utf8View text) noexcept {
    const u32 bytes = minimum<u32>(text.bytes, kStatusBytes);
    if (text.data != g->status) copy_bytes(g->status, text.data, bytes);
    g->status_bytes = bytes;
    ++g->revision;
}
Utf8View ticket() noexcept { return {g->challenge.ticket, g->challenge.ticket_bytes}; }

TextFormOwnerKey form_key() noexcept { return {kOwner, g_serial, static_cast<u64>(g->form)}; }
bool form_valid(TextFormOwnerKey key) noexcept {
    return g && key.scope == kOwner && key.collection == g_serial && key.item == static_cast<u64>(g->form);
}
ApplicationTextFormProgress form_progress(TextFormOwnerKey) noexcept {
    ApplicationTextFormProgress progress{};
    progress.status = {g->status, g->status_bytes};
    progress.revision = g->revision;
    progress.editable = progress.can_accept = !g->busy && g->waiting == Pending::none;
    // A security key's ceremony waits on the dialog: closing it cancels the ceremony.
    progress.dismissible = !g->busy || g->ceremony;
    return progress;
}
// The entry the dialog took: the owner sends it at its next turn.
void take(Utf8View type, Utf8View secret) noexcept {
    wipe_secret();
    copy_bytes(g->secret, secret.data, minimum<u32>(secret.bytes, sizeof(g->secret)));
    g->secret_bytes = minimum<u32>(secret.bytes, sizeof(g->secret));
    g->type = type;
    g->waiting = Pending::finish;
    set_status({});
    g->client.wake();
}

void open(Form form) noexcept;
// The dialog that closed: one this verification closed to advance opens the next; one the user dismissed ends it.
void form_closed(TextFormOwnerKey key) noexcept {
    if (!form_valid(key)) return;
    g->shown = false;
    if (g->advance) {
        g->advance = false;
        open(g->next);
        return;
    }
    if (g->closing) return;
    const auto ended = g->client.ended;
    release();
    if (ended) ended();
}
// Shows `form` in place of the dialog showing (another method, a security key's PIN, then back), keeping the status
// line.
void switch_to(Form form) noexcept {
    g->busy = false;
    if (g->form == form && g->shown) return;
    if (!g->shown) {
        open(form);
        return;
    }
    g->next = form;
    g->advance = true;
    application_text_form_close(false, false);
}
// The dialog for choice `choice`: the masked field for the password, the code field for the others.
Form form_of(u32 choice) noexcept {
    return kChoiceMethods[g->choice_methods[choice]] == kAccountMfaMethodPassword ? Form::password : Form::code;
}

bool save_password(Utf8View text) noexcept {
    if (!text.bytes) set_status(utf8_literal("Enter your password."));
    else take(kChoiceTypes[0], text);
    return false;
}

#if defined(_WIN32)
// The OS prompt the loop waits in; the credential JSON goes to /mfa/finish.
void security_key() noexcept {
    auto* request = static_cast<WebAuthnMfaRequestOptions*>(pages_allocate(sizeof(WebAuthnMfaRequestOptions)));
    SecureBuffer credential{};
    WindowsWebAuthnResult result{0, 0, WindowsWebAuthnError::invalid_input};
    if (request && webauthn_mfa_decode_request({g->webauthn, g->webauthn_bytes}, {g->structurals, 8192}, 16, request)
                       .ok() &&
        secure_buffer_initialize(&credential, kAccountSettingsTextBytes).ok())
        result = windows_webauthn_authenticate(g_app.window, *request, &credential);
    if (result.ok())
        take(utf8_literal("webauthn"), {reinterpret_cast<const char*>(credential.data), credential.bytes});
    else
        set_status(security_key_failure_text(result.error == WindowsWebAuthnError::cancelled   ? SecurityKeyFailure::cancelled
                                             : result.error == WindowsWebAuthnError::timed_out ? SecurityKeyFailure::timed_out
                                                                                               : SecurityKeyFailure::generic,
                                             false));
    secure_buffer_release(&credential);
    if (request) {
        secure_clear_bytes(request, sizeof(*request));
        pages_release(request);
    }
}
#else
// The ceremony's worker: its wakes come back through application_mfa_verification_webauthn_progress.
void security_key() noexcept {
    auto* request = static_cast<WebAuthnMfaRequestOptions*>(pages_allocate(sizeof(WebAuthnMfaRequestOptions)));
    // Its tokens have the top two bits set: the account settings' registrations set the top one alone.
    const u64 token = (u64{3} << 62) | (++g_key_serial & ((u64{1} << 62) - 1));
    bool started = request &&
                   webauthn_mfa_decode_request({g->webauthn, g->webauthn_bytes}, {g->structurals, 8192}, 16, request)
                       .ok() &&
                   webauthn_ceremony_start(*request, {window_surface_native(g_app.window), wake_begin_webauthn}, token);
    if (request) {
        secure_clear_bytes(request, sizeof(*request));
        pages_release(request);
    }
    if (!started) {
        set_status(security_key_failure_text(
            webauthn_platform_available() ? SecurityKeyFailure::generic : SecurityKeyFailure::unavailable, false));
        return;
    }
    g->ceremony = true;
    g->key_token = token;
    g->busy = true;
    set_status(utf8_literal("Interact with your security key. You may need to tap your device or confirm a prompt."));
}
#endif

// Both dialogs save here: another method's choice opens its dialog when that is the other one (the password's field is
// masked, a code's is not), else the dialog's method takes its entry.
bool save_entry(TextFormOwnerKey key, Utf8View text, bool, u32 choice, u32) noexcept {
    if (!form_valid(key) || g->busy || g->waiting != Pending::none) return false;
    if (choice >= g->choice_count) {
        set_status(utf8_literal("Pick a way to verify."));
        return false;
    }
    g->choice = choice;
    if (form_of(choice) != g->form) {
        set_status({});
        switch_to(form_of(choice));
        return false;
    }
    const u32 method = g->choice_methods[choice];
    if (kChoiceMethods[method] == kAccountMfaMethodPassword) return save_password(text);
    if (kChoiceMethods[method] == kAccountAuthenticatorWebauthn) {
        security_key();
        return false;
    }
    // Digits and letters only: a code typed with spaces or dashes.
    char code[64];
    u32 bytes = 0;
    for (u32 i = 0; i < text.bytes && bytes < sizeof(code); ++i) {
        const char c = text.data[i];
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) code[bytes++] = c;
    }
    if (bytes) take(kChoiceTypes[method], {code, bytes});
    else if (kChoiceMethods[method] == kAccountAuthenticatorSms) {
        // SMS without a code yet: Discord sends one for the ticket.
        g->waiting = Pending::sms;
        set_status({});
        g->client.wake();
    } else set_status(utf8_literal("Enter the code."));
    secure_clear_bytes(code, sizeof(code));
    return false;
}
// The dialog of the one method on offer (no choices to list).
bool save_only(TextFormOwnerKey key, Utf8View text) noexcept { return save_entry(key, text, true, 0, 0); }

bool save_pin([[maybe_unused]] TextFormOwnerKey key, [[maybe_unused]] Utf8View text) noexcept {
#if !defined(_WIN32)
    if (!form_valid(key) || g->busy) return false;
    if (!webauthn_ceremony_submit_pin({reinterpret_cast<const u8*>(text.data), text.bytes})) {
        set_status(utf8_literal("Enter your security key's PIN: 4 to 63 characters."));
        return false;
    }
    g->busy = true;
    set_status(utf8_literal("Touch or tap your security key."));
#endif
    return false;
}

void open(Form form) noexcept {
    g->form = form;
    ApplicationTextFormRequest r{};
    r.owner = form_key();
    r.valid = form_valid;
    r.progress = form_progress;
    r.closed = form_closed;
    r.single_line = true;
    r.accept = utf8_literal("Continue");
    // The password's and the code's dialogs both list the methods (when there is more than one), with the dialog's own
    // chosen.
    if (form != Form::pin && g->choice_count > 1) {
        r.choices_label = utf8_literal("Check with");
        r.choices = {g->choices, g->choice_count};
        r.choice_start = g->choice + 1;
    }
    switch (form) {
    case Form::password:
        r.title = utf8_literal("Verify your account");
        r.context = utf8_literal("Discord wants your password before it does this. MaiCord sends it to Discord only.");
        r.label = utf8_literal("Password");
        r.secret = true;
        r.maximum_codepoints = kApplicationTextFormSecretCodepoints;
        r.maximum_bytes = 4 * kApplicationTextFormSecretCodepoints;
        break;
    case Form::pin:
        r.title = utf8_literal("Security Key PIN");
        r.context = utf8_literal("Type the PIN of your security key.");
        r.label = utf8_literal("PIN");
        r.secret = true;
        r.maximum_codepoints = 63;
        r.maximum_bytes = 63;
        r.save = save_pin;
        break;
    default:
        r.title = utf8_literal("Verify your account");
        r.context = utf8_literal("Discord wants a second check before it does this. Type the code of the chosen way.");
        r.placeholder = utf8_literal("Code");
        r.maximum_codepoints = 16;
        r.maximum_bytes = 64;
        break;
    }
    if (form != Form::pin) {
        if (r.choices.count) r.save_choices = save_entry;
        else r.save = save_only;
    }
    g->shown = application_text_form_open(r);
}
} // namespace

bool application_mfa_verification_begin(Utf8View body, Slice<u32> structurals,
                                         const MfaVerificationClient& client) noexcept {
    if (g || g_app.text_form || !client.wake) return false;
    g = commit_pages<Verification>();
    if (!g) return false;
    if (!account_settings_decode_mfa_challenge(body, structurals, &g->challenge, {g->webauthn, sizeof(g->webauthn)},
                                               &g->webauthn_bytes)) {
        release();
        return false;
    }
    g->client = client;
    // In Discord's order; the decoder lists each method of the challenge there.
    for (u32 n = 0; n < g->challenge.order_count; ++n) {
        const u8 bit = g->challenge.order[n];
        u32 i = 0;
        while (i < kChoices && kChoiceMethods[i] != bit) ++i;
        if (i == kChoices ||
            (bit == kAccountAuthenticatorWebauthn && (!webauthn_platform_available() || !g->webauthn_bytes)))
            continue;
        g->choices[g->choice_count] = kChoiceLabels[i];
        g->choice_methods[g->choice_count++] = static_cast<u8>(i);
    }
    if (!g->choice_count) {
        release();
        return false;
    }
    ++g_serial;
    open(form_of(0));
    if (!g->shown) {
        release();
        return false;
    }
    return true;
}

bool application_mfa_verification_ready() noexcept {
    return g && g->waiting != Pending::none && g->sent == Pending::none;
}

RestClientSubmitResult application_mfa_verification_submit(void* account, u64 request_id) noexcept {
    if (!application_mfa_verification_ready()) return {RestClientSubmitError::invalid_input};
    const bool sms = g->waiting == Pending::sms;
    const Utf8View texts[]{ticket(), g->type, {g->secret, g->secret_bytes}};
    AccountSettingsRequest request{};
    request.operation = sms ? AccountSettingsOperation::mfa_sms_send : AccountSettingsOperation::mfa_finish;
    request.texts = {texts, sms ? 1u : 3u};
    const RestClientSubmitResult result = account_module_account_settings(account, &request, request_id);
    if (result.error == RestClientSubmitError::busy)
        return result; // the entry waits for the next turn
    wipe_secret();
    if (result.ok()) {
        g->sent = g->waiting;
        g->busy = true;
        ++g->revision;
    } else set_status(utf8_literal("Couldn't reach Discord. Try again."));
    g->waiting = Pending::none;
    return result;
}

MfaVerificationOutcome application_mfa_verification_response(const RestClientResponse& response, Utf8View body,
                                                             Slice<u32> structurals, Slice<char> token,
                                                             u32* token_bytes) noexcept {
    if (!g) return MfaVerificationOutcome::ended;
    const Pending sent = g->sent;
    g->sent = Pending::none;
    g->busy = false;
    if (response.succeeded()) {
        if (sent == Pending::sms) {
            char phone[32];
            const u32 bytes =
                account_settings_decode_member(body, structurals, utf8_literal("phone"), {phone, sizeof(phone)});
            u32 at = 0;
            const auto put = [&](Utf8View text) noexcept {
                at += utf8_copy_truncated(g->status + at, kStatusBytes - at, text);
            };
            put(utf8_literal("Discord sent a message to "));
            put(bytes != ~0u && bytes ? Utf8View{phone, bytes} : utf8_literal("your phone"));
            put(utf8_literal(". Please enter the code you received."));
            set_status({g->status, at});
            return MfaVerificationOutcome::pending;
        }
        const u32 bytes = account_settings_decode_member(body, structurals, utf8_literal("token"), token);
        if (bytes != ~0u && bytes) {
            *token_bytes = bytes;
            application_mfa_verification_end();
            return MfaVerificationOutcome::verified;
        }
        set_status(utf8_literal("Discord didn't confirm it's you. Try again."));
        return MfaVerificationOutcome::pending;
    }
    // A wrong entry keeps the ticket: the dialog says why and asks again.
    char message[kStatusBytes];
    const u32 bytes =
        response.transport_ok() ? account_settings_error_message(body, structurals, {message, sizeof(message)}) : 0;
    set_status(bytes ? Utf8View{message, bytes} : utf8_literal("Couldn't confirm it's you. Try again."));
    return MfaVerificationOutcome::pending;
}

void application_mfa_verification_end() noexcept {
    if (!g) return;
    g->closing = true;
    g->advance = false;
    if (g->shown) application_text_form_cancel_owner(form_valid);
    if (g) release();
}

#if !defined(_WIN32)
bool application_mfa_verification_webauthn_progress(u64 token, u64 kind) noexcept {
    if (!g || !g->ceremony || token != g->key_token) return false;
    if (kind == kWebAuthnWakePin && webauthn_ceremony_state() == WebAuthnCeremonyState::need_pin) {
        char text[kStatusBytes];
        set_status(security_key_pin_status(webauthn_ceremony_pin_prompt(), {text, sizeof(text)}));
        switch_to(Form::pin);
    } else if (kind == kWebAuthnWakeDone && webauthn_ceremony_state() == WebAuthnCeremonyState::done) {
        SecureBuffer credential{};
        WebAuthnCeremonyResult ended{WebAuthnCeremonyError::failed, 0};
        if (secure_buffer_initialize(&credential, kAccountSettingsTextBytes).ok())
            ended = webauthn_ceremony_finish(&credential);
        webauthn_ceremony_release();
        g->ceremony = false;
        switch_to(Form::code);
        if (ended.ok())
            take(utf8_literal("webauthn"), {reinterpret_cast<const char*>(credential.data), credential.bytes});
        else set_status(security_key_failure_text(security_key_failure_of(ended.error), false));
        secure_buffer_release(&credential);
    }
    return true;
}

SecurityKeyFailure security_key_failure_of(WebAuthnCeremonyError error) noexcept {
    switch (error) {
    case WebAuthnCeremonyError::cancelled: return SecurityKeyFailure::cancelled;
    case WebAuthnCeremonyError::timed_out: return SecurityKeyFailure::timed_out;
    case WebAuthnCeremonyError::excluded: return SecurityKeyFailure::excluded;
    case WebAuthnCeremonyError::unsupported: return SecurityKeyFailure::unsupported;
    case WebAuthnCeremonyError::no_device: return SecurityKeyFailure::no_device;
    case WebAuthnCeremonyError::cannot_open: return SecurityKeyFailure::cannot_open;
    case WebAuthnCeremonyError::pin_blocked: return SecurityKeyFailure::pin_blocked;
    case WebAuthnCeremonyError::pin_not_set: return SecurityKeyFailure::pin_not_set;
    case WebAuthnCeremonyError::key_full: return SecurityKeyFailure::key_full;
    default: return SecurityKeyFailure::generic;
    }
}

Utf8View security_key_pin_status(const WebAuthnPinPrompt& prompt, Slice<char> output) noexcept {
    if (!prompt.wrong) return {};
    u32 at = 0;
    const auto put = [&](Utf8View text) noexcept {
        at += utf8_copy_truncated(output.data + at, static_cast<u32>(output.count) - at, text);
    };
    put(utf8_literal("Wrong PIN."));
    if (prompt.retries >= 0) {
        char count[16];
        put(utf8_literal(" "));
        put({count, decimal_write(count, static_cast<u64>(prompt.retries))});
        put(prompt.retries == 1 ? utf8_literal(" attempt left.") : utf8_literal(" attempts left."));
    }
    return {output.data, at};
}
#endif

Utf8View security_key_failure_text(SecurityKeyFailure failure, bool registering) noexcept {
    switch (failure) {
    case SecurityKeyFailure::unavailable:
        return MAICORD_OS_TEXT3("Security keys need libfido2, which isn't installed.",
                                "Security keys need libfido2, which isn't installed.",
                                "MaiCord can't use security keys on Android yet.");
    case SecurityKeyFailure::cancelled:
        return registering ? utf8_literal("Registration was cancelled.") : utf8_literal("Verification was cancelled.");
    case SecurityKeyFailure::timed_out:
        return utf8_literal("Your security key wasn't touched in time. Try again.");
    case SecurityKeyFailure::excluded:
        return utf8_literal("This security key is already registered to your account.");
    case SecurityKeyFailure::unsupported: return utf8_literal("This security key isn't supported.");
    case SecurityKeyFailure::no_device:
        return utf8_literal("No security key was found. Plug it in and try again.");
    case SecurityKeyFailure::cannot_open:
        return utf8_literal("Couldn't reach your security key. Check that you may access it.");
    case SecurityKeyFailure::pin_blocked: return utf8_literal("Your security key's PIN is blocked.");
    case SecurityKeyFailure::pin_not_set: return utf8_literal("Set a PIN on your security key first.");
    case SecurityKeyFailure::key_full:
        return utf8_literal("Your security key has no room for another credential.");
    default:
        return registering ? utf8_literal("Couldn't register your security key. Try again.")
                           : utf8_literal("Your security key wasn't verified. Try again or choose another method.");
    }
}
} // namespace maicord::app_detail
