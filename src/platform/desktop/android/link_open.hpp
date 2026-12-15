#pragma once

// How a link opens on Android (shell_open.cpp), as far as it is pure. Settings > Web Browser is Discord's choice of
// the In-App Browser, a Custom Tab of the default browser over MaiCord's task, and the External Browser, the app the
// system names for the link in a task of its own (ClientPreferences::external_browser). The host tests run it
// (tests/app/android_intents.cpp).

namespace maicord {

// http:// or https://, in any case.
constexpr bool android_web_link(const wchar_t* t) noexcept {
    if ((t[0] | 0x20) != L'h' || (t[1] | 0x20) != L't' || (t[2] | 0x20) != L't' || (t[3] | 0x20) != L'p')
        return false;
    const wchar_t* rest = t + 4 + ((t[4] | 0x20) == L's');
    return rest[0] == L':' && rest[1] == L'/' && rest[2] == L'/';
}

// True when `target` (NUL-terminated) opens in a Custom Tab: a web link while the In-App Browser is chosen. Other
// links (mailto:, discord:) always go to the app the system names for them.
constexpr bool android_link_tab(const wchar_t* target, bool external_browser) noexcept {
    return !external_browser && android_web_link(target);
}

} // namespace maicord
