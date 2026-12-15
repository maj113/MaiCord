#include "shell/state.hpp"
#include "../../../support/window_fixture.hpp"
#include "account/login/auth.hpp"
#include "../../../support/account_module_fake.hpp"
#include "account/login/browser_auth.hpp"
#include "maicord/platform/desktop/webauthn.hpp"
#include "maicord/app/account/account_paths.hpp"
#include "maicord/app/account/login/continuations.hpp"
#include "maicord/app/account/login/mfa_policy.hpp"
#include "maicord/core/time.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/protocol/auth/login_continuations.hpp"
#include "../../../support/test_check.hpp"
#include "maicord/core/win32_kernel.hpp"
#include "maicord/core/win32_user.hpp"
#include "maicord/platform/window/key.hpp"
#include "maicord/app/account/login/user_auth_coordinator.hpp"

namespace maicord::login_cancel_test {
using namespace app_detail;
struct Audit {
    SecureBuffer challenge;
    HANDLE event;
    u32 stops, pumps, challenge_copies, notifications, refreshes, releases, attachments, provider_calls;
    bool fail_stop, fail_release, cleared_before_stop, secrets_cleared_before_stop;
    bool allow_load;
    u32 recovery_submits;
    AccountLoginStatus recovery_response;
    u32 reset_submits, mfa_submits, ceremony_scenario;
    bool reset_null_retry;
    u32 phone_verify_submits, phone_resend_submits, phone_takes, phone_token_bytes;
    bool fail_take, joined_error, attach_success;
    u32 browser_starts, browser_copies, browser_launches;
    bool fail_browser_launch;
    AccountLoginStatus browser_response;
    bool scripted_mfa;
    bool logout_blocked, logout_host_owned, logout_on_browser_copy;
    u32 login_starts, module_loads, path_resolves, password_submits, remote_starts;
    u16 stop_http_status;
    u64 stop_retry_at_ms;
    SecureEdit* active_edit;
    char clipboard[64];
    u32 clipboard_bytes, clipboard_writes;
} audit{};
// Ctrl held for one key: the handler reads it through GetKeyState, which follows the thread's keyboard state.
bool control_key(u32 code) noexcept {
    BYTE prior[256]{};
    BYTE keys[256]{};
    keys[static_cast<u32>(key::ctrl)] = 0x80;
    if (!GetKeyboardState(prior) || !SetKeyboardState(keys)) return false;
    const bool handled = application_login_handle_key(code);
    SetKeyboardState(prior);
    return handled;
}
bool zeroed(const SecureBuffer& buffer) noexcept {
    if (buffer.bytes) return false;
    for (u32 i = 0; i < buffer.capacity; ++i) if (buffer.data[i]) return false;
    return true;
}
bool editors_clear() noexcept {
    return zeroed(g_app.login.login.storage) && zeroed(g_app.login.password.storage) &&
        zeroed(g_app.login.mfa.storage) && !g_app.login.login.anchor && !g_app.login.login.caret &&
        !g_app.login.password.anchor && !g_app.login.password.caret &&
        !g_app.login.mfa.anchor && !g_app.login.mfa.caret;
}
bool secrets_clear() noexcept {
    return zeroed(g_app.login.password.storage) && zeroed(g_app.login.mfa.storage) &&
        !g_app.login.password.anchor && !g_app.login.password.caret && !g_app.login.mfa.anchor && !g_app.login.mfa.caret;
}
AccountLoginStatus WINAPI stop(void** instance, u32 timeout) noexcept {
    ++audit.stops;
    audit.cleared_before_stop = editors_clear();
    audit.secrets_cleared_before_stop = secrets_clear();
    AccountLoginStatus result{};
    if (!instance || *instance != &audit || !timeout || audit.fail_stop) {
        result.error = AccountLoginError::stop;
        result.phase = AccountLoginPhase::failed;
        return result;
    }
    secure_buffer_clear(&audit.challenge);
    *instance = nullptr;
    result.phase = AccountLoginPhase::stopped;
    result.http_status = audit.stop_http_status;
    result.retry_at_ms = audit.stop_retry_at_ms;
    if (audit.joined_error) result.error = AccountLoginError::coordinator;
    return result;
}
AccountLoginStatus WINAPI pump(void*) noexcept {
    ++audit.pumps;
    if (audit.browser_starts) return audit.browser_response;
    if (audit.scripted_mfa || audit.recovery_submits || audit.reset_submits || audit.phone_verify_submits || audit.phone_resend_submits)
        return audit.recovery_response;
    AccountLoginStatus result{};
    result.phase = AccountLoginPhase::authenticated;
    result.profile_saved = true; // Queued success must never be adopted after Cancel.
    return result;
}
AccountLoginStatus WINAPI start(void** instance, const wchar_t*) noexcept {
    ++audit.login_starts;
    *instance = &audit;
    AccountLoginStatus result{}; result.phase = AccountLoginPhase::idle;
    return result;
}
AccountLoginStatus WINAPI password(void* instance, const SecureBuffer* identifier,
                                   const SecureBuffer* secret) noexcept {
    AccountLoginStatus result{};
    if (instance != &audit || !identifier || !identifier->data || !identifier->bytes || !secret ||
        !secret->data || !secret->bytes) {
        result.error = AccountLoginError::invalid_input;
        return result;
    }
    ++audit.password_submits;
    result.phase = AccountLoginPhase::password_pending;
    return result;
}
AccountLoginStatus WINAPI remote_start(void* instance) noexcept {
    AccountLoginStatus result{};
    if (instance != &audit) {
        result.error = AccountLoginError::invalid_input;
        return result;
    }
    ++audit.remote_starts;
    result.phase = AccountLoginPhase::remote_starting; return result;
}
AccountLoginStatus WINAPI recovery(void* instance, const SecureBuffer* identifier) noexcept {
    AccountLoginStatus result{};
    if (instance != &audit || !identifier || !identifier->data) {
        result.error = AccountLoginError::invalid_input; return result;
    }
    const auto written = user_auth_write_recovery_request(
        {reinterpret_cast<const char*>(identifier->data), identifier->bytes},
        {audit.challenge.data, audit.challenge.capacity});
    if (!written.ok()) { result.error = AccountLoginError::invalid_input; return result; }
    audit.challenge.bytes = written.bytes;
    ++audit.recovery_submits;
    result.phase = AccountLoginPhase::recovery_pending; result.request_id = audit.recovery_submits;
    result.generation = audit.recovery_submits;
    audit.recovery_response = result;
    return result;
}
HANDLE WINAPI notification(void*) noexcept { ++audit.notifications; return audit.event; }
AccountLoginStatus WINAPI browser_start(void* instance, u64 generation, u32 timeout) noexcept {
    AccountLoginStatus result{};
    if (instance != &audit || !generation || timeout != 120000 || !editors_clear()) {
        result.error = AccountLoginError::invalid_input; return result;
    }
    ++audit.browser_starts;
    result.phase = AccountLoginPhase::browser_starting; result.browser_generation = generation;
    result.browser_deadline_ms = clock_monotonic_milliseconds() + timeout;
    audit.browser_response = result;
    return result;
}
SecureBufferResult WINAPI browser_copy(void*, u64 generation, SecureBuffer* output) noexcept {
    ++audit.browser_copies;
    if (audit.logout_on_browser_copy) audit.logout_blocked = true;
    if (generation != audit.browser_response.browser_generation || audit.browser_response.phase != AccountLoginPhase::browser_waiting)
        return {0, 0, SecureBufferError::invalid_input};
    constexpr auto url = utf8_literal(
        "https://discord.com/"
        "login?redirect_to=%2Fhandoff%3Frpc%3D6463%26key%3D00000000-0000-4000-8000-000000000000");
    return secure_buffer_assign(output, {reinterpret_cast<const u8*>(url.data), url.bytes});
}
AccountLoginStatus WINAPI phone_verify(void* instance, const SecureBuffer* code) noexcept {
    AccountLoginStatus result{};
    if (instance != &audit || !code || !code->data || !login_phone_code_valid(
        {reinterpret_cast<const char*>(code->data), code->bytes})) {
        result.error = AccountLoginError::invalid_input; return result;
    }
    ++audit.phone_verify_submits;
    result.phase = AccountLoginPhase::phone_verify_pending; result.generation = 700;
    result.request_id = audit.phone_verify_submits; audit.recovery_response = result;
    return result;
}
AccountLoginStatus WINAPI phone_resend(void* instance) noexcept {
    AccountLoginStatus result{};
    if (instance != &audit) { result.error = AccountLoginError::invalid_input; return result; }
    ++audit.phone_resend_submits;
    result.phase = AccountLoginPhase::phone_resend_pending; result.generation = 700;
    result.request_id = audit.phone_resend_submits; audit.recovery_response = result;
    return result;
}
SecureBufferResult WINAPI phone_take(void* instance, u64 generation, SecureBuffer* output) noexcept {
    ++audit.phone_takes;
    if (instance != &audit || generation != 700 || audit.fail_take || !output || !output->data || output->bytes ||
        output->capacity < kLoginResetMaximumTokenBytes || audit.phone_token_bytes > audit.challenge.bytes)
        return {0, 0, SecureBufferError::invalid_input};
    const auto copied = secure_buffer_assign(output, {audit.challenge.data, audit.phone_token_bytes});
    if (copied.ok()) secure_buffer_clear(&audit.challenge);
    return copied;
}
AccountLoginStatus WINAPI reset(void* instance, const SecureBuffer* token, const SecureBuffer* password) noexcept {
    AccountLoginStatus result{};
    if (instance != &audit || !password || !password->data || (!token && !audit.reset_submits)) {
        result.error = AccountLoginError::invalid_input; return result;
    }
    if (token) {
        const auto written = user_auth_write_reset_password_request(
            {{reinterpret_cast<const char*>(token->data), token->bytes},
             {reinterpret_cast<const char*>(password->data), password->bytes}},
            {audit.challenge.data, audit.challenge.capacity});
        if (!written.ok()) { result.error = AccountLoginError::invalid_input; return result; }
        audit.challenge.bytes = written.bytes;
    } else audit.reset_null_retry = true;
    ++audit.reset_submits;
    result.phase = AccountLoginPhase::reset_pending; result.request_id = audit.reset_submits;
    result.generation = audit.reset_submits; audit.recovery_response = result;
    return result;
}
AccountLoginStatus WINAPI mfa(void* instance, const SecureBuffer* credential, UserAuthMfaType) noexcept {
    AccountLoginStatus result{};
    if (instance != &audit || !credential || !credential->data || !credential->bytes) {
        result.error = AccountLoginError::invalid_input; return result;
    }
    ++audit.mfa_submits;
    result.phase = g_app.login.reset_mode ? AccountLoginPhase::reset_mfa_pending : AccountLoginPhase::mfa_pending;
    return result;
}
SecureBufferResult WINAPI copy_challenge(void*, SecureBuffer* output) noexcept {
    ++audit.challenge_copies;
    if (audit.ceremony_scenario) {
        constexpr auto json = utf8_literal(R"({"publicKey":{"challenge":"AQIDBA","rpId":"discord.com","allowCredentials":[],"userVerification":"preferred"}})");
        return secure_buffer_assign(output, {reinterpret_cast<const u8*>(json.data), json.bytes});
    }
    return {0, 0, SecureBufferError::invalid_input};
}
void install_login_fake() noexcept {
    g_account_fake.login_stop = stop;
    g_account_fake.login_start = start;
    g_account_fake.login_submit_password = password;
    g_account_fake.login_start_remote_auth = remote_start;
    g_account_fake.login_start_reset = start;
    g_account_fake.login_start_browser = browser_start;
    g_account_fake.login_copy_browser_url = browser_copy;
    g_account_fake.login_submit_reset = reset;
    g_account_fake.login_submit_mfa = mfa;
    g_account_fake.login_submit_recovery = recovery;
    g_account_fake.login_submit_phone_verify = phone_verify;
    g_account_fake.login_submit_phone_resend = phone_resend;
    g_account_fake.login_take_phone_reset_token = phone_take;
    g_account_fake.login_pump = pump;
    g_account_fake.login_notification_handle = notification;
    g_account_fake.login_copy_webauthn_challenge = copy_challenge;
}
bool seed(bool remote) noexcept {
    audit.stops = audit.pumps = audit.challenge_copies = audit.notifications = 0;
    audit.refreshes = audit.releases = audit.attachments = audit.provider_calls = 0;
    audit.fail_stop = audit.fail_release = audit.cleared_before_stop = audit.secrets_cleared_before_stop = false;
    audit.allow_load = false; audit.recovery_submits = 0; audit.recovery_response = {};
    audit.reset_submits = audit.mfa_submits = audit.ceremony_scenario = 0; audit.reset_null_retry = false;
    audit.phone_verify_submits = audit.phone_resend_submits = audit.phone_takes = audit.phone_token_bytes = 0;
    audit.fail_take = audit.joined_error = audit.attach_success = false;
    audit.browser_starts = audit.browser_copies = audit.browser_launches = 0;
    audit.fail_browser_launch = false; audit.browser_response = {};
    audit.scripted_mfa = false;
    audit.logout_blocked = audit.logout_host_owned = audit.logout_on_browser_copy = false;
    audit.login_starts = audit.module_loads = audit.path_resolves = 0;
    audit.password_submits = audit.remote_starts = 0;
    audit.stop_http_status = 0;
    audit.stop_retry_at_ms = 0;
    g_app.login.auth_retry_at_ms = 0;
    g_app.login.auth_retry_time_unknown = false;
    g_app.login.browser_launch_epoch = 0;
    g_app.login.browser_return_to_qr = false;
    g_app.account = {};
    g_app.account.module = reinterpret_cast<HMODULE>(1); // Never passed to an OS loader.
    g_app.account.login_instance = &audit;
    install_login_fake();
    g_app.login.visible = g_app.login.initialized = true;
    g_app.login.reset_mode = g_app.login.reset_retry = false; g_app.login.webauthn_post_epoch = 0;
    g_app.login.status = remote ? LoginStatus::idle : LoginStatus::captcha_required;
    g_app.login.remote_status = remote ? LoginRemoteStatus::captcha_required : LoginRemoteStatus::idle;
    g_app.login.remote_active = remote;
    g_app.login.focus = LoginControl::back;
    g_app.login.pointer_selection = LoginControl::login;
    g_app.login.qr_ready = remote;
    g_app.login.remote_user[0] = 'x'; g_app.login.remote_user_bytes = 1;
    g_app.login.remote_restart_at_ms = 100;
    g_app.login.remote_retry_attempt = 3;
    g_app.login.sms_requested = g_app.login.sms_sending = g_app.login.sms_failed = true;
    g_app.login.mfa_capabilities = login_mfa_capability_all;
    g_app.login.mfa_type = UserAuthMfaType::webauthn;
    g_app.login.webauthn_attempted = true;
    g_app.login.backup_acknowledged = true;
    g_app.login.backup_acknowledgement_seconds = 7;
    g_app.login.backup_acknowledgement_at_ms = 1;
    secure_edit_clear(&g_app.login.login);
    secure_edit_clear(&g_app.login.password);
    secure_edit_clear(&g_app.login.mfa);
    constexpr char synthetic[] = "synthetic-test-only";
    const Utf8View value{synthetic, sizeof(synthetic) - 1};
    return secure_edit_insert_utf8(&g_app.login.login, value) == SecureEditResult::changed &&
        secure_edit_insert_utf8(&g_app.login.password, value) == SecureEditResult::changed &&
        secure_edit_insert_utf8(&g_app.login.mfa, value) == SecureEditResult::changed &&
        secure_buffer_assign(&audit.challenge,
            {reinterpret_cast<const u8*>(synthetic), sizeof(synthetic) - 1}).ok();
}
bool restored(bool browser_qr_restart = false) noexcept {
    return editors_clear() && g_app.login.status == LoginStatus::idle &&
        g_app.login.focus == LoginControl::login && !g_app.account.module && !g_app.account.login_instance &&
        !g_app.login.remote_active && !g_app.login.qr_ready &&
        (browser_qr_restart ? g_app.login.remote_restart_at_ms != 0 : !g_app.login.remote_restart_at_ms) &&
        (browser_qr_restart ? g_app.login.remote_retry_attempt == 1 : !g_app.login.remote_retry_attempt) && !g_app.login.remote_user_bytes &&
        g_app.login.remote_status == (browser_qr_restart ? LoginRemoteStatus::refreshing : LoginRemoteStatus::idle) && !g_app.login.sms_requested &&
        !g_app.login.sms_sending && !g_app.login.sms_failed && !g_app.login.mfa_capabilities &&
        !g_app.login.webauthn_attempted && !g_app.login.backup_acknowledged &&
        !g_app.login.backup_acknowledgement_seconds && !g_app.login.backup_acknowledgement_at_ms &&
        !g_app.login.reset_mode && !g_app.login.reset_retry &&
        g_app.login.pointer_selection == LoginControl::none;
}
bool restored_kept() noexcept {
    constexpr u32 identifier = sizeof("synthetic-test-only") - 1;
    const bool kept = secrets_clear() && g_app.login.login.storage.bytes == identifier &&
        g_app.login.focus == LoginControl::password;
    secure_edit_clear(&g_app.login.login);
    g_app.login.focus = LoginControl::login;
    return kept && restored();
}
void run_auth_cooldown() noexcept {
    check(seed(false), "auth cooldown: actual password rejection fixture seeds");
    audit.allow_load = audit.scripted_mfa = true;
    g_app.login.status = LoginStatus::submitting;
    audit.recovery_response.phase = AccountLoginPhase::rejected;
    audit.recovery_response.event = UserAuthCoordinatorEventKind::rejected;
    audit.recovery_response.http_status = 429;
    const u64 due = clock_monotonic_milliseconds() + 21'600'000;
    audit.recovery_response.retry_at_ms = due;
    check(application_login_pump() && !g_app.account.login_instance && audit.stops == 1 &&
              application_login_auth_deadline() == due && g_app.login.remote_restart_at_ms >= due,
          "auth cooldown: six-hour server floor survives terminal owner stop and bounds QR restart");
    const u32 password_bytes = g_app.login.password.storage.bytes;
    g_app.login.focus = LoginControl::password;
    bool blocked = true;
    for (u32 i = 0; i < 4; ++i) {
        blocked = blocked && application_login_handle_key(key::enter) &&
                  application_login_begin_remote_auth() && application_login_begin_browser_auth() &&
                  application_login_submit_mfa() &&
                  application_login_select_mfa(UserAuthMfaType::sms, true) &&
                  application_login_tick_auth_cooldown(due - 1);
    }
    check(blocked && !audit.password_submits && !audit.remote_starts && !audit.browser_starts &&
              !audit.mfa_submits && !audit.provider_calls && !audit.module_loads && !audit.path_resolves &&
              !audit.login_starts && g_app.login.password.storage.bytes == password_bytes &&
              application_login_auth_deadline() == due,
          "auth cooldown: repeated password MFA browser and QR attempts preserve secrets and start no owner "
          "before deadline");
    check(application_login_handle_key(key::escape) && editors_clear() &&
              g_app.login.status == LoginStatus::idle && !g_app.account.module &&
              application_login_auth_deadline() == due,
          "auth cooldown: Escape retires secrets and owner without shortening the server floor");
    check(secure_edit_insert_utf8(&g_app.login.login, utf8_literal("retry@example.com")) ==
                  SecureEditResult::changed &&
              secure_edit_insert_utf8(&g_app.login.password, utf8_literal("fresh-test-password")) ==
                  SecureEditResult::changed,
          "auth cooldown: explicit replacement credentials remain in existing locked editors");
    {
        // The password field never reaches the clipboard: copy and cut of a selected password write nothing.
        SecureEdit& password = g_app.login.password;
        audit.active_edit = &password;
        const u32 password_bytes = password.storage.bytes;
        check(password.password && secure_edit_select_all(&password) == SecureEditResult::changed && control_key('C') &&
                  control_key('X') && !audit.clipboard_writes && password.storage.bytes == password_bytes,
              "login copy: a password is never copied or cut");
        audit.active_edit = nullptr;
    }
    g_app.login.focus = LoginControl::password;
    check(application_login_handle_key(key::enter) && !audit.login_starts && !audit.password_submits,
          "auth cooldown: returning to ordinary login cannot bypass the retained actor floor");
    const u32 refreshes = audit.refreshes;
    check(application_login_tick_auth_cooldown(due) && !application_login_auth_deadline() &&
              audit.refreshes == refreshes + 1 && !audit.password_submits && !audit.login_starts &&
              application_login_tick_auth_cooldown(due) && audit.refreshes == refreshes + 1,
          "auth cooldown: exact expiry updates once without automatically replaying credentials");
    check(application_login_handle_key(key::enter, true) && !audit.password_submits && !audit.login_starts,
          "auth cooldown: a held Enter repeat after expiry cannot authorize a credential POST");
    check(application_login_handle_key(key::enter) && audit.password_submits == 1 &&
              audit.login_starts == 1 && g_app.login.status == LoginStatus::submitting &&
              zeroed(g_app.login.password.storage),
          "auth cooldown: only a fresh explicit action after expiry creates an owner and submits the new "
          "password");

    check(seed(false), "auth cooldown: reusable MFA rate-limit fixture seeds");
    audit.scripted_mfa = true;
    g_app.login.status = LoginStatus::submitting;
    g_app.login.mfa_type = UserAuthMfaType::totp;
    g_app.login.sms_sending = false;
    audit.recovery_response.phase = AccountLoginPhase::mfa_required;
    audit.recovery_response.event = UserAuthCoordinatorEventKind::rejected;
    audit.recovery_response.http_status = 429;
    audit.recovery_response.retry_at_ms = due;
    check(application_login_pump() && g_app.account.login_instance == &audit && !audit.stops &&
              zeroed(g_app.login.mfa.storage) && g_app.login.status == LoginStatus::mfa_required &&
              g_app.login.mfa_capabilities == login_mfa_capability_all,
          "auth cooldown: reusable MFA response retains its owner and methods while clearing the attempted "
          "answer");
    audit.recovery_response.retry_at_ms = due - 1'000;
    check(application_login_pump() && application_login_auth_deadline() == due,
          "auth cooldown: a shorter later response cannot reduce the maximum actor floor");
    check(secure_edit_insert_utf8(&g_app.login.mfa, utf8_literal("123456")) == SecureEditResult::changed &&
              application_login_submit_mfa() && !audit.mfa_submits &&
              application_login_tick_auth_cooldown(due) && !audit.mfa_submits && !audit.provider_calls &&
              application_login_submit_mfa() && audit.mfa_submits == 1 && !audit.password_submits,
          "auth cooldown: retained MFA waits, expiry performs no POST, and a fresh action submits only its "
          "new answer");

    for (u32 unknown = 0; unknown < 2; ++unknown) {
        check(seed(false), "auth cooldown: unpumped stop response fixture seeds");
        audit.allow_load = true;
        audit.stop_http_status = 429;
        audit.stop_retry_at_ms = unknown ? 0 : due;
        check(application_login_begin_browser_auth() && !audit.browser_starts && audit.stops == 1 &&
                  !g_app.account.login_instance && !audit.login_starts &&
                  g_app.login.auth_retry_at_ms == (unknown ? 0 : due) &&
                  g_app.login.auth_retry_time_unknown == (unknown != 0),
              "auth cooldown: method switch retains a joined worker's unpumped 429 before admitting a new "
              "owner");
        check(application_login_handle_key(key::escape) && editors_clear() &&
                  g_app.login.auth_retry_at_ms == (unknown ? 0 : due) &&
                  g_app.login.auth_retry_time_unknown == (unknown != 0),
              "auth cooldown: Back after raced stop keeps the floor while retiring the old attempt");
        if (unknown) {
            const u32 before = audit.refreshes;
            check(!application_login_auth_deadline() && application_login_auth_cooldown_active() &&
                      application_login_tick_auth_cooldown(~u64{0}) && audit.refreshes == before &&
                      application_login_begin_remote_auth() && !g_app.login.remote_restart_at_ms &&
                      application_login_begin_browser_auth() && !audit.browser_starts &&
                      !audit.remote_starts,
                  "auth cooldown: missing retry time waits across owner recreation without "
                  "wake loops or invented expiry");
            g_app.login.focus = LoginControl::submit;
            check(application_login_handle_key(key::enter, true) && g_app.login.auth_retry_time_unknown &&
                      !audit.password_submits && !audit.remote_starts,
                  "auth cooldown: held Enter cannot clear an unknown receipt");
            check(application_login_handle_key(key::enter) && !g_app.login.auth_retry_time_unknown &&
                      !application_login_auth_deadline() && !g_app.login.remote_restart_at_ms &&
                      !audit.password_submits && !audit.remote_starts && !audit.browser_starts,
                  "auth cooldown: explicit Resume retires paused state and refreshes without sending any request");
            check(secure_edit_insert_utf8(&g_app.login.login, utf8_literal("resume@example.com")) == SecureEditResult::changed &&
                      secure_edit_insert_utf8(&g_app.login.password, utf8_literal("fresh-resume-password")) == SecureEditResult::changed,
                  "auth cooldown: resumed login accepts a new explicit credential attempt");
            g_app.login.focus = LoginControl::password;
            check(application_login_handle_key(key::enter) && audit.password_submits == 1 && audit.login_starts == 1,
                  "auth cooldown: only a later fresh action submits after Resume");
        }
    }
    check(seed(false), "auth cooldown: mixed known and unknown receipts seed");
    g_app.account.login_status.http_status = 429;
    g_app.account.login_status.retry_at_ms = due;
    application_login_retain_auth_retry();
    g_app.account.login_status.retry_at_ms = 0;
    application_login_retain_auth_retry();
    g_app.login.focus = LoginControl::submit;
    audit.fail_stop = true;
    check(application_login_handle_key(key::enter) && g_app.account.stop_failed &&
              g_app.login.auth_retry_time_unknown && application_login_auth_deadline() == due,
          "auth cooldown: failed Resume join preserves unknown restriction and known future floor");
    audit.fail_stop = false;
    check(application_login_handle_key(key::escape) && !g_app.account.login_instance &&
              g_app.login.auth_retry_time_unknown && application_login_auth_deadline() == due,
          "auth cooldown: Back retry safely retires paused owner without clearing either receipt");
    g_app.login.focus = LoginControl::submit;
    check(application_login_handle_key(key::enter) && !g_app.login.auth_retry_time_unknown &&
              application_login_auth_deadline() == due && !g_app.login.remote_restart_at_ms &&
              !audit.password_submits && !audit.remote_starts && !audit.browser_starts,
          "auth cooldown: Resume clears only unknown restriction and cannot bypass a known server floor");
    check(application_login_tick_auth_cooldown(due) && !g_app.login.remote_restart_at_ms &&
              !audit.password_submits && !audit.remote_starts,
          "auth cooldown: known expiry after Resume does not automatically restart QR or credentials");
}

// A backup code's answer on the sign-in's MFA step: a wrong code, or one that got no reply or a server fault, keeps the
// step and its owner; only Discord's end of the ticket goes back to the first page, which says the step expired.
void run_mfa_outcomes() noexcept {
    struct Outcome {
        AccountLoginPhase phase;
        UserAuthCoordinatorEventKind event;
        u16 http_status;
        u64 error_code;
        LoginStatus status;
        LoginNotice notice;
    };
    constexpr Outcome outcomes[]{
        {AccountLoginPhase::mfa_required, UserAuthCoordinatorEventKind::rejected, 400, 60008,
         LoginStatus::mfa_code_rejected, LoginNotice::none},
        {AccountLoginPhase::mfa_required, UserAuthCoordinatorEventKind::transport_error, 0, 0,
         LoginStatus::mfa_code_rejected, LoginNotice::mfa_unchecked},
        {AccountLoginPhase::mfa_required, UserAuthCoordinatorEventKind::rejected, 503, 0,
         LoginStatus::mfa_code_rejected, LoginNotice::mfa_unchecked},
        {AccountLoginPhase::rejected, UserAuthCoordinatorEventKind::rejected, 400, 60006, LoginStatus::rejected,
         LoginNotice::mfa_expired},
    };
    for (const Outcome& outcome : outcomes) {
        check(seed(false), "MFA outcome: backup-code step fixture seeds");
        audit.scripted_mfa = true;
        g_app.login.status = LoginStatus::submitting;
        g_app.login.mfa_type = UserAuthMfaType::backup;
        g_app.login.sms_sending = false;
        audit.recovery_response.phase = outcome.phase;
        audit.recovery_response.event = outcome.event;
        audit.recovery_response.http_status = outcome.http_status;
        audit.recovery_response.error_code = outcome.error_code;
        const bool kept = outcome.phase == AccountLoginPhase::mfa_required;
        check(application_login_pump() && g_app.login.status == outcome.status &&
                  g_app.login.notice == outcome.notice && zeroed(g_app.login.mfa.storage) &&
                  (kept ? g_app.account.login_instance == &audit && !audit.stops &&
                              g_app.login.mfa_capabilities == login_mfa_capability_all
                        : !g_app.account.login_instance && audit.stops == 1 && !g_app.login.mfa_capabilities),
              "MFA outcome: only an ended ticket leaves the step, and the first page says it expired");
    }
}

void run() noexcept {
    const bool allocated = secure_edit_initialize(&g_app.login.login, kUserAuthMaximumLoginBytes, false) &&
        secure_edit_initialize(&g_app.login.password, 256, true) &&
        secure_edit_initialize(&g_app.login.mfa, 256, true) &&
        secure_buffer_initialize(&audit.challenge, 8192).ok();
    audit.event = CreateEventW(nullptr, TRUE, TRUE, nullptr);
    check(allocated && audit.event, "login cancel: locked test buffers/event initialized");
    if (!allocated || !audit.event) return;

    check(seed(false) && application_login_cancel_blocked() && restored_kept() && audit.stops == 1 &&
        audit.releases == 1 && audit.secrets_cleared_before_stop,
          "password CAPTCHA Back wipes secrets before stop, destroys challenge and keeps the typed "
          "identifier");
    check(application_login_pump() && !audit.pumps && !audit.attachments,
        "cancelled password owner cannot adopt a queued authenticated result");

    check(seed(true), "failed stop fixture seeded");
    audit.fail_stop = true;
    check(application_login_cancel_blocked() && secrets_clear() && audit.secrets_cleared_before_stop &&
        g_app.login.status == LoginStatus::cancelling && g_app.login.focus == LoginControl::back &&
        g_app.account.login_instance == &audit && g_app.account.stop_failed && !audit.releases &&
        audit.challenge.bytes != 0,
        "failed stop retains worker/challenge ownership and Back retry while local credentials are wiped");
    HANDLE handles[kAccountHostNotificationHandleCapacity]{};
    check(account_host_notification_handles(&g_app.account, handles) == 0 &&
        !audit.notifications && application_login_pump() && !audit.pumps && !audit.attachments,
        "failed stop quarantines already-signaled notification and queued login success");

    check(seed(false), "module release failure fixture seeded");
    audit.fail_release = true;
    check(application_login_cancel_blocked() && secrets_clear() && !g_app.account.login_instance &&
        g_app.account.module && g_app.login.status == LoginStatus::cancelling &&
        g_app.login.focus == LoginControl::back && audit.stops == 1 && audit.releases == 1,
        "module release failure retains cancelling rather than admitting a fresh login");
    check(application_login_pump() && !audit.pumps && !audit.attachments,
        "release-pending cancellation cannot adopt authentication results");
    audit.fail_release = false;
    // A rate-limited recovery keeps the server's deadline and sends nothing on its own.
    check(seed(false), "recovery rate-limit fixture seeds owner");
    g_app.login.status = LoginStatus::recovery_pending;
    secure_edit_clear(&g_app.login.login); secure_edit_clear(&g_app.login.password); secure_edit_clear(&g_app.login.mfa);
    audit.recovery_submits = 1;
    audit.recovery_response.phase = AccountLoginPhase::recovery_rate_limited;
    audit.recovery_response.event = UserAuthCoordinatorEventKind::recovery_rejected;
    audit.recovery_response.retry_at_ms = clock_monotonic_milliseconds() + 21'600'000;
    audit.recovery_response.http_status = 429;
    check(application_login_pump() && g_app.login.status == LoginStatus::recovery_rate_limited && !audit.attachments,
          "recovery 429: the pump shows the rate limit without attaching an account");
    {
        const auto due = g_app.account.login_status.retry_at_ms;
        check(application_login_recovery_deadline() == due && application_login_tick_recovery(due - 1) &&
            g_app.login.status == LoginStatus::recovery_rate_limited && audit.recovery_submits == 1,
            "native cooldown preserves authoritative long deadline before explicit retry becomes "
            "eligible");
        g_app.account.stop_failed = true;
        check(!application_login_recovery_deadline(), "native cooldown has no wake while owner is quarantined");
        g_app.account.stop_failed = false;
        check(application_login_tick_auth_cooldown(due) && application_login_tick_recovery(due) && g_app.login.status == LoginStatus::recovery_failed &&
            !application_login_recovery_deadline() && !g_app.account.login_status.retry_at_ms,
            "native exact cooldown expiry clears once without a zero-timeout wake loop");
    }
    check(seed(false), "recovery no-deadline rate-limit fixture seeds owner");
    g_app.login.status = LoginStatus::recovery_pending; audit.recovery_submits = 1;
    audit.recovery_response.phase = AccountLoginPhase::recovery_rate_limited;
    audit.recovery_response.http_status = 429;
    audit.recovery_response.event = UserAuthCoordinatorEventKind::recovery_rejected;
    check(application_login_pump() && g_app.login.status == LoginStatus::recovery_rate_limited &&
        !application_login_recovery_deadline() && application_login_tick_recovery(~u64{0}) &&
        application_login_submit_recovery() && audit.recovery_submits == 1 && !audit.attachments,
        "native 429 without authoritative deadline stays static and admits no automatic or Submit replay");
    check(application_login_cancel_blocked() && restored(), "native no-deadline rate-limit Back restores explicit login ownership");
    const UserAuthMfaType rate_methods[]{UserAuthMfaType::totp, UserAuthMfaType::backup,
        UserAuthMfaType::sms, UserAuthMfaType::webauthn, UserAuthMfaType::sms};
    for (u32 i = 0; i < 5; ++i) {
        check(seed(false), "retained reset MFA cooldown fixture seeds actual owner");
        g_app.login.reset_mode = true; g_app.login.status = LoginStatus::reset_mfa_pending;
        g_app.login.mfa_type = rate_methods[i];
        g_app.login.sms_requested = i == 2; g_app.login.sms_sending = i == 4; g_app.login.sms_failed = false;
        secure_edit_clear(&g_app.login.login); secure_edit_clear(&g_app.login.password); secure_edit_clear(&g_app.login.mfa);
        audit.reset_submits = 1;
        audit.recovery_response.phase = AccountLoginPhase::reset_rate_limited;
        audit.recovery_response.event = UserAuthCoordinatorEventKind::rejected;
        audit.recovery_response.http_status = 429;
        audit.recovery_response.retry_at_ms = clock_monotonic_milliseconds() + 100;
        const auto due = audit.recovery_response.retry_at_ms;
        check(application_login_pump() && g_app.login.status == LoginStatus::reset_rate_limited &&
            application_login_tick_reset(due - 1) && g_app.login.status == LoginStatus::reset_rate_limited,
            "all reset MFA methods and SMS send remain Back-only before authoritative cooldown expires");
        check(application_login_tick_auth_cooldown(due) && application_login_tick_reset(due) && !g_app.login.reset_retry &&
            g_app.login.status == (i == 3 ? LoginStatus::webauthn_failed : LoginStatus::mfa_required) &&
            g_app.login.mfa_type == rate_methods[i] && g_app.login.mfa_capabilities == login_mfa_capability_all &&
            !g_app.login.sms_sending && !g_app.login.webauthn_attempted && !audit.mfa_submits && audit.reset_submits == 1 &&
            (i != 2 || g_app.login.sms_requested) && (i != 4 || (!g_app.login.sms_requested && g_app.login.sms_failed)),
              "reset MFA cooldown restores exact retained chooser/key/SMS stage without new-password "
              "dispatch or automatic POST");
        audit.recovery_response.event = UserAuthCoordinatorEventKind::none;
        check(application_login_pump() && g_app.login.status == (i == 3 ? LoginStatus::webauthn_failed : LoginStatus::mfa_required) &&
            !application_login_reset_deadline() && !audit.mfa_submits && audit.reset_submits == 1,
              "idle coordinator rate snapshot cannot reblock an expired reset MFA cooldown or spin the "
              "wake scheduler");
        check(application_login_handle_key(key::escape) && restored(), "retained reset MFA cooldown Back securely restores login");
    }
    run_auth_cooldown();
    run_mfa_outcomes();
    secure_edit_release(&g_app.login.login);
    secure_edit_release(&g_app.login.password);
    secure_edit_release(&g_app.login.mfa);
    secure_buffer_release(&audit.challenge);
    CloseHandle(audit.event); audit.event = nullptr;
    g_app.account = {};
}
} // namespace maicord::login_cancel_test

