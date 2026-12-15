#include "remote_auth_login.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "../chat/messages/history.hpp"
#include "../guild/channel_overview.hpp"
#include "../settings/modal.hpp"
#include "../shell/state.hpp"
#include "account_access.hpp"
#include "mfa_verification.hpp"
#include "remote_auth_page.hpp"
#include "maicord/app/account/account_module_api.hpp"
#include "maicord/core/log.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/time.hpp"
#include "maicord/protocol/auth/remote_auth.hpp"

namespace maicord::app_detail {
namespace {
constexpr u64 kPageOwner = 0x4D41495152415554ull; // "MAIQRAUT"
constexpr UiPageKey kPage{kPageOwner, 1};
constexpr u64 kReadyDelayMs = 1000; // Log in takes a press a second after the question shows
constexpr u64 control_status = kRemoteAuthStatusControl;

using Phase = RemoteAuthStep;

struct Owner : SettingsDialog {
    RemoteAuthPage page;
    u64 account_scope, profile_id;
    Phase phase;
    RemoteAuthMobileStep step; // the queued or sent request
    bool queued, ready;
    bool mfa_request; // the request in flight is the MFA verification's /mfa/finish
    u64 request_id, retry_at, ready_at;
    u32 fingerprint_bytes, token_bytes, mfa_bytes;
    char fingerprint[kRemoteAuthMaximumScannedFingerprintBytes];
    char token[kRemoteAuthMaximumHandshakeBytes];
    char mfa[kRemoteAuthMobileMaximumMfaBytes]; // the verification's token for the finish it retries
};
Owner* owner;

bool connected() noexcept {
    return application_account_connected() && g_app.account.status.required_action == AccountRequirement::none;
}
bool scope_current() noexcept {
    return owner && application_account_available() && owner->account_scope == g_app.plugin_account_scope_serial &&
           owner->profile_id == g_app.account.status.profile_id;
}
bool busy() noexcept { return owner && (owner->queued || owner->request_id); }
// The handshake token and the MFA token go together: neither outlives the session they answer.
void forget_token() noexcept {
    secure_clear_bytes(owner->token, sizeof(owner->token));
    secure_clear_bytes(owner->mfa, sizeof(owner->mfa));
    owner->token_bytes = owner->mfa_bytes = 0;
}

bool project() noexcept {
    if (!owner || !owner->scene.active) return true;
    auto& p = *owner;
    remote_auth_page_project(p.phase, p.ready && connected(), &p.page);
    p.content.controls = {&p.page.control, 1};
    p.content.presentation = &p.page.presentation;
    p.content.footer = &p.page.footer;
    p.content.touch_hero = true;
    ++p.content.revision;
    return settings_modal_update(p);
}
bool repaint() noexcept { return settings_modal_present(project()); }

void queue(RemoteAuthMobileStep step) noexcept {
    owner->step = step;
    owner->queued = true;
    owner->retry_at = 0;
    pump_message_history();
}

// Cancel: the session's cancel goes out after the page closes, as Discord's app posts it and leaves.
void cancel() noexcept {
    if (owner->token_bytes && !owner->request_id) queue(RemoteAuthMobileStep::cancel);
    application_remote_auth_close();
}

// The MFA verification Discord asked for before it finishes: what the user entered goes at the next turn, and a
// dismissed dialog returns to the question.
void mfa_wake() noexcept { pump_message_history(); }
void mfa_ended() noexcept {
    if (!owner || !owner->scene.active || owner->phase != Phase::finishing) return;
    owner->phase = Phase::confirm;
    repaint();
}
constexpr MfaVerificationClient kMfaClient{mfa_wake, mfa_ended};

void activate(SettingsLayer*, const SettingsLayerActivation& activation) noexcept {
    if (!owner) return;
    auto& p = *owner;
    switch (activation.value.target.kind) {
    case UiSettingsTargetKind::close:
        application_remote_auth_close();
        return;
    case UiSettingsTargetKind::reset:
        if (p.phase == Phase::confirm) cancel();
        return;
    case UiSettingsTargetKind::save:
        // The question's Log in finishes the login; a result's button closes the page.
        if (remote_auth_step_result(p.phase)) application_remote_auth_close();
        else if (p.page.footer.can_save) {
            p.phase = Phase::finishing;
            queue(RemoteAuthMobileStep::finish);
            repaint();
        }
        return;
    default: return;
    }
}
constexpr SettingsLayerHooks kHooks{settings_hook_editor_none,
                                    settings_hook_edited_none,
                                    activate,
                                    settings_hook_ignore_choice,
                                    settings_hook_close<application_remote_auth_close>,
                                    settings_hook<repaint>,
                                    nullptr,
                                    settings_hook_not_editable};
} // namespace

bool application_remote_auth_open(Utf8View fingerprint) noexcept {
    if (!fingerprint.bytes || fingerprint.bytes > kRemoteAuthMaximumScannedFingerprintBytes ||
        !application_account_available() || !g_app.renderer_ready || g_app.text_form ||
        application_channel_overview_active() || busy())
        return false;
    if (!owner) owner = settings_modal_allocate<Owner>(kHooks);
    if (!owner) return false;
    settings_modal_yield();
    auto& p = *owner;
    p.account_scope = g_app.plugin_account_scope_serial;
    p.profile_id = g_app.account.status.profile_id;
    p.phase = Phase::loading;
    p.ready = false;
    copy_bytes(p.fingerprint, fingerprint.data, fingerprint.bytes);
    p.fingerprint_bytes = fingerprint.bytes;
    forget_token();
    if (settings_dialog_begin(p, kPage, kRemoteAuthPageTitle) &&
        settings_dialog_show(p, kPage, control_status, false, project)) {
        queue(RemoteAuthMobileStep::session);
        if (repaint()) return true;
    }
    application_remote_auth_close(false);
    return false;
}

bool application_remote_auth_active() noexcept { return owner && owner->scene.active; }

void application_remote_auth_close(bool restore_focus) noexcept {
    if (!owner || !owner->scene.active) return;
    settings_modal_suspend(*owner);
    application_mfa_verification_end();
    // A queued session or finish is dropped (a cancel still goes); one in flight finishes and is discarded.
    if (owner->queued && owner->step != RemoteAuthMobileStep::cancel) owner->queued = false;
    if (!owner->queued) forget_token();
    settings_modal_close(*owner, restore_focus && application_account_available());
}

void application_remote_auth_release() noexcept {
    application_remote_auth_close(false);
    if (!owner) return;
    forget_token();
    settings_modal_free(owner);
}

bool application_remote_auth_synchronize() noexcept {
    if (!owner || !owner->scene.active) return true;
    auto& p = *owner;
    if (!scope_current()) {
        application_remote_auth_close(false);
        return true;
    }
    if (p.phase == Phase::confirm && !p.ready && clock_monotonic_milliseconds() >= p.ready_at) {
        p.ready = true;
        return repaint();
    }
    return settings_modal_refresh(p);
}

SettingsLayer* application_remote_auth_settings_layer() noexcept { return owner ? &owner->layer : nullptr; }

u64 application_remote_auth_next_wake() noexcept {
    if (!owner || !(owner->queued || application_mfa_verification_ready()) || owner->request_id ||
        g_app.details_request_owner != MessageHistoryRequestOwner::none)
        return 0;
    return owner->retry_at ? owner->retry_at : 1;
}

u64 application_remote_auth_caret_wake() noexcept {
    if (!application_remote_auth_active()) return 0;
    const u64 layer = settings_layer_next_wake(owner->layer);
    const u64 ready = owner->phase == Phase::confirm && !owner->ready ? owner->ready_at : 0;
    return layer && ready ? minimum(layer, ready) : layer ? layer : ready;
}

bool application_remote_auth_submit(u64 now) noexcept {
    const bool verify = owner && owner->scene.active && application_mfa_verification_ready();
    if (!owner || !(owner->queued || verify) || owner->request_id || owner->retry_at > now ||
        g_app.details_request_owner != MessageHistoryRequestOwner::none || !connected() || !scope_current())
        return false;
    auto& p = *owner;
    const u64 id = application_next_request_id();
    if (verify) {
        // The password or code the user entered, to /mfa/finish; the finish then goes again with its token.
        const auto result = application_mfa_verification_submit(g_app.account.instance, id);
        if (submit_busy(result, p.retry_at, now, 100) || !result.ok()) return false;
        p.mfa_request = true;
    } else {
        const bool session = p.step == RemoteAuthMobileStep::session;
        const RemoteAuthMobileRequest request{p.step,
                                              session ? Utf8View{p.fingerprint, p.fingerprint_bytes}
                                                      : Utf8View{p.token, p.token_bytes},
                                              p.step == RemoteAuthMobileStep::finish ? Utf8View{p.mfa, p.mfa_bytes}
                                                                                     : Utf8View{}};
        const auto result = account_module_remote_auth(g_app.account.instance, &request, id);
        if (submit_busy(result, p.retry_at, now, 100)) return false;
        p.queued = false;
        if (p.step == RemoteAuthMobileStep::cancel) forget_token();
        if (!result.ok()) {
            if (p.step != RemoteAuthMobileStep::cancel && p.scene.active) {
                p.phase = Phase::failed;
                forget_token();
                repaint();
            }
            return false;
        }
        p.mfa_request = false;
    }
    p.request_id = id;
    g_app.details_request_owner = MessageHistoryRequestOwner::channel_overview;
    g_app.details_request_id = id;
    return true;
}

bool application_remote_auth_owns_response(u64 request_id) noexcept {
    return owner && request_id && owner->request_id == request_id;
}

// A refused session shows that the device was not found, as in Discord's app. A refused finish asks for MFA
// verification first when Discord wants it (code 60003, also on an account without MFA: its password), then goes again
// with the verification's token; a finish refused otherwise names the device only when Discord does not know it (404).
bool application_remote_auth_response(const RestClientResponse& response, Utf8View body) noexcept {
    if (!application_remote_auth_owns_response(response.request_id)) return true;
    auto& p = *owner;
    p.request_id = 0;
    const bool verification = p.mfa_request;
    p.mfa_request = false;
    if (p.step == RemoteAuthMobileStep::cancel || !p.scene.active || !scope_current()) {
        if (!p.queued) forget_token();
        return true;
    }
    const Slice<u32> structurals{g_app.account_ui->message_history_page_structurals, 256};
    if (verification) {
        u32 bytes = 0;
        const MfaVerificationOutcome outcome =
            application_mfa_verification_response(response, body, structurals, {p.mfa, sizeof(p.mfa)}, &bytes);
        if (outcome == MfaVerificationOutcome::verified) {
            p.mfa_bytes = bytes;
            queue(RemoteAuthMobileStep::finish);
        } else if (outcome == MfaVerificationOutcome::ended) {
            p.phase = Phase::failed;
            forget_token();
        }
        return repaint();
    }
    bool ok = response.succeeded();
    if (p.step == RemoteAuthMobileStep::session) {
        u32 bytes = 0;
        ok = ok && remote_auth_decode_handshake(body, structurals, 8, {p.token, sizeof(p.token)}, &bytes).ok();
        p.token_bytes = ok ? bytes : 0;
        p.phase = ok ? Phase::confirm : Phase::not_found;
        p.ready = false;
        p.ready_at = clock_monotonic_milliseconds() + kReadyDelayMs;
    } else if (!ok && !p.mfa_bytes && mfa_verification_requested(response) &&
               application_mfa_verification_begin(body, structurals, kMfaClient)) {
        // The question stays with Log in saving while the verification's dialog asks.
        return repaint();
    } else {
        p.phase = ok ? Phase::succeeded : response.status_code == 404 ? Phase::not_found : Phase::failed;
        forget_token();
    }
    if (!ok)
        log_u64(LogLevel::warning, "remote_auth",
                p.step == RemoteAuthMobileStep::session ? "session_status" : "finish_status", response.status_code);
    return repaint();
}
} // namespace maicord::app_detail
#endif
