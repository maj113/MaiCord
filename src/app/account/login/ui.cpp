#include "ui.hpp"
#include "../../shell/content_point.hpp"
#include "input.hpp"
#include "../../chat/composer/text_input.hpp"
#include "geometry.hpp"
#include "auth.hpp"

#include "../../shell/state.hpp"
#include "../../shell/window_state.hpp"

#include "maicord/app/account/login/mfa_policy.hpp"
#include "maicord/core/log_event.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/os_text.hpp"
#include "maicord/core/win32_kernel.hpp"
#include "maicord/platform/desktop/webauthn.hpp"
#include "maicord/platform/window/key.hpp"
#include "maicord/platform/window/window.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/ui/theme/styles.hpp"
#endif
#if defined(__ANDROID__)
#include "../../shell/surface_motion.hpp"
#include "maicord/ui/theme/touch_table.hpp"
#endif

namespace maicord::app_detail {

namespace {

inline SecureTextInputScope active_input_scope(const Application& application, const SecureEdit* edit) noexcept {
    if (edit == &application.login.login) return SecureTextInputScope::login_name;
    if (edit == &application.login.mfa) return SecureTextInputScope::digits;
    return SecureTextInputScope::text;
}

bool text_store_geometry(void*, SecureTextStoreGeometry* geometry) noexcept {
    Application& application = g_app;
    const SecureEdit* edit = application_active_login_edit();
    if (!edit || !application.window || !application.renderer_ready ||
        application.renderer.dpi == 0)
        return false;
    const LoginElement element =
        edit == &application.login.login ? LoginElement::login_field : LoginElement::password_field;
    const UiRect logical = login_scene_content_rectangle(application.login_scene, element);
    if (!ui_rect_has_area(logical)) return false;
    const float scale = static_cast<float>(application.renderer.dpi) / 96.0f;
    const i32 caption = static_cast<i32>(application.renderer.caption_height);
    const WindowMetrics client = window_metrics(application.window);
    geometry->text = {static_cast<i32>(logical.left * scale + 0.5f), caption + static_cast<i32>(logical.top * scale + 0.5f),
                      static_cast<i32>(logical.right * scale + 0.5f),
                      caption + static_cast<i32>(logical.bottom * scale + 0.5f)};
    geometry->window = {0, caption, static_cast<i32>(client.width_px), static_cast<i32>(client.height_px)};
    return true;
}

bool text_store_point(void*, SecureTextPoint client, bool round, u32* position, bool* inside) noexcept {
    const auto* edit = application_active_login_edit();
    if (!edit || edit->password || !g_app.renderer.dpi) return false;
    POINT point{client.x, client.y};
    application_client_to_content(&point);
    char visible[48*4];
    u32 bytes = 0, relative = 0, first = 0;
    SecureEditRenderWindow window{};
    const auto& layout = g_app.renderer.login_edit;
    const float scale = 96.0f / g_app.renderer.dpi;
    if (login_phone_mode(g_app.login.status)) {
        const auto* node = login_scene_element(g_app.login_scene, LoginElement::password_field);
        if (!node || !login_phone_point_position(node->content_rectangle,
            point.x * scale, point.y * scale, round, position, inside)) return false;
        const auto clip = node->clip_rectangle;
        *inside = *inside && point.x * scale >= clip.left && point.x * scale <= clip.right &&
            point.y * scale >= clip.top && point.y * scale <= clip.bottom;
        return true;
    }
    const bool valid = secure_edit_render_window(*edit, 48, {visible, sizeof(visible)}, &bytes, &window) ==
            SecureEditResult::unchanged &&
        layout.text_signature == text_edit_signature({visible, bytes}) &&
        text_edit_layout_point_geometry(layout, point.x*scale, point.y*scale, round, &relative, inside) &&
        utf8_utf16_position_for_codepoint(
            {reinterpret_cast<const char*>(edit->storage.data), edit->storage.bytes}, window.first_codepoint, &first);
    secure_clear_bytes(visible, sizeof(visible));
    if (valid) *position = first + relative;
    return valid;
}

bool text_store_range(void*, u32 first, u32 last, SecureTextRect* output, bool* clipped) noexcept {
    const auto* edit = application_active_login_edit();
    POINT origin{};
    application_content_to_client(&origin);
    if (!edit || !g_app.renderer_ready) return false;
    if (application_window_minimized()) {
        reset_value(output); *clipped = true; return true;
    }
    const LoginElement element = edit == &g_app.login.login ?
        LoginElement::login_field : LoginElement::password_field;
    if (login_phone_mode(g_app.login.status)) {
        const auto* node = login_scene_element(g_app.login_scene, element);
        return node && application_phone_range_geometry(*edit, node->content_rectangle, g_app.renderer.dpi,
            origin, first, last, output, clipped, &node->clip_rectangle);
    }
    return application_login_range_geometry(*edit, g_app.renderer.login_edit,
        login_scene_content_rectangle(g_app.login_scene, element), g_app.renderer.dpi,
        origin, first, last, output, clipped);
}

void text_store_changed(void*) noexcept {
    Application& application = g_app;
    const bool code_edit = application_active_login_edit() == &application.login.mfa;
    const bool phone = code_edit && login_phone_editable(application.login.status);
    if (code_edit) application_login_code_edited(&application.login.status);
    if (!application_refresh_login_view()) {
        log_write(LogLevel::error, "ui", "login_text_refresh_failed");
        if (application.window) application_request_frame();
    }
    if (phone) application_login_post_phone_verify();
}

}

void application_login_post_phone_verify() noexcept {
    LoginRuntime& login = g_app.login;
    if (application_phone_tsf_mutation_stamp() != static_cast<u64>(login.mfa.revision) + 1 ||
        !login_phone_code_valid({reinterpret_cast<const char*>(login.mfa.storage.data), login.mfa.storage.bytes}))
        return;
    SecureTextComposition composition{};
    if (secure_text_store_composition(login.text_store, &composition) && !composition.active &&
        window_post({window_surface_native(g_app.window), wake_phone_verify}, login.application_auth_epoch,
                    login.mfa.revision))
        application_phone_tsf_mutation_stamp() = 0;
}

namespace {
bool g_login_view_suspended;
}

bool application_login_view_suspend(bool suspended) noexcept {
    if (g_login_view_suspended == suspended) return true;
    g_login_view_suspended = suspended;
    if (!suspended) return application_synchronize_login_view();
    secure_text_store_set_window_focus(&g_app.login.text_store, false);
    return !g_app.renderer_ready ||
           renderer_set_login_view(&g_app.renderer, nullptr, LoginView{}, application_theme());
}

void application_login_view_state(LoginView* view) noexcept {
    const LoginRuntime& login = g_app.login;
    const bool phone = login_phone_mode(login.status);
    // The method list, its selection and the code field exist only on the multi-factor and security-key screens.
    const bool mfa_presented = application_login_mfa_edit_shown(login.status) || login.status == LoginStatus::mfa_backup_acknowledgement ||
                               login.status == LoginStatus::webauthn_required ||
                               login.status == LoginStatus::webauthn_failed;
    view->remote_user = phone ? Utf8View{} : Utf8View{login.remote_user, login.remote_user_bytes};
    view->focus = login.focus;
    view->status = login.status;
    view->mfa_capabilities = mfa_presented ? login.mfa_capabilities : static_cast<u8>(0);
#if defined(__ANDROID__)
    // The phone has no security-key ceremony: it shows a key only when it is the account's sole method.
    view->mfa_capabilities = login_mfa_offered(view->mfa_capabilities, webauthn_platform_available());
    view->mfa_list = mfa_presented && login.mfa_list;
    view->mfa_choice = view->mfa_list ? login_mfa_capability(login.mfa_choice) : static_cast<u8>(0);
    view->mfa_choice_from = view->mfa_list ? login.mfa_choice_from : static_cast<u8>(0);
    view->mfa_choice_motion = login.mfa_choice_from ? login.mfa_choice_motion.value : 1.0f;
#endif
    view->selected_mfa_capability = mfa_presented ? login_mfa_capability(login.mfa_type) : static_cast<u8>(0);
    view->backup_acknowledgement_seconds = phone ? static_cast<u8>(0) : login.backup_acknowledgement_seconds;
    view->sms_sending = !phone && login.sms_sending;
    view->sms_sent = !phone && login.sms_requested;
    view->sms_failed = !phone && login.sms_failed;
    view->visible = login.visible;
    view->remote_status = phone ? LoginRemoteStatus::idle : login.remote_status;
    view->reset_mode = login.reset_mode;
    view->captcha_status = login.captcha_status;
    view->password_revealed = login.password_revealed;
    view->auth_rate_limited = application_login_auth_cooldown_active();
    view->auth_retry_time_unknown = login.auth_retry_time_unknown;
    view->account_suspended = login.account_suspended;
    view->caps_lock = application_active_login_edit() == &login.password && window_toggle_state(key::caps_lock);
#if !defined(_WIN32)
    view->security_key = login.security_key;
    if (login.security_key_pin && !phone) view->selected_mfa_capability = login_mfa_capability_webauthn;
#endif
}

bool application_synchronize_login_view() noexcept {
    Application& application = g_app;
    if (!application.login.initialized || !application.renderer_ready || g_login_view_suspended)
        return true;
    if (application_login_auth_cooldown_active()) {
        const LoginRuntime& login = application.login;
        const bool resume = login_auth_retry_resume(login.status, login.captcha_status, login.auth_retry_time_unknown);
        const bool back = login_requires_back(login.status, login.remote_status) || login.reset_mode ||
                          login_phone_mode(login.status) || login_recovery_mode(login.status);
        if (!(resume && application.login.focus == LoginControl::submit) &&
            !(back && application.login.focus == LoginControl::back))
            application.login.focus = resume ? LoginControl::submit : back ? LoginControl::back : LoginControl::none;
    }
    const bool phone = login_phone_mode(application.login.status);
    if (phone && !application_phone_materialize(&application.login.mfa)) return false;
    if (!phone || !login_phone_editable(application.login.status)) application_phone_tsf_mutation_stamp() = 0;
    if (!phone && !application_login_prepare_identifier()) return false;
    constexpr u32 kVisibleEditCodepoints = 48;
    char login_display[kVisibleEditCodepoints * 4];
    char secret_display[kVisibleEditCodepoints * 4];
    u32 login_display_bytes = 0;
    u32 secret_display_bytes = 0;
    SecureEditRenderWindow login_window{};
    SecureEditRenderWindow secret_window{};
    const bool mfa_edit = application_login_mfa_edit_shown(application.login.status);
    LoginView view{};
    application_login_view_state(&view);
    // Reveal is an explicit per-field choice; any other state re-masks it.
    const bool password_revealed = application.login.password_revealed && !phone && !mfa_edit &&
                                   login_view_password_reveal_available(view);
    application.login.password_revealed = password_revealed;
    view.password_revealed = password_revealed;
    application.login.password.password = !password_revealed;
    const SecureEdit& active_secret = phone || mfa_edit ? application.login.mfa : application.login.password;
    const SecureEditResult rendered_login =
        phone ? SecureEditResult::unchanged : secure_edit_render_window(application.login.login, kVisibleEditCodepoints,
                                  Slice<char>{login_display, static_cast<u32>(sizeof(login_display))},
                                  &login_display_bytes, &login_window);
    const SecureEditResult rendered_secret =
        secure_edit_render_window(active_secret, kVisibleEditCodepoints,
                                  Slice<char>{secret_display, static_cast<u32>(sizeof(secret_display))},
                                  &secret_display_bytes, &secret_window);
    if (rendered_login != SecureEditResult::unchanged || rendered_secret != SecureEditResult::unchanged) {
        secure_clear_bytes(login_display, sizeof(login_display));
        secure_clear_bytes(secret_display, sizeof(secret_display));
        return false;
    }
    SecureEdit* focused_edit = application_active_login_edit();
    const bool edit_active = focused_edit != nullptr;
    const SecureEditRenderWindow& edit_window =
        application.login.focus == LoginControl::login ? login_window : secret_window;
    view.login = phone ? Utf8View{} : Utf8View{login_display, login_display_bytes};
    view.password_mask = Utf8View{secret_display, secret_display_bytes};
    view.edit_anchor = edit_window.anchor;
    view.edit_caret = edit_window.caret;
    view.edit_active = edit_active;
    view.qr_code = application.login.qr_ready && !phone ? &application.login.qr_code : nullptr;
    view.mfa_code_ready = mfa_edit && login_mfa_validate_code(application.login.mfa_type,
                                                              secure_buffer_view(application.login.mfa.storage)) != 0;
    view.phone_code_ready = phone && login_phone_editable(view.status) && login_phone_code_valid(view.password_mask);
#if !defined(_WIN32)
    if (application.login.security_key_pin && !phone)
        view.mfa_code_ready = application.login.mfa.storage.bytes >= 4; // the key's PIN: four characters are enough to send
#endif
    if (view.reset_mode) reset_value(&view.login);
    if (view.reset_mode && login_credential_fields_hidden(view.status, view.remote_status, true))
        reset_value(&view.password_mask);
    LoginScene& scene = application.login_scene;
#if defined(MAICORD_TOUCH_SHELL)
    // The device's font size, as the theme's body size over the default em: the form's rows grow with it.
    const UiResolvedThemeStyles* styles = application_theme().styles;
    scene.text_scale = styles && styles->ready ? styles->typography.body_size / 16.0f : 1.0f;
#if defined(__ANDROID__)
    // The phone (the desktop tests build the touch shell too, and keep the desktop's form).
    scene.touch = true;
#endif
#endif
    login_scene_apply_view(&scene, view);
    const float width_dip = static_cast<float>(application.renderer.width) * 96.0f /
                            static_cast<float>(maximum<u32>(application.renderer.dpi, 1));
    const float height_dip = static_cast<float>(application.renderer.height) * 96.0f /
                             static_cast<float>(maximum<u32>(application.renderer.dpi, 1));
    const bool layout_ready = !view.visible || login_scene_layout(&scene, width_dip, height_dip);
    if (layout_ready && view.visible) {
        view.focus = scene.focus;
        application.login.focus = scene.focus;
    }
    bool synchronized = layout_ready;
    if (synchronized) {
        // Password fields disable text services; IS_PASSWORD is only a UI hint.
        // Identifier and short-lived MFA fields retain native TSF input.
        const bool text_services_allowed = (focused_edit == &application.login.login &&
                                            !application.login.login.password) ||
                                           (focused_edit == &application.login.mfa &&
#if !defined(_WIN32)
                                            !application.login.security_key_pin &&
#endif
                                            (phone || application.login.mfa_type != UserAuthMfaType::backup));
        if (text_services_allowed) {
            synchronized = phone ? secure_text_store_bind_target(&application.login.text_store,
                application_phone_input_target(focused_edit), SecureTextInputScope::digits) :
                secure_text_store_bind(&application.login.text_store, focused_edit, active_input_scope(application, focused_edit));
        } else {
            secure_text_store_unbind(&application.login.text_store);
        }
    }
    TextCompositionSpan visible_composition[kTextCompositionSpanCapacity];
    if (synchronized && focused_edit) {
        SecureTextComposition native{};
        if (!secure_text_store_composition(application.login.text_store, &native)) {
            synchronized = false;
        } else if (native.active) {
            const u32 window_first = edit_window.first_codepoint;
            const u32 window_end = window_first + edit_window.codepoints;
            u32 visible_count = 0;
            for (u32 index = 0; index < native.span_count; ++index) {
                u32 start = 0;
                u32 end = 0;
                if (secure_edit_codepoint_from_utf16(*focused_edit, native.spans[index].start, &start) !=
                        SecureEditResult::unchanged ||
                    secure_edit_codepoint_from_utf16(*focused_edit, native.spans[index].end, &end) !=
                        SecureEditResult::unchanged)
                    continue;
                start = maximum(start, window_first);
                end = minimum(end, window_end);
                if (end <= start) continue;
                if (visible_count == kTextCompositionSpanCapacity) break;
                TextCompositionSpan span = native.spans[index];
                span.start = start - window_first;
                span.end = end - window_first;
                visible_composition[visible_count++] = span;
            }
            view.edit_composition = ConstSlice<TextCompositionSpan>{visible_composition, visible_count};
        }
    }
    if (synchronized) {
        synchronized = renderer_set_login_view(&application.renderer, view.visible ? &scene : nullptr, view,
                                               application_theme());
    }
    secure_clear_bytes(login_display, sizeof(login_display));
    secure_clear_bytes(secret_display, sizeof(secret_display));
    if (application.login.pointer_selection != LoginControl::none &&
        (!application.login.visible || !scene.widgets.captured.generation))
        application_login_end_pointer_selection();
    if (synchronized) application_reset_login_caret_timing(edit_active);
    return synchronized;
}

SecureEdit* application_active_login_edit() noexcept {
    Application& application = g_app;
    LoginRuntime& login = application.login;
    if (login_phone_mode(login.status)) return login.initialized && login.visible &&
        login_phone_editable(login.status) && login.focus == LoginControl::phone_code ? &login.mfa : nullptr;
    if (login_recovery_mode(login.status) && !login_recovery_editable(login.status)) return nullptr;
    if (login.reset_mode && login_credential_fields_hidden(login.status, login.remote_status, true)) return nullptr;
    if (!login.initialized || !login.visible || login.status == LoginStatus::restoring_session || login.status == LoginStatus::submitting ||
        login_requires_back(login.status, login.remote_status) ||
        login.status == LoginStatus::mfa_backup_acknowledgement ||
        login.status == LoginStatus::webauthn_required ||
        login.status == LoginStatus::webauthn_failed)
        return nullptr;
    if (login.focus == LoginControl::login && !login.reset_mode) return &login.login;
    if (login_recovery_mode(login.status)) return nullptr;
    const bool mfa_edit = application_login_mfa_edit_shown(login.status);
    return login.focus == LoginControl::password ? mfa_edit ? &login.mfa : &login.password : nullptr;
}

bool application_initialize_login_ui() noexcept {
    Application& application = g_app;
    LoginRuntime& login = application.login;
    if (login.initialized) return true;
    if (!secure_edit_initialize(&login.login, kUserAuthMaximumLoginBytes, false)) return false;
    if (!secure_edit_initialize(&login.password, kUserAuthMaximumPasswordBytes, true)) {
        secure_edit_release(&login.login);
        return false;
    }
    if (!secure_edit_initialize(&login.mfa, kUserAuthMaximumCodeBytes, false)) {
        secure_edit_release(&login.password);
        secure_edit_release(&login.login);
        return false;
    }
    login.focus = LoginControl::login;
    login.status = LoginStatus::idle;
    const UINT caret_blink_ms = application_caret_blink_ms();
    login.caret_blink_ms = caret_blink_ms == 0 ? kDefaultCaretBlinkMilliseconds : caret_blink_ms;
    login.initialized = true;
    login.visible = true;
    application_composer_text_input_suspend();
    if (!secure_text_store_initialize(
            &login.text_store,
            SecureTextStoreConfig{application.window, text_store_geometry, text_store_changed, nullptr, text_store_range, text_store_point}) ||
        !secure_text_store_bind(&login.text_store, &login.login, SecureTextInputScope::login_name) ||
        !secure_text_store_attach(&login.text_store)) {
        secure_text_store_release(&login.text_store);
        secure_edit_release(&login.mfa);
        secure_edit_release(&login.password);
        secure_edit_release(&login.login);
        const u64 epoch = login.application_auth_epoch + 1;
        reset_value<LoginRuntime>(&login);
        login.application_auth_epoch = epoch;
        return false;
    }
    LogEvent("text_store_ready")
        .field("backend", MAICORD_OS_TEXT("tsf", "text_input_v3").data)
        .write(LogLevel::info, "ui");
    return true;
}

void application_release_login_ui() noexcept {
    Application& application = g_app;
#if !defined(_WIN32)
    application_login_webauthn_release();
#endif
    application_login_end_pointer_selection();
    login_scene_release(&application.login_scene);
    if (!application.login.initialized) return;
    secure_text_store_release(&application.login.text_store);
    secure_edit_release(&application.login.mfa);
    secure_edit_release(&application.login.password);
    secure_edit_release(&application.login.login);
    const u64 epoch = application.login.application_auth_epoch + 1;
    reset_value<LoginRuntime>(&application.login);
    application.login.application_auth_epoch = epoch;
}

void application_reset_login_caret_timing(bool edit_active) noexcept {
    Application& application = g_app;
    LoginRuntime& login = application.login;
    const bool visible = edit_active && application_window_keyboard_focus();
    login.caret_visible = visible;
    renderer_set_login_caret_visible(&application.renderer, visible);
    login.caret_blink_at_ms = visible && login.caret_blink_ms != INFINITE
                                  ? clock_monotonic_milliseconds() + login.caret_blink_ms
                                  : 0;
}

bool application_refresh_login_view() noexcept {
    Application& application = g_app;
    if (!application_synchronize_login_view()) return false;
    secure_text_store_synchronize(&application.login.text_store);
    application_request_frame();
    return true;
}

#if defined(__ANDROID__)
void application_login_motion_synchronize(u64 now_ms) noexcept {
    LoginRuntime& login = g_app.login;
    if (!login.mfa_choice_from) return;
    application_motion_tick(&login.mfa_choice_motion, login.mfa_choice_motion.scope, 1.0f, now_ms,
                            kUiTouchSelectionMotion);
    if (!login.mfa_choice_motion.active || !login.mfa_list || !login.visible) login.mfa_choice_from = 0;
    if (login.visible && !application_synchronize_login_view())
        log_write(LogLevel::error, "ui", "login_motion_refresh_failed");
}
#endif

#if defined(MAICORD_TOUCH_SHELL)
namespace {

bool login_scroll_read(void*, u64, UiScrollRange* range) noexcept {
    UiRect viewport;
    float most, offset;
    if (!g_app.login.visible || !login_scene_scroll_range(g_app.login_scene, &viewport, &most, &offset))
        return false;
    *range = {viewport, offset, most, kUiScrollLineDips, 1.0, 0.0, g_app.login_scene.layout_rebuilds};
    return true;
}

bool login_scroll_write(void*, u64, double offset, bool* changed) noexcept {
    *changed = true;
    return login_scene_scroll_to(&g_app.login_scene, static_cast<float>(offset));
}

}

UiScrollBinding application_login_scroll_list() noexcept {
    UiScrollRange range;
    return login_scroll_read(nullptr, 0, &range) && range.maximum > 0
               ? UiScrollBinding{&g_app.login_scene, 0x4c4f47494e46524dull /* 'LOGINFRM' */, login_scroll_read,
                                 login_scroll_write}
               : UiScrollBinding{};
}
#endif

}