namespace maicord::app_detail {
bool application_account_logout_blocked() noexcept { return login_cancel_test::audit.logout_blocked; }
bool application_account_logout_host_owned() noexcept { return login_cancel_test::audit.logout_host_owned; }
bool application_refresh_login_view() noexcept {
    ++login_cancel_test::audit.refreshes;
    return true;
}
void application_login_end_pointer_selection() noexcept {
    g_app.login.pointer_selection = LoginControl::none;
}
bool application_account_module_load() noexcept {
    ++login_cancel_test::audit.module_loads;
    if (login_cancel_test::audit.allow_load) {
        g_app.account.module = reinterpret_cast<HMODULE>(1);
        login_cancel_test::install_login_fake();
    }
    return login_cancel_test::audit.allow_load;
}
void application_account_module_release() noexcept {
    ++login_cancel_test::audit.releases;
    if (!login_cancel_test::audit.fail_release && !g_app.account.login_instance && !g_app.account.instance)
        g_app.account = {};
}
void application_account_attach_if_present() noexcept {
    ++login_cancel_test::audit.attachments;
    if (login_cancel_test::audit.attach_success) { g_app.account.instance = &login_cancel_test::audit; g_app.login.visible = false; }
}
SecureEdit* application_active_login_edit() noexcept {
    if (login_cancel_test::audit.active_edit) return login_cancel_test::audit.active_edit;
    return g_app.login.initialized && g_app.login.visible && login_phone_editable(g_app.login.status) &&
        g_app.login.focus == LoginControl::phone_code ? &g_app.login.mfa : nullptr;
}
bool application_login_paste() noexcept { return false; }
bool application_login_position_edit(LoginControl, i32, i32, bool) noexcept { return false; }
} // namespace maicord::app_detail

