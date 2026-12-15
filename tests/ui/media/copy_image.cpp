// Copy Image and Copy Link through the system clipboard (captured in memory: the user's clipboard is never opened):
// CF_DIBV5, PNG and CF_HTML in one transaction, their exact payloads, and a refused format that closes the sink. And a
// large PNG a viewer opens decodes whole: the decode scratch grows to its size and returns after.
// The clipboard_system_* functions below replace src/platform/window/win32/clipboard_system.cpp for all of MaiCordTests.
#include "maicord/app/media/account_media.hpp"
#include "../../fixtures/png_growth_fixture.hpp"
#include "maicord/media/image/png.hpp"
#include "maicord/platform/desktop/clipboard_image.hpp"
#include "maicord/platform/window/clipboard.hpp"
#include "maicord/platform/window/win32_clipboard.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/win32_kernel.hpp"
#include "maicord/core/win32_user.hpp"
#include "maicord/sys/gdi.hpp"
namespace maicord {
namespace {
void test_clipboard_image(void (*check)(bool, const char*) noexcept) noexcept {
    // Pure encoders only: tests never replace the real system clipboard.
    constexpr u32 width = 3, height = 2;
    const u8 rgba[width * height * 4]{255, 0, 0, 255, 0, 255, 0, 128, 0, 0, 255, 0,
                                      10, 20, 30, 40, 200, 150, 100, 255, 1, 2, 3, 4};
    u8 png[512]{};
    const u64 png_bytes = clipboard_image_encode_png(rgba, width, height, width * 4, {png, sizeof(png)});
    static PngImage image{};
    static DeflateWorkspace workspace{};
    u8 scanlines[64]{};
    const auto decoded = png_decode_scanlines({png, static_cast<u32>(png_bytes)}, &image, &workspace,
                                              {scanlines, sizeof(scanlines)});
    bool same = decoded.ok() && image.width == width && image.height == height && image.color_type == 6;
    for (u32 y = 0; same && y < height; ++y)
        for (u32 x = 0; x < width * 4; ++x)
            same = same && scanlines[y * image.row_stride + 1 + x] == rgba[y * width * 4 + x];
    check(png_bytes == clipboard_image_png_bytes(width, height) && same,
          "clipboard image: stored-deflate PNG decodes back to identical straight RGBA through the native decoder");
    u8 dib[sizeof(BITMAPV5HEADER) + sizeof(rgba)]{};
    const u64 dib_bytes = clipboard_image_build_dib(rgba, width, height, width * 4, {dib, sizeof(dib)});
    BITMAPV5HEADER header{};
    copy_bytes(&header, dib, sizeof(header));
    bool bottom_up = dib_bytes == sizeof(dib) && header.bV5Height > 0 && header.bV5AlphaMask == 0xff000000u &&
                     header.bV5Compression == BI_BITFIELDS;
    for (u32 y = 0; bottom_up && y < height; ++y)
        for (u32 x = 0; bottom_up && x < width; ++x) {
            const u8* source = rgba + ((height - 1 - y) * width + x) * 4;
            const u8* pixel = dib + sizeof(header) + (y * width + x) * 4;
            bottom_up = pixel[0] == source[2] && pixel[1] == source[1] && pixel[2] == source[0] && pixel[3] == source[3];
        }
    check(bottom_up, "clipboard image: CF_DIBV5 payload is bottom-up BGRA with alpha");
    check(!clipboard_image_encode_png(rgba, width, height, width * 4, {png, 16}) && !clipboard_image_png_bytes(0, 1),
          "clipboard image: capacity limits are handled explicitly");
}
// Captures clipboard transactions in memory: the suite links clipboard_system_* below in place of
// src/platform/window/win32/clipboard_system.cpp, so the user's real clipboard is never opened, emptied or replaced.
struct CapturedClipboard {
    u32 opens, closes, publishes, refuse_at;
    UINT formats[4];
    u8 bytes[4][2048];
    u32 sizes[4];
};
CapturedClipboard g_captured{};
u32 decimal_at(const char* text, u32 at) noexcept {
    u32 value = 0;
    for (u32 index = 0; index < 10; ++index) value = value * 10 + static_cast<u32>(text[at + index] - '0');
    return value;
}
void test_clipboard_publish(void (*check)(bool, const char*) noexcept) noexcept {
    g_captured = {};
    constexpr u32 width = 3, height = 2;
    const u8 rgba[width * height * 4]{255, 0,  0,  255, 0,   255, 0,   128, 0, 0, 255, 0,
                                      10,  20, 30, 40,  200, 150, 100, 255, 1, 2, 3,   4};
    const auto url = utf8_literal("https://cdn.discordapp.com/attachments/1/2/a\"b.png?ex=1&is=2");
    const UINT png_format = RegisterClipboardFormatW(L"PNG");
    const UINT html_format = RegisterClipboardFormatW(L"HTML Format");
    u8 dib[sizeof(BITMAPV5HEADER) + sizeof(rgba)]{};
    u8 png[512]{};
    const u64 dib_bytes = clipboard_image_build_dib(rgba, width, height, width * 4, {dib, sizeof(dib)});
    const u64 png_bytes = clipboard_image_encode_png(rgba, width, height, width * 4, {png, sizeof(png)});
    const bool written = clipboard_write_image(rgba, width, height, width * 4, url);
    check(written && g_captured.opens == 1 && g_captured.closes == 1 && g_captured.publishes == 3 &&
              g_captured.formats[0] == CF_DIBV5 && g_captured.formats[1] == png_format &&
              g_captured.formats[2] == html_format && g_captured.sizes[0] >= dib_bytes &&
              bytes_equal(g_captured.bytes[0], dib, static_cast<u32>(dib_bytes)) &&
              g_captured.sizes[1] >= png_bytes &&
              bytes_equal(g_captured.bytes[1], png, static_cast<u32>(png_bytes)),
          "clipboard publish: Copy Image is one transaction of CF_DIBV5, PNG and HTML Format");
    const auto* html = reinterpret_cast<const char*>(g_captured.bytes[2]);
    const u32 start_html = decimal_at(html, 23), end_html = decimal_at(html, 43);
    const u32 start_fragment = decimal_at(html, 69), end_fragment = decimal_at(html, 93);
    constexpr char fragment[] =
        "<img src=\"https://cdn.discordapp.com/attachments/1/2/a&quot;b.png?ex=1&amp;is=2\">";
    check(written && bytes_equal(html, "Version:0.9\r\n", 13) && start_html == 105 &&
              bytes_equal(html + start_html, "<html>", 6) && end_html + 1 <= g_captured.sizes[2] &&
              html[end_html] == 0 && end_fragment - start_fragment == sizeof(fragment) - 1 &&
              bytes_equal(html + start_fragment, fragment, sizeof(fragment) - 1) &&
              bytes_equal(html + end_fragment, "<!--EndFragment-->", 18),
          "clipboard publish: CF_HTML offsets frame an escaped <img> of the source URL");
    char small[64]{};
    check(!clipboard_html_image_fragment(url, {small, sizeof(small)}) &&
              !clipboard_html_image_fragment(utf8_literal("https://x/\n"), {small, sizeof(small)}),
          "clipboard publish: CF_HTML rejects short capacity and control characters");
    g_captured.publishes = 0;
    check(clipboard_write_utf8(utf8_literal("h\xC3\xA9llo")) && g_captured.opens == 2 &&
              g_captured.publishes == 1 && g_captured.formats[0] == CF_UNICODETEXT &&
              g_captured.sizes[0] >= 6 * sizeof(wchar_t) &&
              reinterpret_cast<const wchar_t*>(g_captured.bytes[0])[1] == L'\x00e9' &&
              reinterpret_cast<const wchar_t*>(g_captured.bytes[0])[5] == 0,
          "clipboard publish: Copy Link writes terminated UTF-16 text through the same sink");
    g_captured.refuse_at = 2;
    check(!clipboard_write_image(rgba, width, height, width * 4, url) && g_captured.opens == 3 &&
              g_captured.closes == 3 && g_captured.publishes == 1,
          "clipboard publish: a refused format fails the transaction and closes the sink");
    g_captured.refuse_at = 0;
    check(!clipboard_write_image(rgba, 0, height, 0, url) && g_captured.opens == 3,
          "clipboard publish: invalid images never open the clipboard");
}
} // namespace
bool clipboard_system_open() noexcept {
    ++g_captured.opens;
    g_captured.publishes = 0;
    return true;
}
bool clipboard_system_publish(UINT format, HGLOBAL data) noexcept {
    auto& captured = g_captured;
    if (captured.publishes >= 4 || captured.publishes + 1 == captured.refuse_at) return false;
    const SIZE_T bytes = GlobalSize(data);
    const void* source = GlobalLock(data);
    if (!source || bytes > sizeof(captured.bytes[0])) {
        if (source) GlobalUnlock(data);
        return false;
    }
    const u32 slot = captured.publishes++;
    captured.formats[slot] = format;
    captured.sizes[slot] = static_cast<u32>(bytes);
    copy_bytes(captured.bytes[slot], source, static_cast<u32>(bytes));
    GlobalUnlock(data);
    GlobalFree(data); // the clipboard owns accepted handles
    return true;
}
void clipboard_system_close() noexcept { ++g_captured.closes; }
void test_copy_image(void (*check)(bool, const char*) noexcept) noexcept {
    test_clipboard_image(check);
    test_clipboard_publish(check);

    AccountMedia media{};
    check(account_media_initialize(&media).ok() && !media.expanded_scanlines,
          "large PNG decode scratch remains absent until needed");
    if (media.started) {
        const auto key = media_asset_attachment(1, MediaAttachmentFormat::png, MediaResolutionTier::px2048);
        const CdnResponseResult policy{{},
                                       {},
                                       2000,
                                       sizeof(kPngGrowthFixture),
                                       200,
                                       CdnResponseDisposition::accept_body,
                                       CdnHttpError::none,
                                       true,
                                       false};
        CdnStaticPngResult decoded;
        cdn_media_pipeline_admit_static_png(&decoded, &media.pipeline, key, policy,
                                            {kPngGrowthFixture, sizeof(kPngGrowthFixture)});
        check(decoded.decoded() && decoded.image.width == 1536 && decoded.image.height == 1536 &&
                  media.expanded_scanlines &&
                  media.pipeline.scanline_capacity >= decoded.image.inflated_bytes &&
                  media.pipeline.scanline_capacity < 7u * 1024u * 1024u,
              "large inline/viewer PNG grows decode scratch to demand without clipboard conversion");
        if (decoded.decoded()) {
            const auto* last =
                decoded.scanlines.data + (1536 - 1) * decoded.image.row_stride + 1 + (1536 - 1) * 3;
            check(last[0] == 255 && last[1] == 0 && last[2] == 0,
                  "large PNG preserves pixels beyond the former preview ceiling");
        }
        const u8* expanded = media.pipeline.scanline_storage;
        check(account_media_trim_scanlines(&media) && !media.expanded_scanlines &&
                  media.pipeline.scanline_storage != expanded && media.pipeline.scanline_capacity < 5u * 1024u * 1024u &&
                  !account_media_trim_scanlines(&media),
              "large PNG decode scratch returns to the lane's own storage before the next command");
        CdnStaticPngResult again;
        cdn_media_pipeline_admit_static_png(&again, &media.pipeline, key, policy,
                                            {kPngGrowthFixture, sizeof(kPngGrowthFixture)});
        check(again.decoded() && media.expanded_scanlines, "a later large PNG grows the scratch again");
        check(account_media_stop(&media, 1000), "large PNG scratch owner releases cleanly");
    }
}
} // namespace maicord
