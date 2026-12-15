// Link registration on Android. The links an app opens are the intent filters of its manifest, which the user manages
// in the system's "Open by default" settings, not a file the app can write: a link class is reported as the
// manifest's, never rewritten here. An app has no startup entry, and Android's settings have no row for one.
#include "maicord/platform/desktop/integration.hpp"

namespace maicord {

DesktopRegistryScope desktop_registry_maicord_scope() noexcept {
    return {L"MaiCord", L"maicord", L"MaiCord"};
}

bool desktop_protocol_set(const DesktopRegistryScope&, ConstSlice<wchar_t>, bool enable) noexcept {
    return enable;
}

// The registrations name the running image: an APK is never an AppImage.
u32 desktop_appimage_path(wchar_t*, u32) noexcept { return 0; }

} // namespace maicord
