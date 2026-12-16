#include "../../src/app/android/share_route.hpp"
#include "../../src/platform/desktop/android/content_name.hpp"
#include "../support/test_check.hpp"

// What Android hands MaiCord from other apps, as far as it is pure: web links to Discord become the discord: links
// the navigation takes (share_route.hpp), and nothing else does; Scan QR Code opens only login links and Discord links
// (it opened a product box's Play Store link); content from another app gets a safe file name (content_name.hpp).

namespace maicord {
namespace {

using namespace app_detail;

template <u32 N> ConstSlice<wchar_t> wide(const wchar_t (&text)[N]) noexcept { return {text, N - 1}; }

template <u32 N> bool same(ConstSlice<wchar_t> value, const wchar_t (&expected)[N]) noexcept {
    return value.count == N - 1 && bytes_equal(value.data, expected, (N - 1) * sizeof(wchar_t));
}

bool link_is(ConstSlice<wchar_t> url, ConstSlice<wchar_t> expected) noexcept {
    wchar_t output[256];
    const u32 units = android_discord_link(url, {output, 256});
    return units == expected.count && bytes_equal(output, expected.data, units * sizeof(wchar_t));
}

void test_links() noexcept {
    check(link_is(wide(L"https://discord.gg/abc123"), wide(L"discord://-/invite/abc123")), "discord.gg is an invite");
    check(link_is(wide(L"HTTPS://Discord.GG/abc"), wide(L"discord://-/invite/abc")), "scheme and host in any case");
    check(link_is(wide(L"https://discord.com/invite/abc"), wide(L"discord://discord.com/invite/abc")),
          "discord.com keeps its path");
    check(link_is(wide(L"https://canary.discord.com/channels/1/2/3"), wide(L"discord://canary.discord.com/channels/1/2/3")),
          "a message link of another web host");
    check(link_is(wide(L"http://discordapp.com/channels/@me/2"), wide(L"discord://discordapp.com/channels/@me/2")),
          "plain http and the old host");
    check(link_is(wide(L"discord://-/channels/1/2"), wide(L"discord://-/channels/1/2")), "a discord: link stays");
    check(link_is(wide(L"https://discord.com.evil.example/invite/abc"), {}), "a host that only starts like Discord's");
    check(link_is(wide(L"https://evil.example/discord.gg/abc"), {}), "Discord's host in the path");
    check(link_is(wide(L"https://discord.com"), {}), "no path");
    wchar_t small[8];
    check(!android_discord_link(wide(L"https://discord.gg/abcdefgh"), {small, 8}), "a link that does not fit");
}

bool scanned(const char* text, ScannedCode kind, ConstSlice<wchar_t> link = {}) noexcept {
    wchar_t output[256];
    u32 units = 0;
    return scanned_code_read({text, c_string_length(text)}, {output, 256}, &units) == kind && units == link.count &&
           bytes_equal(output, link.data, units * sizeof(wchar_t));
}

void test_scanned_codes() noexcept {
    check(scanned("https://discord.com/ra/w8KKbDHp4hUdW0Q9yQbVo_0ZFlDDJ2bqcIs5Nr9mpTE", ScannedCode::login),
          "a code: the login link");
    constexpr ScannedCode kLink = ScannedCode::discord_link;
    check(scanned("https://discord.gg/abc123", kLink, wide(L"discord://-/invite/abc123")) &&
              scanned("https://discord.com/invite/abc", kLink, wide(L"discord://discord.com/invite/abc")) &&
              scanned("https://canary.discord.com/channels/1/2/3", kLink,
                      wide(L"discord://canary.discord.com/channels/1/2/3")) &&
              scanned("discord://-/channels/1/2", kLink, wide(L"discord://-/channels/1/2")),
          "a code: Discord's links go to the in-app route");
    const char* refused[]{"https://play.google.com/store/apps/details?id=com.example.headphones",
                          "market://details?id=com.example.headphones",
                          "WH-1000XM5 S/N 1234567",
                          "https://discord.com.evil.example/invite/abc",
                          "https://discord.gg.evil.example/abc",
                          "https://discord.com@evil.example/channels/1/2/3",
                          "https://discord.com@evil.example/ra/abc",
                          "https://user@discord.com/invite/abc",
                          "https://evil.example/discord.gg/abc",
                          "https://evil.example/?u=https://discord.gg/abc",
                          "ftp://discord.gg/abc",
                          ""};
    bool all = true;
    for (const char* text : refused) all = all && scanned(text, ScannedCode::refused);
    check(all, "a code: other links, look-alike hosts, user info and plain text are refused");
}

void test_names() noexcept {
    wchar_t name[kAndroidContentNameUnits];
    check(same({name, android_content_name(wide(L"Holiday.jpg"), utf8_literal("image/jpeg"), name)}, L"Holiday.jpg"),
          "the display name");
    check(same({name, android_content_name(wide(L"a/b\\c\x01.txt"), {}, name)}, L"a_b_c_.txt"),
          "separators and controls replaced");
    check(same({name, android_content_name({}, utf8_literal("image/gif"), name)}, L"image.gif"), "a keyboard GIF");
    check(same({name, android_content_name({}, utf8_literal("video/mp4"), name)}, L"video.mp4"), "a video");
    check(same({name, android_content_name({}, utf8_literal("image/x-portable"), name)}, L"image"), "another image");
    check(same({name, android_content_name({}, utf8_literal("image/pngx"), name)}, L"image"), "a type is matched whole");
    check(same({name, android_content_name({}, {}, name)}, L"file"), "no type");
    wchar_t long_name[300];
    for (wchar_t& unit : long_name) unit = L'a';
    check(same({name, android_content_name({long_name, 300}, utf8_literal("text/plain"), name)}, L"text.txt"),
          "a name too long for the record");
}

} // namespace
} // namespace maicord

MAICORD_TEST_ENTRY(maicord_android_intents_entry) {
    using namespace maicord;
    test_links();
    test_scanned_codes();
    test_names();
    test_exit(g_failures, "android_intents");
}
