#pragma once
#include "maicord/core/slice.hpp"
#include "maicord/ui/input/gesture.hpp"

namespace maicord::app_detail {
#if defined(MAICORD_TOUCH_SHELL)
// Scan QR Code (src/app/android/qr_scanner.cpp; ui/media/qr_scanner.hpp draws it), as Discord's mobile app has it
// under Settings: a full-screen page of the back camera's picture with a viewfinder and a close button. The camera
// (asked for at the first use) also hands its luma pictures to the QR reader (media/image/qr_decode.hpp) on its
// reader's thread, one at a time. The first code read stops the camera and closes the page: a login link
// (https://discord.com/ra/...) opens the login confirmation (account/remote_auth_login.hpp), a Discord link opens in
// MaiCord (application_desktop_open_link), and anything else shows that the code has no Discord login or link; a code
// never leaves the app.
void application_touch_qr_scanner_open() noexcept;
bool application_touch_qr_scanner_active() noexcept;
// While the page shows it takes every gesture (a tap on the close button closes it), and back closes it.
bool application_touch_qr_scanner_gesture(const UiGestureEvent& event, u64 now_us) noexcept;
bool application_touch_qr_scanner_back() noexcept;
// Each frame while the page shows: the camera's newest picture, a code read or the camera's end. True while it shows.
bool application_touch_qr_scanner_frame(u64 present_us) noexcept;
#endif
}
