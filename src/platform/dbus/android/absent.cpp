// Android has no session bus, so neither the D-Bus client nor the AT-SPI server is built for it. The shared code that
// drives the D-Bus client (app/notifications/desktop.cpp) meets the answers of a Linux session without a bus: no
// notification-area item, no single-instance guard (the activity is the one instance; its links come through the Java
// adapter) and no logout in progress. The AT-SPI host (app/accessibility/linux) is not built:
// src/app/android/accessibility.cpp takes its place, and announces through TalkBack
// (app/accessibility/accessibility_status.cpp calls it on Android).
#include "maicord/platform/dbus/instance.hpp"
#include "maicord/platform/dbus/logout.hpp"
#include "maicord/platform/dbus/tray.hpp"

namespace maicord {
namespace dbus {

bool tray_start(TrayHandler) noexcept { return false; }

bool tray_available() noexcept { return false; }

void tray_update(const TrayState&) noexcept {}

void tray_stop() noexcept {}

InstanceResult instance_acquire(const InstanceConfig&, const LaunchRequest&, u32) noexcept {
    return InstanceResult::primary;
}

void instance_set_handler(InstanceHandler) noexcept {}

void instance_release() noexcept {}

bool logout_in_progress() noexcept { return false; }

} // namespace dbus
} // namespace maicord