namespace maicord {
// The login copy and cut checks read what the key handler wrote; the user's own clipboard is never touched.
bool clipboard_write_utf8(const Utf8View& text) noexcept {
    auto& audit = login_cancel_test::audit;
    ++audit.clipboard_writes;
    audit.clipboard_bytes = minimum<u32>(static_cast<u32>(text.bytes), sizeof(audit.clipboard));
    copy_bytes(audit.clipboard, text.data, audit.clipboard_bytes);
    return true;
}
bool captcha_bridge_launch(Window, const SecureBuffer*) noexcept { return false; }
bool browser_sign_in_launch(Window, const SecureBuffer* url) noexcept {
    auto& audit = login_cancel_test::audit;
    ++audit.browser_launches;
    maicord::check(url && url->data && url->bytes && !app_detail::g_app.login.browser_launch_epoch,
        "browser UI: OS boundary receives locked transient URL after authorization is consumed");
    return !audit.fail_browser_launch;
}
AccountPathsResult account_paths_resolve(AccountPaths* paths) noexcept {
    ++login_cancel_test::audit.path_resolves;
    if (!paths) return {0, AccountPathsError::invalid_input};
    *paths = {}; paths->profile[0] = L'p'; return {};
}
AccountPathsResult account_paths_ensure_directories(const AccountPaths&) noexcept { return {}; }
WindowsWebAuthnResult windows_webauthn_authenticate(Window, const WebAuthnMfaRequestOptions&, SecureBuffer* output) noexcept {
    using namespace app_detail;
    auto& audit = login_cancel_test::audit;
    ++audit.provider_calls;
    constexpr char credential[] = "synthetic-native-assertion";
    secure_buffer_assign(output, {reinterpret_cast<const u8*>(credential), sizeof(credential) - 1});
    switch (audit.ceremony_scenario) {
    case 1: application_login_cancel_blocked(); break;
    case 2: audit.fail_stop = true; application_login_cancel_blocked(); break;
    case 3: g_app.account.login_instance = &audit.event; break;
    case 4: ++g_app.account.login_status.generation; break;
    case 5: g_app.login.mfa_type = UserAuthMfaType::totp; break;
    case 6: g_app.login.reset_mode = false; break;
    case 7: g_app.login.visible = false; break;
    case 8: g_app.login.status = LoginStatus::reset_failed; break;
    case 10: g_app.account.module = reinterpret_cast<HMODULE>(2); break;
    case 11: ++g_app.account.login_status.request_id; break;
    case 12: ++g_app.login.application_auth_epoch; break;
    case 13: audit.logout_blocked = true; break;
    case 14: audit.logout_host_owned = true; break;
    default: break;
    }
    WindowsWebAuthnResult result{};
    if (!audit.ceremony_scenario) result.error = WindowsWebAuthnError::unavailable;
    return result;
}
} // namespace maicord

extern "C" __declspec(noreturn) void WINAPI maicord_login_cancel_runtime_entry() noexcept {
    maicord::login_cancel_test::run();
    maicord::test_exit(maicord::g_failures, "application login cancel runtime");
}
