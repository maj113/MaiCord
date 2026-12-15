#pragma once

#include "maicord/ui/account/login_view.hpp"
#include "maicord/ui/text/secure_edit.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/ui/layout/scroll_host.hpp"
#endif

namespace maicord::app_detail {

SecureEdit* application_active_login_edit() noexcept;
bool application_initialize_login_ui() noexcept;
void application_release_login_ui() noexcept;
void application_reset_login_caret_timing(bool edit_active) noexcept;
bool application_synchronize_login_view() noexcept;
// Fills the status half of a view from the login state (everything but the edit texts, the QR, the code-ready flags and
// the edit window); the renderer's view and the accessibility tree's both start from it.
void application_login_view_state(LoginView* view) noexcept;
bool application_refresh_login_view() noexcept;
#if defined(__ANDROID__)
// Each frame: the radio of the phone's method list moves to its new choice (application_motion_tick), and the sign-in
// view follows it.
void application_login_motion_synchronize(u64 now_ms) noexcept;
#endif
// Settings opened before sign-in covers the form: while suspended the renderer
// shows no sign-in view and view updates wait; resuming publishes it again.
bool application_login_view_suspend(bool suspended) noexcept;
// Posts the phone-code verification once the entered code is complete and no IME composition is open.
void application_login_post_phone_verify() noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// The sign-in form's finger scroll (touch_scroll_gesture): the form while it holds more rows than the window shows,
// else an empty binding.
UiScrollBinding application_login_scroll_list() noexcept;
#endif

}
