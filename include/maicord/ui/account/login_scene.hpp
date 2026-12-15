#pragma once

#include "maicord/ui/core/widget_storage.hpp"
#include "maicord/ui/core/cursor.hpp"

namespace maicord {

inline constexpr u32 kMaximumLoginWidgets = 25;

enum class LoginControl : u8 {
    none,
    login,
    password,
    submit,
    forgot_password,
    qr,
    mfa_totp,
    mfa_sms,
    mfa_backup,
    mfa_webauthn,
    back,
    phone_code,
    phone_resend,
    browser_sign_in,
    // On a phone: the link under the code field that opens the list of the other methods, and closes it again (it
    // shares the Forgot/Back widget).
    mfa_other,
};

enum LoginMfaCapability : u8 {
    login_mfa_capability_none = 0,
    login_mfa_capability_totp = 1u << 0,
    login_mfa_capability_sms = 1u << 1,
    login_mfa_capability_backup = 1u << 2,
    login_mfa_capability_webauthn = 1u << 3,
    login_mfa_capability_all = login_mfa_capability_totp | login_mfa_capability_sms |
                               login_mfa_capability_backup | login_mfa_capability_webauthn,
};

enum class LoginElement : u8 {
    root,
    card,
    content_row,
    form,
    heading,
    subtitle,
    login_label,
    login_field,
    password_label,
    password_field,
    auxiliary,
    forgot_password,
    mfa_totp,
    mfa_sms,
    mfa_backup,
    mfa_webauthn,
    submit,
    status,
    status_message,
    status_account,
    qr_column,
    qr,
    qr_title,
    qr_subtitle,
    browser_sign_in,
    count,
};

struct LoginMfaPresentationMethod {
    u8 capability;
    LoginControl control;
    LoginElement element;
};

inline constexpr u32 kLoginMfaPresentationMethodCount = 4;
inline constexpr LoginMfaPresentationMethod kLoginMfaPresentationMethods[kLoginMfaPresentationMethodCount] =
    {
        {login_mfa_capability_webauthn, LoginControl::mfa_webauthn, LoginElement::mfa_webauthn},
        {login_mfa_capability_totp, LoginControl::mfa_totp, LoginElement::mfa_totp},
        {login_mfa_capability_backup, LoginControl::mfa_backup, LoginElement::mfa_backup},
        {login_mfa_capability_sms, LoginControl::mfa_sms, LoginElement::mfa_sms},
};

struct LoginLayoutMetrics {
    float full_viewport_max_width;
    float qr_min_width;
    float intermediate_max_width;
    float short_viewport_height;
    float wide_card_width;
    float compact_card_width;
    float card_height;
    UiInsets outer_margin;
    UiInsets card_padding;
    UiInsets full_viewport_padding;
    float qr_gap;
    float qr_column_width;
    float qr_extent;
    float input_height;
    float submit_height;
};

inline constexpr LoginLayoutMetrics kDefaultLoginLayoutMetrics{
    485.0f,
    830.0f,
    528.0f,
    456.0f,
    784.0f,
    480.0f,
    412.8f,
    UiInsets{24.0f, 24.0f, 24.0f, 24.0f},
    UiInsets{32.0f, 32.0f, 32.0f, 32.0f},
    UiInsets{16.0f, 20.0f, 16.0f, 20.0f},
    64.0f,
    240.0f,
    176.0f,
    44.0f,
    39.6f,
};

struct LoginScene {
    UiFixedWidgetStorageOwner storage;
    UiWidgetManager widgets;
    UiWidgetHandle elements[static_cast<u32>(LoginElement::count)];
    float layout_width;
    float layout_height;
#if defined(MAICORD_TOUCH_SHELL)
    // An edge-to-edge touch window's system bars, cutout and keyboard in DIPs (a desktop window has none): the card's
    // surface may reach under them, its content keeps clear of them.
    UiInsets insets;
    UiInsets layout_insets;
    // The device's font size over the default (the application sets it before each layout; the rows' heights follow
    // it) and the one the layout was made for.
    float text_scale;
    float layout_text_scale;
    // The window less its insets, as the last layout took it, and whether it is short; the form's scroll in DIPs,
    // and the focus that the form last scrolled into view.
    float inner_width;
    float scroll;
    LoginControl revealed;
    bool compact;
    // A phone's window (the application sets it with text_scale): the column is narrow, so every status wraps.
    bool touch;
    // The phone's multi-factor step lists the account's methods as radio rows in place of its code field (the methods
    // have no toggle row there: the method's screen has a link to this list), with the chosen one's radio filled and
    // Continue under them: mfa_choice, mfa_choice_from and mfa_choice_motion as LoginView has them.
    bool mfa_list;
    u8 mfa_choice;
    u8 mfa_choice_from;
    float mfa_choice_motion;
#endif
    u32 layout_rebuilds;
    u32 layout_passes;
    LoginControl focus;
    u8 mfa_capabilities;
    u8 selected_mfa_capability;
    u8 layout_mfa_capabilities;
    u8 layout_mfa_shape; // a phone's multi-factor screen the layout was built for (login_scene_layout)
    u8 layout_variant;
    bool credential_fields_hidden;
    bool layout_credential_fields_hidden;
    bool qr_visible;
    bool full_viewport;
    bool action_disabled;
    bool submit_disabled;
    bool focus_visible;
    bool restoring_session;
    bool back_only;
    bool recovery_mode;
    bool layout_recovery_mode;
    bool layout_recovery_result;
    bool recovery_disabled;
    bool reset_mode;
    bool layout_reset_mode;
    bool phone_mode;
    bool layout_phone_mode;
    bool phone_resend_disabled;
    bool browser_mode;
    bool browser_available;
    bool layout_browser_mode;
    bool layout_browser_available;
    bool captcha_action;            // Verify in browser stays enabled beside Back
    bool password_reveal_available; // eye toggle inside the password field
    bool password_revealed;
    // Saved accounts (text only): adding another account, a way back to a
    // saved account (Esc), and the restore view while switching.
    bool add_account;
    bool account_return;
    bool switching_accounts;
    bool auth_retry_resume;
};

inline constexpr u32 kLoginPhoneCodeDigits = 6;
UiRect login_phone_cell_rectangle(const UiRect& bounds, u32 cell) noexcept;
UiRect login_phone_caret_rectangle(const UiRect& bounds, u32 position) noexcept;
UiRect login_phone_range_rectangle(UiRect bounds, u32 first, u32 last) noexcept;
bool login_phone_point_position(const UiRect& bounds, float x, float y, bool round_nearest, u32* position,
                                bool* inside) noexcept;

bool login_scene_layout(LoginScene* scene, float width, float height) noexcept;
void login_scene_release(LoginScene* scene) noexcept;
LoginControl login_scene_hit_test(const LoginScene& scene, float x, float y) noexcept;
// Show/hide-password toggle box; empty unless the scene offers the toggle.
UiRect login_password_reveal_rectangle(const LoginScene& scene) noexcept;
bool login_password_reveal_hit_test(const LoginScene& scene, float x, float y) noexcept;
// Which screen a phone's multi-factor step shows: none (no such step, or a desktop window, whose step keeps its row
// of method toggles), the chosen method's screen, or the list of the other methods.
enum class LoginMfaScreen : u8 { none, method, list };
LoginMfaScreen login_scene_mfa_screen(const LoginScene& scene) noexcept;
bool login_scene_focus(LoginScene* scene, LoginControl control) noexcept;
LoginControl login_scene_move_focus(LoginScene* scene, bool reverse) noexcept;
const UiLayoutNode* login_scene_element(const LoginScene& scene, LoginElement element) noexcept;
UiRect login_scene_rectangle(const LoginScene& scene, LoginElement element) noexcept;
UiRect login_scene_content_rectangle(const LoginScene& scene, LoginElement element) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// The form's scroll, for a finger on a touch window: its viewport, how far its rows reach past it and the offset now,
// in DIPs; false until the form is laid out. login_scene_scroll_to puts it at `offset` (kept within the rows) and lays
// the form out again; false when the layout fails.
bool login_scene_scroll_range(const LoginScene& scene, UiRect* viewport, float* most, float* offset) noexcept;
bool login_scene_scroll_to(LoginScene* scene, float offset) noexcept;
#endif
inline UiCursor ui_login_scene_cursor(const LoginScene& scene, float x, float y) noexcept {
    if (login_password_reveal_hit_test(scene, x, y)) return UiCursor::hand;
    const auto control = login_scene_hit_test(scene, x, y);
    return ui_action_cursor(control != LoginControl::none,
                            control == LoginControl::login || control == LoginControl::password ||
                                control == LoginControl::phone_code);
}

} // namespace maicord
