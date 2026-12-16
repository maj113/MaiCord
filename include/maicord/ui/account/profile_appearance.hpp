#pragma once
#include "maicord/model/user/profile.hpp"
#include "maicord/ui/text/presentation.hpp"
#include "maicord/ui/text/style.hpp"
#include "maicord/ui/theme/background_color_math.hpp"
namespace maicord {
// Accessibility's Display Name Styles turned off (the official client's displayNameStylesEnabled false): names show no
// style font or effect, except in the profile editor's preview (`preview`), which shows the drafted style. The
// application sets it from its preferences.
inline bool g_ui_display_name_styles_off = false;
// Accessibility's Profile Decorations turned off: avatar decorations, nameplates and profile effects are neither drawn
// nor fetched, except in the profile editor's preview. The application sets it from its preferences.
inline bool g_ui_profile_decorations_off = false;
// The face of display-name font `id`. As in the official client, the retired ids 1, 2, 5 and 9 (Bangers, BioRhyme,
// Compagnon, Ribes) and the default id 11 draw in the normal face; their files stay for theme typography.
inline UiTextFace profile_name_face(u16 id, bool preview = false) noexcept {
    static constexpr UiTextFace faces[] = {
        UiTextFace::normal,     UiTextFace::normal,   UiTextFace::normal,   UiTextFace::cherry_bomb,
        UiTextFace::chicle,     UiTextFace::normal,   UiTextFace::museo,    UiTextFace::medieval,
        UiTextFace::pixelify,   UiTextFace::normal,   UiTextFace::sinistre, UiTextFace::normal,
        UiTextFace::zilla,      UiTextFace::playpen,  UiTextFace::techno,   UiTextFace::new_rocker,
        UiTextFace::kalam,      UiTextFace::teko};
    return id < sizeof(faces) / sizeof(faces[0]) && (preview || !g_ui_display_name_styles_off) ? faces[id]
                                                                                               : UiTextFace::normal;
}
inline UiTextEffect profile_name_effect(const NameStyle& style, bool animate, u64 started_ms = 0,
                                        bool preview = false) noexcept {
    UiTextEffect result{};
    if (g_ui_display_name_styles_off && !preview) return result;
    result.kind = static_cast<u8>(style.effect_id <= 8 ? style.effect_id : 0);
    result.count = minimum<u8>(style.color_count, 8);
    if (result.kind && !result.count) {
        result.count = 1;
        result.colors[0] = 0xFFFFFF;
    }
    result.animate = animate;
    result.started_ms = started_ms;
    for (u32 i = 0; i < style.color_count && i < 8; ++i) result.colors[i] = style.colors[i];
    return result;
}

// Profile theme colours are 0xRRGGBB; the dark/light decision follows the
// primary colour.
constexpr float profile_darkness(u32 rgb) noexcept {
    return 1.f - (.299f * ((rgb >> 16) & 255) + .587f * ((rgb >> 8) & 255) + .114f * (rgb & 255)) / 255.f;
}
constexpr bool profile_theme_dark(u32 primary) noexcept { return profile_darkness(primary) > .5f; }
// CIELAB as chroma.js computes it (D65, its sRGB matrices).
struct ProfileLab {
    double l, a, b;
};
inline ProfileLab profile_lab(u32 rgb) noexcept {
    const Color c = color_from_rgb24(rgb);
    const double r = background_color_linear(c.red), g = background_color_linear(c.green),
                 b = background_color_linear(c.blue);
    const auto f = [](double t) noexcept {
        t = t > 0 ? (t < 1 ? t : 1) : 0;
        return t > .008856452 ? background_color_root(t, 3) : t / .12841855 + .137931034;
    };
    const double x = f((.4124564 * r + .3575761 * g + .1804375 * b) / .95047),
                 y = f(.2126729 * r + .7151522 * g + .0721750 * b),
                 z = f((.0193339 * r + .1191920 * g + .9503041 * b) / 1.08883);
    return {116 * y - 16, 500 * (x - y), 200 * (y - z)};
}
inline u32 profile_from_lab(ProfileLab lab) noexcept {
    const auto f = [](double t) noexcept { return t > .206896552 ? t * t * t : .12841855 * (t - .137931034); };
    const double y0 = (lab.l + 16) / 116;
    const double x = .95047 * f(y0 + lab.a / 500), y = f(y0), z = 1.08883 * f(y0 - lab.b / 200);
    return background_color_pack({background_color_srgb(3.2404542 * x - 1.5371385 * y - .4985314 * z),
                                  background_color_srgb(-.9692660 * x + 1.8760108 * y + .0415560 * z),
                                  background_color_srgb(.0556434 * x - .2040259 * y + 1.0572252 * z), 1});
}
// WCAG contrast (chroma.contrast).
inline double profile_contrast(u32 first, u32 second) noexcept {
    const double a = background_color_luminance(color_from_rgb24(first)),
                 b = background_color_luminance(color_from_rgb24(second));
    return a > b ? (a + .05) / (b + .05) : (b + .05) / (a + .05);
}
// Profile gradient button colour: the primary colour darkened/brightened in Lab
// lightness steps of 18 until its contrast with white is within [7, 10].
inline u32 profile_button_color(u32 primary) noexcept {
    constexpr u32 white = 0xFFFFFF;
    u32 color = primary;
    double contrast = profile_contrast(white, color);
    for (u32 i = 0; i < 100; ++i) {
        const bool low = contrast < 7, high = contrast > 10;
        if (!low && !high) break;
        auto lab = profile_lab(color);
        // White is never darker than the colour: too low darkens, too high brightens.
        lab.l += low ? -18 : 18;
        color = profile_from_lab(lab);
        contrast = profile_contrast(white, color);
    }
    return color;
}
// Profile gradient modal background: the Lab midpoint of primary and secondary
// with its HSL lightness rounded and clamped to [0, .1] (dark) or [.8, 1].
inline u32 profile_modal_background(u32 primary, u32 secondary, bool dark) noexcept {
    const auto p = profile_lab(primary), s = profile_lab(secondary);
    const u32 mix = profile_from_lab({(p.l + s.l) * .5, (p.a + s.a) * .5, (p.b + s.b) * .5});
    auto hsl = background_color_hsl(color_from_rgb24(mix));
    float l = static_cast<float>(static_cast<i32>(hsl.lightness * 100 + .5f)) / 100;
    l = dark ? minimum(l, .1f) : maximum(.8f, minimum(l, 1.f));
    hsl.lightness = l;
    return background_color_pack(background_color_from_hsl(hsl));
}

// An avatar-themed card's colours until its avatar's are read (the official
// client's PRIMARY_530 grey).
inline constexpr u32 kProfileAvatarThemeFallback = 0x41434A;
// Theme size of the avatar picture an avatar-themed card reads its colours from.
inline constexpr float kProfileAvatarThemeDips = 80;

// The per-server profile: guild values win when set, the accent colour is the
// user's. Nitro (premium type 2) profiles are themed; previews show a drafted theme.
struct ProfileDisplay {
    Utf8View bio, pronouns, banner, avatar, decoration;
    // The theme colours of a themed card; with avatar_theme the card has none of
    // its own and takes its avatar's top two colours (ProfileScene::avatar_theme).
    u32 theme[2];
    u64 effect;
    // Banner colour: the first theme colour, else user_profile.accent_color,
    // black included; has_color false when neither, and the card takes its
    // avatar's colour (ProfileScene::avatar_color).
    u32 color;
    bool themed, avatar_theme, has_color, guild_banner, guild_avatar;
};
inline ProfileDisplay profile_display(const UserProfile& p, bool preview = false) noexcept {
    ProfileDisplay d{};
    d.bio = p.guild_bio.bytes ? p.guild_bio.view() : p.bio.view();
    d.pronouns = p.guild_pronouns.bytes ? p.guild_pronouns.view() : p.pronouns.view();
    d.guild_banner = p.guild_id && p.guild_banner.bytes;
    d.banner = d.guild_banner ? p.guild_banner.view() : p.banner.view();
    d.guild_avatar = p.guild_id && p.guild_appearance.avatar.bytes;
    d.avatar = d.guild_avatar ? p.guild_appearance.avatar.view() : p.avatar.view();
    d.decoration = p.guild_appearance.decoration.bytes ? p.guild_appearance.decoration.view()
                                                       : p.user_appearance.decoration.view();
    d.effect = p.guild_effect_sku_id ? p.guild_effect_sku_id : p.effect_sku_id;
    // The theme colours in force: the member profile's list when it has one (a
    // reset list holds none), else the user's.
    const bool colors = p.has_guild_theme || (!p.guild_theme_reset && p.has_theme);
    const u32* theme = p.has_guild_theme ? p.guild_theme_colors : p.theme_colors;
    d.themed = p.premium_type == 2 || (preview && colors);
    d.avatar_theme = d.themed && !colors;
    if (d.themed && colors) {
        d.theme[0] = theme[0];
        d.theme[1] = theme[1];
    }
    // The banner colour is theme_colors[0] ?? accent even without Nitro.
    d.has_color = colors || p.has_accent;
    d.color = colors ? theme[0] : p.accent_color;
    return d;
}
} // namespace maicord
