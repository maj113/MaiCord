#include "remote_auth_page.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/ui/widgets/icon.hpp"

namespace maicord::app_detail {
namespace {
struct Look {
    UiIcon icon;
    UiSettingsVariant tone;
    Utf8View title, text, warning;
};
Look look(RemoteAuthStep step) noexcept {
    switch (step) {
    case RemoteAuthStep::loading:
        return {UiIcon::monitor, UiSettingsVariant::primary, utf8_literal("Checking the QR code"),
                utf8_literal("This takes a moment."), {}};
    case RemoteAuthStep::confirm:
    case RemoteAuthStep::finishing:
        return {UiIcon::monitor, UiSettingsVariant::primary, utf8_literal("Log in on the other device?"),
                utf8_literal("Your account will be logged in on the device that shows this QR code."),
                utf8_literal("Continue only if you started this login yourself.")};
    case RemoteAuthStep::succeeded:
        return {UiIcon::circle_check, UiSettingsVariant::positive, utf8_literal("Logged in"),
                utf8_literal("Your account is now logged in on the other device."), {}};
    case RemoteAuthStep::not_found:
        return {UiIcon::cloud_off, UiSettingsVariant::critical, utf8_literal("Device not found"),
                utf8_literal("The device that showed the QR code is not reachable. Make sure it is online, then "
                             "scan its code again."),
                {}};
    case RemoteAuthStep::failed: break;
    }
    return {UiIcon::circle_x, UiSettingsVariant::critical, utf8_literal("Login failed"),
            utf8_literal("The other device was not logged in. Scan its QR code again."), {}};
}
} // namespace

void remote_auth_page_project(RemoteAuthStep step, bool ready, RemoteAuthPage* page) noexcept {
    const Look shown = look(step);
    // While the session loads, the tile is a spinner.
    page->control = {kRemoteAuthStatusControl,
                     shown.title,
                     shown.text,
                     UiSettingsControlKind::status,
                     true,
                     step == RemoteAuthStep::loading,
                     {},
                     0,
                     {},
                     nullptr,
                     shown.warning};
    page->presentation = {shown.tone, 0, kUiSettingsNoDefault, 0, static_cast<u8>(static_cast<u8>(shown.icon) + 1), 0};
    switch (step) {
    case RemoteAuthStep::loading:
        page->footer = {};
        return;
    case RemoteAuthStep::confirm:
    case RemoteAuthStep::finishing: {
        // While the finish is on its way, Log in says so and takes no press.
        const bool finishing = step == RemoteAuthStep::finishing;
        page->footer = {{},
                        finishing ? utf8_literal("Logging in\xE2\x80\xA6") : utf8_literal("Log in"),
                        utf8_literal("Cancel"),
                        true,
                        !finishing && ready,
                        finishing,
                        false};
        return;
    }
    case RemoteAuthStep::succeeded:
    case RemoteAuthStep::not_found:
    case RemoteAuthStep::failed:
        page->footer = {{}, step == RemoteAuthStep::succeeded ? utf8_literal("Done") : utf8_literal("Close"), {}, true,
                        true, false, false};
        return;
    }
}
} // namespace maicord::app_detail
#endif
