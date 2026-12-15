#pragma once
#include "maicord/ui/voice/call_scene.hpp"

#if defined(MAICORD_TOUCH_SHELL)
namespace maicord {
// A phone's voice panel (ui/voice/call_scene.hpp UiCallPhone), as Discord Android's: what
// opening a voice channel and a tap on the panel do, and when its header and drawer hide. Pure: the host acts.

// A voice channel opened from its row: the call page of the call you are in, else its preview, which joins nothing
// until Join Voice (the join then carries the mute the preview's mic set).
enum class CallPhoneOpen : u8 { preview, call };
constexpr CallPhoneOpen call_phone_open(u64 joined_channel, u64 channel) noexcept {
    return joined_channel && joined_channel == channel ? CallPhoneOpen::call : CallPhoneOpen::preview;
}

// A tap on the panel that hit none of its controls: a participant of the preview opens their profile; in a call any
// place of the stage, a tile included, shows or hides the header and the drawer (a tile does not focus).
enum class CallPhoneTap : u8 { none, profile, chrome };
constexpr CallPhoneTap call_phone_tap(UiCallPhone phone, const UiCallHit& hit) noexcept {
    if (hit.control != UiCallControl::none) return CallPhoneTap::none;
    if (phone == UiCallPhone::preview) return hit.user_id ? CallPhoneTap::profile : CallPhoneTap::none;
    return phone == UiCallPhone::call ? CallPhoneTap::chrome : CallPhoneTap::none;
}

// A call's header and drawer: shown when the page opens and by a tap while hidden; hidden by a tap while shown and
// kUiCallPhoneChromeMs after they last showed or a control acted.
struct CallPhoneChrome {
    u64 shown_ms;
    bool hidden;
};
constexpr void call_phone_chrome_show(CallPhoneChrome* chrome, u64 now_ms) noexcept {
    chrome->hidden = false;
    chrome->shown_ms = now_ms;
}
constexpr void call_phone_chrome_toggle(CallPhoneChrome* chrome, u64 now_ms) noexcept {
    if (chrome->hidden) call_phone_chrome_show(chrome, now_ms);
    else chrome->hidden = true;
}
// When the timer hides them; zero while hidden.
constexpr u64 call_phone_chrome_deadline(const CallPhoneChrome& chrome) noexcept {
    return chrome.hidden ? 0 : chrome.shown_ms + kUiCallPhoneChromeMs;
}
// True when the timer hid them now.
constexpr bool call_phone_chrome_step(CallPhoneChrome* chrome, u64 now_ms) noexcept {
    if (chrome->hidden || now_ms < call_phone_chrome_deadline(*chrome)) return false;
    chrome->hidden = true;
    return true;
}

// The call page's raised drawer: it rests lowered, at its middle or at the top (as far up as
// ui_call_phone_drawer_rests lets it). A release rests at the one nearest to where a fifth of a second at its speed
// would take it (vy: DIPs a second, down positive).
constexpr float call_phone_drawer_rest(float rise, float vy, float mid, float top) noexcept {
    const float projected = rise - vy * .2f;
    const auto distance = [projected](float rest) noexcept {
        return projected > rest ? projected - rest : rest - projected;
    };
    float rest = 0;
    if (distance(mid) < distance(rest)) rest = mid;
    if (distance(top) < distance(rest)) rest = top;
    return rest;
}
// A tap on its handle raises a lowered drawer to its middle, and lowers a raised one.
constexpr float call_phone_drawer_toggle(float target, float mid) noexcept {
    return target > 0 ? 0.f : mid;
}

// The header's and drawer's fade as they hide and show (Discord's 300 ms, eased in and out): its value at now_ms of a
// fade from `from` to `to` started at start_ms.
inline constexpr u64 kCallPhoneFadeMs = 300;
constexpr float call_phone_fade(float from, float to, u64 start_ms, u64 now_ms) noexcept {
    if (now_ms >= start_ms + kCallPhoneFadeMs) return to;
    const float t = now_ms > start_ms ? static_cast<float>(now_ms - start_ms) / static_cast<float>(kCallPhoneFadeMs) : 0;
    const float eased = t < .5f ? 2 * t * t : 1 - 2 * (1 - t) * (1 - t);
    return from + (to - from) * eased;
}

// The floating tile (UiCallPhone::floating): a collapsed call's 120 square over the pages,
// which a tap opens again. It moves in the window inside max(safe area, 16) on each side and keeps clear of what the
// page below has at its bottom (76 over the chat page's message box, 62 over Home's lists). Its place is a point on
// that region's border, held as shares of the region's width and height, so that it keeps its edge as the window
// changes. The first place is the top right, 72 under the region's top.
inline constexpr float kCallPhonePipSize = 120, kCallPhonePipInset = 16, kCallPhonePipDefaultTop = 72,
                       kCallPhonePipToss = 500, kCallPhonePipAvoidChat = 76, kCallPhonePipAvoidHome = 62;
struct CallPhonePip {
    float x, y; // shares of the region's width and height; negative: the first place
};
inline constexpr CallPhonePip kCallPhonePipDefault{-1, -1};
constexpr UiRect call_phone_pip_region(const UiRect& window, const UiInsets& safe) noexcept {
    const auto inset = [](float edge) noexcept {
        return edge > kCallPhonePipInset ? edge : kCallPhonePipInset;
    };
    return {window.left + inset(safe.left), window.top + inset(safe.top), window.right - inset(safe.right),
            window.bottom - inset(safe.bottom)};
}
// The tile's rectangle: centred on its border point, then moved inside the region (above `avoid` at its bottom).
constexpr UiRect call_phone_pip_rect(const UiRect& region, float avoid, CallPhonePip at) noexcept {
    const float w = kCallPhonePipSize, h = kCallPhonePipSize;
    const float x_range = region.right - region.left, y_range = region.bottom - region.top;
    float x = 0, y = 0;
    if (at.x < 0 || at.y < 0) {
        x = region.right - w;
        y = region.top + kCallPhonePipDefaultTop;
    } else {
        x = region.left + at.x * x_range - w * .5f;
        y = region.top + at.y * y_range - h * .5f;
    }
    const float x_max = region.right - w, y_max = region.bottom - avoid - h;
    x = x > x_max ? x_max : x;
    x = x < region.left ? region.left : x;
    y = y > y_max ? y_max : y;
    y = y < region.top ? region.top : y;
    return {x, y, x + w, y + h};
}
// A released tile's place (Discord's calculatePIPPositionFromVelocity), from its centre (cx, cy) and its speed (vx, vy,
// DIPs a second, down positive). Slower than 500 it goes to the nearest edge (left, top, right, bottom on a tie) at the
// same place along it; faster it goes where its line of flight meets the region's border.
constexpr CallPhonePip call_phone_pip_release(const UiRect& region, float cx, float cy, float vx, float vy) noexcept {
    const float x_range = region.right - region.left, y_range = region.bottom - region.top;
    if (x_range <= 0 || y_range <= 0) return kCallPhonePipDefault;
    const auto size = [](float v) noexcept {
        return v < 0 ? -v : v;
    };
    const auto unit = [](float v) noexcept {
        return v < 0 ? 0.f : v > 1 ? 1.f : v;
    };
    const float x = cx - region.left, y = cy - region.top;
    if (size(vx) < kCallPhonePipToss && size(vy) < kCallPhonePipToss) {
        const float left = size(x), top = size(y), right = size(x_range - x), bottom = size(y_range - y);
        float nearest = left;
        CallPhonePip at{0, unit(y / y_range)};
        if (top < nearest) nearest = top, at = {unit(x / x_range), 0};
        if (right < nearest) nearest = right, at = {1, unit(y / y_range)};
        if (bottom < nearest) at = {unit(x / x_range), 1};
        return at;
    }
    if (vx != 0) {
        const float edge = vx > 0 ? x_range : 0, along = y + vy * ((edge - x) / vx);
        if (along >= 0 && along <= y_range) return {vx > 0 ? 1.f : 0.f, along / y_range};
    }
    const float edge = vy > 0 ? y_range : 0, along = vy != 0 ? x + vx * ((edge - y) / vy) : x;
    return {unit(along / x_range), vy > 0 ? 1.f : 0.f};
}

// The participant the floating tile shows (Discord's computePIPParticipantToShow for a collapsed call without
// activities or a focused tile): the first live stream not yours, else whoever speaks, else the one it showed last
// (`last`) while still there, else yourself with your camera on, else the first other with a camera, else yourself.
inline u64 call_phone_pip_user(ConstSlice<UiCallParticipant> people, u64 last) noexcept {
    const auto first = [&](auto&& pick) noexcept {
        for (u32 i = 0; i < people.count; ++i)
            if (pick(people.data[i])) return people.data[i].user_id;
        return u64{0};
    };
    if (const u64 stream = first([](const UiCallParticipant& p) noexcept {
            return p.stream == UiCallStream::live && !p.self;
        }))
        return stream;
    if (const u64 speaker = first([](const UiCallParticipant& p) noexcept {
            return p.stream == UiCallStream::none && p.speaking;
        }))
        return speaker;
    if (const u64 kept = first([last](const UiCallParticipant& p) noexcept {
            return last && p.user_id == last;
        }))
        return kept;
    if (const u64 camera = first([](const UiCallParticipant& p) noexcept {
            return p.stream == UiCallStream::none && p.self && p.video_ssrc;
        }))
        return camera;
    if (const u64 other = first([](const UiCallParticipant& p) noexcept {
            return p.stream == UiCallStream::none && !p.self && p.video_ssrc;
        }))
        return other;
    return first([](const UiCallParticipant& p) noexcept {
        return p.stream == UiCallStream::none && p.self;
    });
}
}
#endif
