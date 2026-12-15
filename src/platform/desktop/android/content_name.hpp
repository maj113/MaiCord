#pragma once

// The file name content from another app gets (content.hpp): the provider's display name (OpenableColumns), with the
// characters a file name cannot hold replaced; content without one (a keyboard's GIF, a share of a stream) is named
// after its MIME type, as "image.gif". Pure: the host tests run it (tests/app/android_intents.cpp).

#include "maicord/core/slice.hpp"

namespace maicord {

inline constexpr u32 kAndroidContentNameUnits = 256;

// `name` up to its last dot (all of it without one), then `extension` with its dot: the name of a converted file. Its
// length, 0 if it does not fit.
template <u32 ExtensionUnits>
inline u32 android_content_renamed(ConstSlice<wchar_t> name, const wchar_t (&extension)[ExtensionUnits],
                                   wchar_t (&output)[kAndroidContentNameUnits]) noexcept {
    u32 stem = name.count;
    while (stem && name.data[stem - 1] != L'.') --stem;
    stem = stem ? stem - 1 : name.count;
    constexpr u32 kExtensionUnits = ExtensionUnits - 1;
    if (stem + kExtensionUnits > kAndroidContentNameUnits) return 0;
    for (u32 i = 0; i < stem; ++i) output[i] = name.data[i];
    for (u32 i = 0; i < kExtensionUnits; ++i) output[stem + i] = extension[i];
    return stem + kExtensionUnits;
}

inline u32 android_content_name(ConstSlice<wchar_t> display, Utf8View mime,
                                wchar_t (&output)[kAndroidContentNameUnits]) noexcept {
    u32 units = 0;
    if (display.count && display.count < kAndroidContentNameUnits) {
        for (; units < display.count; ++units) {
            const wchar_t c = display.data[units];
            output[units] = c < 0x20 || c == L'/' || c == L'\\' ? L'_' : c;
        }
        return units;
    }
    struct Kind {
        const char *type, *name;
    };
    static constexpr Kind kKinds[] = {
        {"image/png", "image.png"},   {"image/jpeg", "image.jpg"}, {"image/gif", "image.gif"},
        {"image/webp", "image.webp"}, {"image/heic", "image.heic"}, {"image/avif", "image.avif"},
        {"video/mp4", "video.mp4"},   {"video/webm", "video.webm"}, {"video/3gpp", "video.3gp"},
        {"audio/ogg", "audio.ogg"},   {"audio/mpeg", "audio.mp3"}, {"text/plain", "text.txt"},
    };
    auto starts = [mime](const char* text, bool whole) noexcept {
        u32 i = 0;
        for (; text[i]; ++i)
            if (i >= mime.bytes || mime.data[i] != text[i]) return false;
        return !whole || i == mime.bytes;
    };
    const char* name = starts("image/", false) ? "image" : starts("video/", false) ? "video" : "file";
    for (const Kind& kind : kKinds)
        if (starts(kind.type, true)) name = kind.name;
    while (name[units]) {
        output[units] = static_cast<wchar_t>(name[units]);
        ++units;
    }
    return units;
}

} // namespace maicord
