#pragma once

#include "maicord/core/ascii.hpp"
#include "maicord/core/slice.hpp"

namespace maicord::app_detail {

// A web link to Discord as the discord: link MaiCord's own navigation takes (desktop_link_parse): the web hosts keep
// their path ("https://discord.com/channels/1/2" -> "discord://discord.com/channels/1/2"), discord.gg is an invite
// ("https://discord.gg/abc" -> "discord://-/invite/abc"), and a discord: link stays as it is. Returns the units
// written, 0 for any other link or one that does not fit.
inline u32 android_discord_link(ConstSlice<wchar_t> url, Slice<wchar_t> output) noexcept {
    auto folded = [url](u32 at, const wchar_t* text) noexcept {
        for (u32 i = 0; text[i]; ++i)
            if (at + i >= url.count || (url[at + i] | (text[i] >= L'a' && text[i] <= L'z' ? 0x20 : 0)) != text[i])
                return 0u;
        u32 length = 0;
        while (text[length]) ++length;
        return length;
    };
    const wchar_t* prefix = nullptr;
    u32 rest = 0;
    if (folded(0, L"discord:")) {
        prefix = L"";
    } else if (const u32 scheme = folded(0, L"https://") ? 8 : folded(0, L"http://") ? 7 : 0) {
        static constexpr const wchar_t* kHosts[] = {L"discord.com/", L"www.discord.com/", L"canary.discord.com/",
                                                    L"ptb.discord.com/", L"discordapp.com/", L"www.discordapp.com/"};
        for (const wchar_t* host : kHosts)
            if (folded(scheme, host)) {
                prefix = L"discord://";
                rest = scheme;
            }
        if (const u32 invite = folded(scheme, L"discord.gg/")) {
            prefix = L"discord://-/invite/";
            rest = scheme + invite;
        }
    }
    if (!prefix) return 0;
    u32 used = 0;
    while (prefix[used]) ++used;
    if (used + url.count - rest > output.count) return 0;
    for (u32 i = 0; i < used; ++i) output[i] = prefix[i];
    for (u32 i = rest; i < url.count; ++i) output[used++] = url[i];
    return used;
}

// A direct share's shortcut id: the conversation tag of the notifications, "<profile hex>:<channel hex>" with 16
// digits each. False when it is not one.
inline bool android_share_target(Utf8View id, u64* profile, u64* channel) noexcept {
    if (id.bytes != 33 || id.data[16] != ':') return false;
    u64 parts[2] = {};
    for (u32 i = 0; i < 33; ++i) {
        if (i == 16) continue;
        if (!ascii_is_lower_hex_digit(id.data[i])) return false;
        parts[i > 16] = parts[i > 16] << 4 | static_cast<u32>(ascii_hex_value(id.data[i]));
    }
    *profile = parts[0];
    *channel = parts[1];
    return parts[1] != 0;
}

}
