#pragma once
// The QR code login's page (remote_auth_login.cpp): one question or one result at a time, as a touch hero page
// (UiSettingsPageContent::touch_hero). A round tile with the step's glyph sits over a centred title, a line of text and
// a warning; the footer's buttons cross the page's bottom. The words are MaiCord's own.
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/ui/settings/scene.hpp"

namespace maicord::app_detail {
// The page's steps: the session loading, the question (Log in and Cancel), the finish on its way, then the result:
// logged in, the device not found (Discord refused the session), or the login refused otherwise.
enum class RemoteAuthStep : u8 { loading, confirm, finishing, succeeded, not_found, failed };
inline constexpr u64 kRemoteAuthStatusControl = 1;
inline constexpr Utf8View kRemoteAuthPageTitle = utf8_literal("QR code login");
struct RemoteAuthPage {
    UiSettingsControl control;
    UiSettingsControlPresentation presentation;
    UiSettingsFooter footer;
};
// The step's row and footer; `ready` enables Log in (a second after the question shows, with the account connected).
void remote_auth_page_project(RemoteAuthStep step, bool ready, RemoteAuthPage* page) noexcept;
// Whether the step is a result: the footer's one button closes the page.
constexpr bool remote_auth_step_result(RemoteAuthStep step) noexcept {
    return step == RemoteAuthStep::succeeded || step == RemoteAuthStep::not_found || step == RemoteAuthStep::failed;
}
} // namespace maicord::app_detail
#endif
