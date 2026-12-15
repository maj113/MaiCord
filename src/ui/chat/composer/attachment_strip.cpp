#include "maicord/ui/chat/composer/attachment_strip.hpp"

#include "maicord/core/decimal.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/utf.hpp"
#include "maicord/ui/theme/background_presentation.hpp"
#include "maicord/ui/theme/background_surface.hpp"
#include "maicord/ui/theme/foreground_color.hpp"
#include "maicord/ui/widgets/icon.hpp"
#include "maicord/ui/text/presentation.hpp"
#include "maicord/ui/text/style.hpp"
#include "maicord/media/core/asset.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/ui/theme/touch_table.hpp"
#include "maicord/ui/widgets/spinner.hpp"
#endif

namespace maicord {
namespace {
constexpr const UiComposerAttachmentStripStyle& style = kUiComposerAttachmentStripStyle;
// Longest file name quoted in an over-limit notice, cut on a scalar boundary (the composer label's length).
constexpr u32 kUiAttachmentOverLimitNameBytes = 96;

struct Extension {
    char name[7];
    u8 bytes;
    template<usize N> constexpr Extension(const char (&text)[N]) noexcept : name{}, bytes(N - 1) {
        static_assert(N <= 8);
        for (usize i = 0; i + 1 < N; ++i) name[i] = text[i];
    }
};
static_assert(sizeof(Extension) == 8);

bool extension_in(const Utf8View& extension, const Extension* list, u32 count) noexcept {
    for (u32 i = 0; i < count; ++i) {
        if (utf8_equal(extension, Utf8View{list[i].name, list[i].bytes})) return true;
    }
    return false;
}

template<u32 N> bool extension_in(const Utf8View& extension, const Extension (&list)[N]) noexcept {
    return extension_in(extension, list, N);
}

u32 append(const Slice<char>& output, u32 used, const char* text) noexcept {
    for (u32 i = 0; text[i] && used < output.count; ++i) output[used++] = text[i];
    return used;
}

u32 append_bytes(const Slice<char>& output, u32 used, const char* text, u32 bytes) noexcept {
    for (u32 i = 0; i < bytes && used < output.count; ++i) output[used++] = text[i];
    return used;
}

u32 append_unsigned(const Slice<char>& output, u32 used, u64 value, u32 minimum_digits = 1) noexcept {
    char digits[20];
    const u32 count = decimal_write(digits, value);
    for (u32 pad = count; pad < minimum_digits && used < output.count; ++pad) output[used++] = '0';
    return append_bytes(output, used, digits, count);
}

// Binary units: one decimal below ten units (always, with `always_decimal`; a zero decimal is dropped), whole
// numbers above.
u32 format_size(u64 bytes, const Slice<char>& output, bool always_decimal) noexcept {
    static constexpr const char* units[]{" KB", " MB", " GB", " TB"};
    if (bytes < 1024) return append(output, append_unsigned(output, 0, bytes), " B");
    u32 unit = 0;
    u64 scale = 1024;
    while (unit < 3 && bytes >= scale * 1024) {
        scale *= 1024;
        ++unit;
    }
    const u64 tenths = (bytes * 10 + scale / 2) / scale;
    u32 used = 0;
    if (tenths < 100 || always_decimal) {
        used = append_unsigned(output, used, tenths / 10);
        if (tenths % 10) {
            used = append(output, used, ".");
            used = append_unsigned(output, used, tenths % 10);
        }
    } else {
        used = append_unsigned(output, used, (tenths + 5) / 10);
    }
    return append(output, used, units[unit]);
}

UiRect centered(const UiRect& area, float extent) noexcept {
    extent = minimum(extent, minimum(ui_rect_width(area), ui_rect_height(area)));
    const float x = (area.left + area.right - extent) * .5f;
    const float y = (area.top + area.bottom - extent) * .5f;
    return {x, y, x + extent, y + extent};
}

// Spoilered thumbnails are still drawn; the renderer blurs them.
bool shows_thumbnail(const UiComposerAttachmentTile& tile) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    // A touch strip's preparing tile shows its photo (the media sheet's thumbnail) when it has one.
    return tile.preview_ready && media_asset_key_valid(tile.preview);
#else
    return tile.preview_ready && media_asset_key_valid(tile.preview) &&
           tile.phase != UiComposerAttachmentPhase::preparing;
#endif
}

UiIcon placeholder_icon(const UiComposerAttachmentTile& tile) noexcept {
    if (tile.phase == UiComposerAttachmentPhase::preparing) return UiIcon::sending;
    if (tile.spoiler) return UiIcon::eye_off;
    return ui_attachment_file_icon(tile.kind);
}

UiIcon button_icon(const UiComposerAttachmentTile& tile, UiComposerAttachmentPart part) noexcept {
    switch (part) {
    case UiComposerAttachmentPart::retry: return UiIcon::retry;
    case UiComposerAttachmentPart::spoiler: return tile.spoiler ? UiIcon::eye_off : UiIcon::eye;
    case UiComposerAttachmentPart::edit: return UiIcon::edit;
    default: return UiIcon::trash;
    }
}

// The upload's progress bar: its track, then the uploaded share of the file filled.
bool paint_progress(PaintStream* paint, const UiComposerAttachmentTile& tile, const UiRect& bar, Color track,
                    Color fill, float radius) noexcept {
    const float fraction =
        tile.bytes ? minimum(1.f, static_cast<float>(static_cast<double>(tile.uploaded_bytes) /
                                                     static_cast<double>(tile.bytes)))
                   : 0.f;
    return paint_stream_push_rounded(paint, bar, track, radius) &&
           (fraction <= 0 || paint_stream_push_rounded(paint, bar.left, bar.top,
                                                       bar.left + ui_rect_width(bar) * fraction, bar.bottom, fill,
                                                       radius));
}

// Status replaces the size while transfer state matters.
u32 status_text(const UiComposerAttachmentTile& tile, const Slice<char>& output) noexcept {
    switch (tile.phase) {
    case UiComposerAttachmentPhase::preparing: return 0;
    case UiComposerAttachmentPhase::failed: return append(output, 0, "Failed");
    case UiComposerAttachmentPhase::uploading: {
        const u64 percent =
            tile.bytes ? minimum<u64>(100, static_cast<u64>(static_cast<double>(tile.uploaded_bytes) * 100.0 /
                                                            static_cast<double>(tile.bytes)))
                       : 0;
        return append(output, append_unsigned(output, 0, percent), "%");
    }
    default: return ui_attachment_format_size(tile.bytes, output);
    }
}

// Pills hold short ASCII labels; size them without a measuring service.
float tag_width(Utf8View text, float height) noexcept {
    return static_cast<float>(text.bytes) * 6.5f + height * .5f;
}

float status_width(u32 bytes) noexcept { return bytes ? static_cast<float>(bytes) * 7.f + 6.f : 0.f; }

} // namespace

u32 ui_attachment_file_extension(const Utf8View& filename, const Slice<char>& output) noexcept {
    u32 dot = filename.bytes;
    while (dot && filename.data[dot - 1] != '.' && filename.data[dot - 1] != '/' && filename.data[dot - 1] != '\\')
        --dot;
    if (!dot || filename.data[dot - 1] != '.' || dot == filename.bytes || filename.bytes - dot > 8 ||
        filename.bytes - dot > output.count)
        return 0;
    const u32 bytes = filename.bytes - dot;
    for (u32 i = 0; i < bytes; ++i) {
        const char c = filename.data[dot + i];
        if (static_cast<u8>(c) >= 0x80) return 0;
        output[i] = c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
    }
    return bytes;
}

UiAttachmentFileKind ui_attachment_file_kind(Utf8View filename) noexcept {
    char lowered[8];
    const Utf8View extension{lowered, ui_attachment_file_extension(filename, {lowered, 8})};
    if (!extension.bytes) return UiAttachmentFileKind::unknown;
    // svg counts as web code, so web code is tested before the image family.
    static constexpr Extension webcode[]{"html", "xhtml", "htm", "xml", "xsd", "css", "styl", "svg"};
    static constexpr Extension image[]{"png", "jpg", "jpeg", "jfif", "gif", "webp", "avif", "bmp",
                                         "heic", "heif", "tif", "tiff", "ico", "apng"};
    static constexpr Extension video[]{"mp4", "m4v", "mov", "webm", "mkv", "avi", "wmv", "ogv", "3gp"};
    static constexpr Extension acrobat[]{"pdf"};
    static constexpr Extension archive[]{"rar", "zip", "7z", "tar", "gz", "tgz", "bz2", "xz", "zst"};
    static constexpr Extension code[]{"c",    "cc",   "cpp",  "cxx", "h",    "hh",  "hpp",   "hxx",
                                        "cs",   "js",   "jsx",  "mjs", "ts",   "tsx", "py",    "json",
                                        "sh",   "bash", "ps1",  "bat", "cmd",  "yaml", "yml",  "lua",
                                        "rs",   "go",   "java", "kt",  "rb",   "php", "pl",    "sql",
                                        "toml", "ini",  "cfg",  "swift", "m",  "mm",  "asm",   "s",
                                        "zig",  "hs",   "dart", "vue", "glsl", "hlsl", "cmake", "diff",
                                        "patch"};
    static constexpr Extension document[]{"txt", "rtf", "doc", "docx", "md", "pages", "ppt", "pptx",
                                            "pptm", "key", "log", "odt", "odp"};
    static constexpr Extension spreadsheet[]{"xls", "xlsx", "numbers", "csv", "ods", "tsv"};
    static constexpr Extension audio[]{"mp3", "ogg", "opus", "wav", "aiff", "aif", "flac", "m4a", "aac", "wma"};
    if (extension_in(extension, webcode)) return UiAttachmentFileKind::webcode;
    if (extension_in(extension, image)) return UiAttachmentFileKind::image;
    if (extension_in(extension, video)) return UiAttachmentFileKind::video;
    if (extension_in(extension, acrobat)) return UiAttachmentFileKind::acrobat;
    if (extension_in(extension, archive)) return UiAttachmentFileKind::archive;
    if (extension_in(extension, code)) return UiAttachmentFileKind::code;
    if (extension_in(extension, document)) return UiAttachmentFileKind::document;
    if (extension_in(extension, spreadsheet)) return UiAttachmentFileKind::spreadsheet;
    if (extension_in(extension, audio)) return UiAttachmentFileKind::audio;
    return UiAttachmentFileKind::unknown;
}

UiIcon ui_attachment_file_icon(UiAttachmentFileKind kind) noexcept {
    switch (kind) {
    case UiAttachmentFileKind::image: return UiIcon::image;
    case UiAttachmentFileKind::video: return UiIcon::file_video;
    case UiAttachmentFileKind::audio: return UiIcon::file_audio;
    case UiAttachmentFileKind::archive: return UiIcon::file_archive;
    case UiAttachmentFileKind::code:
    case UiAttachmentFileKind::webcode: return UiIcon::code;
    case UiAttachmentFileKind::document:
    case UiAttachmentFileKind::spreadsheet:
    case UiAttachmentFileKind::acrobat: return UiIcon::file_text;
    default: return UiIcon::file;
    }
}

u32 ui_attachment_format_size(u64 bytes, Slice<char> output) noexcept {
    return format_size(bytes, output, false);
}

u32 ui_attachment_over_limit_text(Utf8View name, u64 bytes, u64 limit, Slice<char> output) noexcept {
    char size[24], cap[24];
    const u32 size_bytes = format_size(bytes, {size, 24}, true);
    const u32 cap_bytes = limit ? format_size(limit, {cap, 24}, true) : 0;
    const u32 name_bytes = utf8_truncated_length(name, kUiAttachmentOverLimitNameBytes);
    u32 used = name_bytes ? append_bytes(output, 0, name.data, name_bytes) : append(output, 0, "This file");
    if (!bytes) {
        used = append(output, used, " is over ");
    } else {
        used = append(output, used, " is ");
        // Just over the limit both round to the same text; the exact count shows how far over.
        if (size_bytes == cap_bytes && bytes_equal(size, cap, size_bytes)) {
            used = append_unsigned(output, used, bytes);
            used = append(output, used, " bytes");
        } else {
            used = append_bytes(output, used, size, size_bytes);
        }
        used = append(output, used, ", over ");
    }
    if (limit) {
        used = append(output, used, "the ");
        used = append_bytes(output, used, cap, cap_bytes);
        used = append(output, used, " limit");
    } else {
        used = append(output, used, "Discord's limit");
    }
    return append(output, used, ".");
}

u32 ui_attachment_format_duration(u32 milliseconds, Slice<char> output) noexcept {
    const u32 seconds = (milliseconds + 500) / 1000;
    const u32 hours = seconds / 3600, minutes = seconds / 60 % 60, remainder = seconds % 60;
    u32 used = 0;
    if (hours) {
        used = append_unsigned(output, used, hours);
        used = append(output, used, ":");
        used = append_unsigned(output, used, minutes, 2);
    } else {
        used = append_unsigned(output, used, minutes);
    }
    used = append(output, used, ":");
    return append_unsigned(output, used, remainder, 2);
}

float ui_composer_attachment_strip_content_width(u32 count) noexcept {
    if (!count) return 0;
    return style.leading + static_cast<float>(count) * style.tile + static_cast<float>(count - 1) * style.gap +
           style.trailing;
}

float ui_composer_attachment_strip_clamp_scroll(const UiRect& strip, u32 count, float scroll) noexcept {
    const float overflow =
        maximum(0.f, ui_composer_attachment_strip_content_width(count) - ui_rect_width(strip));
    return scroll != scroll ? 0.f : minimum(overflow, maximum(0.f, scroll));
}

float ui_composer_attachment_strip_reveal(UiRect strip, u32 count, u32 index, float scroll) noexcept {
    if (index >= count) return ui_composer_attachment_strip_clamp_scroll(strip, count, scroll);
    const float left = style.leading + static_cast<float>(index) * (style.tile + style.gap);
    // The action bar overhangs the tile's end edge by a quarter of its width.
    const float right = left + style.tile + style.gap;
    const float width = ui_rect_width(strip);
    if (left - style.leading < scroll) scroll = left - style.leading;
    else if (right > scroll + width) scroll = right - width;
    return ui_composer_attachment_strip_clamp_scroll(strip, count, scroll);
}

UiComposerAttachmentTileGeometry ui_composer_attachment_tile_geometry(const UiRect& strip, const UiComposerAttachmentTile& tile,
                                                                      u32 index, float scroll) noexcept {
    UiComposerAttachmentTileGeometry geometry{};
    const float left = strip.left + style.leading - scroll + static_cast<float>(index) * (style.tile + style.gap);
    const float top = strip.top + style.top;
    geometry.card = {left, top, left + style.tile, top + style.tile};
    const UiRect inner = ui_rect_shrink(geometry.card, style.padding);
    geometry.name = {inner.left, inner.bottom - style.name_height, inner.right, inner.bottom};
    geometry.media = {inner.left, inner.top, inner.right, geometry.name.top - style.name_gap};
    char status[24];
    const float size_width = minimum(ui_rect_width(inner) * .5f, status_width(status_text(tile, {status, 24})));
    geometry.size = {geometry.name.right - size_width, geometry.name.top, geometry.name.right, geometry.name.bottom};
    if (size_width > 0) geometry.name.right = geometry.size.left - 4;
    if (tile.phase == UiComposerAttachmentPhase::uploading || tile.phase == UiComposerAttachmentPhase::waiting)
        geometry.progress = {geometry.media.left + 6, geometry.media.bottom - 6 - style.progress,
                             geometry.media.right - 6, geometry.media.bottom - 6};
    if (tile.phase == UiComposerAttachmentPhase::preparing) return geometry;
    if (tile.can_retry) geometry.parts[geometry.button_count++] = UiComposerAttachmentPart::retry;
    geometry.parts[geometry.button_count++] = UiComposerAttachmentPart::spoiler;
    geometry.parts[geometry.button_count++] = UiComposerAttachmentPart::edit;
    geometry.parts[geometry.button_count++] = UiComposerAttachmentPart::remove;
    const float bar_width =
        static_cast<float>(geometry.button_count) * style.action + style.action_padding * 2;
    const float bar_height = style.action + style.action_padding * 2;
    // The bar is offset by (25%, -25%) of its own size.
    const float bar_right = geometry.card.right + bar_width * .25f;
    const float bar_top = geometry.card.top - bar_height * .25f;
    geometry.actions = {bar_right - bar_width, bar_top, bar_right, bar_top + bar_height};
    for (u32 i = 0; i < geometry.button_count; ++i) {
        const float x = geometry.actions.left + style.action_padding + static_cast<float>(i) * style.action;
        const float y = geometry.actions.top + style.action_padding;
        geometry.buttons[i] = {x, y, x + style.action, y + style.action};
    }
    return geometry;
}

UiRect ui_composer_attachment_fit(UiRect media, u32 width, u32 height) noexcept {
    if (!width || !height || !ui_rect_has_area(media)) return {};
    const float scale = minimum(2.f, minimum(ui_rect_width(media) / static_cast<float>(width),
                                             ui_rect_height(media) / static_cast<float>(height)));
    const float w = static_cast<float>(width) * scale, h = static_cast<float>(height) * scale;
    const float x = (media.left + media.right - w) * .5f, y = (media.top + media.bottom - h) * .5f;
    return {x, y, x + w, y + h};
}

float ui_composer_attachment_thumbnail_blur(const UiComposerAttachmentTile& tile, UiRect fitted) noexcept {
    if (!tile.spoiler || !ui_rect_has_area(fitted)) return 0;
    return minimum(kUiComposerAttachmentSpoilerBlur, minimum(ui_rect_width(fitted), ui_rect_height(fitted)) * .25f);
}

u32 ui_composer_attachment_tile_tags(const UiComposerAttachmentTile& tile, const UiRect& media,
                                     const Slice<UiComposerAttachmentTag>& output, const Slice<char>& duration_storage) noexcept {
    if (tile.phase == UiComposerAttachmentPhase::preparing) return 0;
    Utf8View labels[kUiComposerAttachmentTags];
    u32 count = 0;
    if (tile.kind == UiAttachmentFileKind::video && tile.duration_ms) {
        const u32 bytes = ui_attachment_format_duration(tile.duration_ms, duration_storage);
        if (bytes) labels[count++] = {duration_storage.data, bytes};
    } else if (tile.animated) {
        labels[count++] = utf8_literal("GIF");
    }
    if (tile.described) labels[count++] = utf8_literal("ALT");
    if (tile.spoiler) labels[count++] = utf8_literal("SPOILER");
    u32 written = 0;
    float x = media.left + 6;
    const float bottom = media.bottom - 6 - (tile.phase == UiComposerAttachmentPhase::uploading ||
                                                     tile.phase == UiComposerAttachmentPhase::waiting
                                                 ? style.progress + 4
                                                 : 0);
    for (u32 i = 0; i < count && written < output.count; ++i) {
        const float width = tag_width(labels[i], style.tag_height);
        if (x + width > media.right - 6) break;
        output[written++] = {{x, bottom - style.tag_height, x + width, bottom}, labels[i]};
        x += width + 4;
    }
    return written;
}

UiComposerAttachmentHit ui_composer_attachment_strip_hit(UiRect strip, ConstSlice<UiComposerAttachmentTile> tiles,
                                                         float scroll, float x, float y) noexcept {
    if (!ui_rect_contains(strip, x, y))
        return {kUiComposerAttachmentNoTile, UiComposerAttachmentPart::none};
    // Later action bars overlap earlier gaps; buttons take precedence over cards.
    for (u32 i = 0; i < tiles.count; ++i) {
        const auto geometry = ui_composer_attachment_tile_geometry(strip, tiles[i], i, scroll);
        for (u32 b = 0; b < geometry.button_count; ++b)
            if (ui_rect_contains(geometry.buttons[b], x, y)) return {i, geometry.parts[b]};
    }
    for (u32 i = 0; i < tiles.count; ++i) {
        const auto geometry = ui_composer_attachment_tile_geometry(strip, tiles[i], i, scroll);
        if (ui_rect_contains(geometry.card, x, y) || ui_rect_contains(geometry.actions, x, y))
            return {i, UiComposerAttachmentPart::tile};
    }
    return {kUiComposerAttachmentNoTile, UiComposerAttachmentPart::none};
}

#if defined(MAICORD_TOUCH_SHELL)
float ui_composer_touch_strip_clamp_scroll(const UiRect& strip, u32 count, float scroll) noexcept {
    const float content = count ? 2 * kUiComposerTouchStripLeading + static_cast<float>(count) * kUiComposerTouchStripTile +
                                      static_cast<float>(count - 1) * kUiComposerTouchStripGap
                                : 0.f;
    const float overflow = maximum(0.f, content - ui_rect_width(strip));
    return scroll != scroll ? 0.f : minimum(overflow, maximum(0.f, scroll));
}

float ui_composer_touch_strip_reveal(const UiRect& strip, u32 count, u32 index, float scroll) noexcept {
    if (index < count) {
        const float left = static_cast<float>(index) * (kUiComposerTouchStripTile + kUiComposerTouchStripGap);
        const float right = left + kUiComposerTouchStripTile + 2 * kUiComposerTouchStripLeading;
        scroll = left < scroll ? left : right > scroll + ui_rect_width(strip) ? right - ui_rect_width(strip) : scroll;
    }
    return ui_composer_touch_strip_clamp_scroll(strip, count, scroll);
}

UiComposerAttachmentTileGeometry ui_composer_touch_tile_geometry(const UiRect& strip,
                                                                 const UiComposerAttachmentTile& tile, u32 index,
                                                                 float scroll) noexcept {
    UiComposerAttachmentTileGeometry geometry{};
    const float left = strip.left + kUiComposerTouchStripLeading - scroll +
                       static_cast<float>(index) * (kUiComposerTouchStripTile + kUiComposerTouchStripGap);
    // The tiles keep to the strip's bottom: they rise from behind the box as it opens.
    const float top = strip.bottom - kUiComposerTouchStripBottom - kUiComposerTouchStripTile;
    geometry.card = geometry.media = {left, top, left + kUiComposerTouchStripTile, top + kUiComposerTouchStripTile};
    if (tile.phase == UiComposerAttachmentPhase::uploading || tile.phase == UiComposerAttachmentPhase::waiting)
        geometry.progress = {left + 6, geometry.card.bottom - 6 - kUiComposerAttachmentStripStyle.progress,
                             geometry.card.right - 6, geometry.card.bottom - 6};
    // A preparing tile has its remove button too (Discord's picked tile): it cancels the picker's work on it.
    const float x = geometry.card.right - kUiComposerTouchStripRemoveX, y = top + kUiComposerTouchStripRemoveY;
    const float button = kUiComposerTouchStripRemove * .5f, target = kUiComposerTouchStripTarget * .5f;
    geometry.actions = {x - button, y - button, x + button, y + button};
    geometry.buttons[0] = {x - target, y - target, x + target, y + target};
    geometry.parts[0] = UiComposerAttachmentPart::remove;
    geometry.button_count = 1;
    return geometry;
}

UiComposerAttachmentHit ui_composer_touch_strip_hit(const UiRect& strip, ConstSlice<UiComposerAttachmentTile> tiles,
                                                    float scroll, float x, float y) noexcept {
    if (!ui_rect_contains(strip, x, y))
        return {kUiComposerAttachmentNoTile, UiComposerAttachmentPart::none};
    // A remove button's target reaches over the next tile's gap: the buttons first.
    for (u32 pass = 0; pass < 2; ++pass)
        for (u32 i = 0; i < tiles.count; ++i) {
            const auto geometry = ui_composer_touch_tile_geometry(strip, tiles[i], i, scroll);
            if (!pass && geometry.button_count && ui_rect_contains(geometry.buttons[0], x, y))
                return {i, UiComposerAttachmentPart::remove};
            if (pass && ui_rect_contains(geometry.card, x, y)) return {i, UiComposerAttachmentPart::tile};
        }
    return {kUiComposerAttachmentNoTile, UiComposerAttachmentPart::none};
}

UiRect ui_composer_touch_strip_cover(const UiRect& tile, u32 width, u32 height) noexcept {
    if (!width || !height) return {};
    const float scale = maximum(ui_rect_width(tile) / static_cast<float>(width),
                                ui_rect_height(tile) / static_cast<float>(height));
    const float w = static_cast<float>(width) * scale, h = static_cast<float>(height) * scale;
    const float x = (tile.left + tile.right - w) * .5f, y = (tile.top + tile.bottom - h) * .5f;
    return {x, y, x + w, y + h};
}

bool ui_composer_touch_strip_step(UiComposerTouchStripMotion* motion, bool tiles, bool jump, u64 now_us) noexcept {
    const float target = tiles ? 1.f : 0.f;
    if (motion->to != target) {
        motion->from = motion->shown;
        motion->to = target;
        motion->start_us = now_us;
    }
    if (jump || now_us >= motion->start_us + kUiComposerTouchStripMotionUs) motion->shown = target;
    else {
        const float t = static_cast<float>(now_us - motion->start_us) / static_cast<float>(kUiComposerTouchStripMotionUs),
                    rest = 1 - t;
        motion->shown = motion->from + (target - motion->from) * (1 - rest * rest * rest);
    }
    motion->hosted = true;
    return motion->shown != target;
}

namespace {
// What the touch strip draws in: its full height up from its bottom, so tiles rising while it opens show whole (they
// fade in) instead of cut at its top edge.
UiRect touch_strip_clip(const UiComposerAttachmentStripView& view) noexcept {
    return {view.strip.left, minimum(view.strip.top, view.strip.bottom - kUiComposerTouchStripHeight), view.strip.right,
            view.strip.bottom};
}

// The touch strip's tiles: a card (the picture covers it, a file shows its icon, a file the picker prepares the
// loading spinner), then over the pictures the upload's progress, a failed upload's outline and the remove button: a
// light disc in a ring of the page's colour, an X in it; all at the view's opacity.
bool touch_strip_paint(const UiComposerAttachmentStripView& view, const Theme& theme, PaintStream* paint,
                       bool overlay) noexcept {
    const UiRect clip = touch_strip_clip(view);
    if (!view.tiles.count || !ui_rect_has_area(view.strip) || view.opacity <= 0) return true;
    const auto colors = ui_touch_table_colors(theme);
    const auto fade = [&](Color color) noexcept {
        color.alpha *= view.opacity;
        return color;
    };
    if (!paint_stream_push_clip(paint, clip)) return false;
    bool ok = true;
    for (u32 i = 0; ok && i < view.tiles.count; ++i) {
        const auto& tile = view.tiles[i];
        const auto geometry = ui_composer_touch_tile_geometry(view.strip, tile, i, view.scroll);
        if (!ui_rect_intersects(geometry.card, clip) && !ui_rect_intersects(geometry.actions, clip))
            continue;
        if (!overlay) {
            const Color ink = fade(ui_foreground_color(theme, colors.muted));
            const UiRect glyph = centered(geometry.card, kUiTouchTileGlyph);
            ok = paint_stream_push_rounded(paint, geometry.card, fade(colors.card), kUiComposerTouchStripRadius) &&
                 (shows_thumbnail(tile) ||
                  (tile.phase == UiComposerAttachmentPhase::preparing
                       ? ui_spinner_paint(paint, glyph, ink, view.spinner_phase)
                       : ui_icon_paint(paint, placeholder_icon(tile), glyph, ink)));
            continue;
        }
        if (ui_rect_has_area(geometry.progress))
            ok = paint_progress(paint, tile, geometry.progress, fade(theme.tokens.overlay.dense),
                                fade(theme.tokens.emphasis.fill), theme.scale.radius_full);
        if (ok && tile.phase == UiComposerAttachmentPhase::failed)
            ok = paint_stream_push_rounded_border(paint, geometry.card, Color{}, fade(theme.tokens.accent.danger),
                                                  kUiComposerTouchStripRadius, 2);
        if (ok && geometry.button_count)
            ok = paint_stream_push_rounded_border(paint, ui_rect_shrink(geometry.actions, -2), fade(colors.label),
                                                  fade(theme.base_lowest), kUiComposerTouchStripRemove * .5f + 2, 2) &&
                 ui_icon_paint(paint, UiIcon::close, centered(geometry.actions, 14),
                               fade(ui_foreground_color(theme, theme.base_lowest)));
    }
    return paint_stream_pop_clip(paint) && ok;
}
} // namespace

bool ui_composer_touch_strip_spinning(const UiComposerAttachmentStripView& view) noexcept {
    if (!view.touch || !ui_rect_has_area(view.strip) || view.opacity <= 0) return false;
    for (u32 i = 0; i < view.tiles.count; ++i)
        if (view.tiles[i].phase == UiComposerAttachmentPhase::preparing && !shows_thumbnail(view.tiles[i]))
            return true;
    return false;
}
#endif

bool ui_composer_attachment_thumbnail_visible(const UiComposerAttachmentStripView& view, u32 index, UiRect* media,
                                              UiRect* clip) noexcept {
    if (index >= view.tiles.count || !shows_thumbnail(view.tiles[index])) return false;
#if defined(MAICORD_TOUCH_SHELL)
    const auto geometry = view.touch
                              ? ui_composer_touch_tile_geometry(view.strip, view.tiles[index], index, view.scroll)
                              : ui_composer_attachment_tile_geometry(view.strip, view.tiles[index], index, view.scroll);
    const UiRect visible = ui_rect_intersection(geometry.media, view.touch ? touch_strip_clip(view) : view.strip);
#else
    const auto geometry = ui_composer_attachment_tile_geometry(view.strip, view.tiles[index], index, view.scroll);
    const UiRect visible = ui_rect_intersection(geometry.media, view.strip);
#endif
    if (!ui_rect_has_area(visible)) return false;
    if (media) *media = geometry.media;
    if (clip) *clip = visible;
    return true;
}

namespace {
// The cards and placeholder icons under the thumbnails, or (overlay) the tags, progress, focus ring and action bar
// over them.
bool paint_strip(const UiComposerAttachmentStripView& view, const Theme& theme, PaintStream* paint,
                 bool overlay) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    if (view.touch) return touch_strip_paint(view, theme, paint, overlay);
#endif
    if (!view.tiles.count || !ui_rect_has_area(view.strip)) return true;
    if (!paint_stream_push_clip(paint, view.strip)) return false;
    bool ok = true;
    for (u32 i = 0; ok && i < view.tiles.count; ++i) {
        const auto& tile = view.tiles[i];
        const auto geometry = ui_composer_attachment_tile_geometry(view.strip, tile, i, view.scroll);
        if (!ui_rect_intersects(geometry.card, view.strip) &&
            (!overlay || !ui_rect_intersects(geometry.actions, view.strip)))
            continue;
        if (!overlay) {
            const Color border = tile.phase == UiComposerAttachmentPhase::failed ? theme.tokens.accent.danger
                                 : view.hovered == i                             ? theme.tokens.border.strong
                                                                                 : theme.tokens.border.subtle;
            ok = ui_background_paint_surface(paint, geometry.card, theme, theme.surface, border,
                                             theme.scale.radius_sm, 1, .9f, UiBackgroundSurfaceMode::gradient,
                                             UiBackgroundTier::highest, UiBackgroundBorderTone::semantic) &&
                 paint_stream_push_rounded(paint, geometry.media, theme.base_lowest, theme.scale.radius_sm);
            if (ok && !shows_thumbnail(tile)) {
                const Color ink = tile.spoiler ? theme.text_primary : ui_background_muted_text_color(theme);
                ok = ui_icon_paint(paint, placeholder_icon(tile), centered(geometry.media, style.icon),
                                   ui_foreground_color(theme, ink));
            }
            continue;
        }
        UiComposerAttachmentTag tags[kUiComposerAttachmentTags];
        char duration[16];
        const u32 tag_count =
            ui_composer_attachment_tile_tags(tile, geometry.media, {tags, kUiComposerAttachmentTags}, {duration, 16});
        for (u32 t = 0; ok && t < tag_count; ++t)
            ok = paint_stream_push_rounded(paint, tags[t].rectangle, theme.tokens.overlay.dense, theme.scale.radius_xs);
        if (ok && ui_rect_has_area(geometry.progress))
            ok = paint_progress(paint, tile, geometry.progress, theme.tokens.overlay.dense,
                                theme.tokens.emphasis.fill, theme.scale.radius_full);
        if (ok && view.selected == i && view.focus_visible)
            ok = paint_stream_push_rounded_border(paint, geometry.card.left - 2, geometry.card.top - 2,
                                                  geometry.card.right + 2, geometry.card.bottom + 2, Color{},
                                                  theme.tokens.border.focus, theme.scale.radius_sm + 2, 2);
        if (ok && geometry.button_count) {
            ok = ui_background_paint_surface(paint, geometry.actions, theme, theme.base_lower,
                                             theme.tokens.border.subtle, theme.scale.radius_sm, 1, .9f,
                                             UiBackgroundSurfaceMode::gradient, UiBackgroundTier::highest,
                                             UiBackgroundBorderTone::semantic);
            for (u32 b = 0; ok && b < geometry.button_count; ++b) {
                const auto part = geometry.parts[b];
                const bool hot = view.hovered == i && view.hovered_part == part;
                const UiRect button = geometry.buttons[b];
                if (hot)
                    ok = paint_stream_push_rounded(paint, button, theme.tokens.state.hover, theme.scale.radius_xs);
                const Color ink = part == UiComposerAttachmentPart::remove && hot ? theme.tokens.text.danger
                                  : part == UiComposerAttachmentPart::spoiler && tile.spoiler
                                      ? theme.tokens.text.link
                                  : hot ? theme.text_primary
                                        : ui_background_muted_text_color(theme);
                if (ok)
                    ok = ui_icon_paint(paint, button_icon(tile, part), centered(button, ui_icon_button_extent(20)),
                                       ui_foreground_color(theme, ink));
            }
        }
    }
    return paint_stream_pop_clip(paint) && ok;
}
} // namespace

bool ui_composer_attachment_strip_paint_base(const UiComposerAttachmentStripView& view, const Theme& theme,
                                             PaintStream* paint) noexcept {
    return paint_strip(view, theme, paint, false);
}
bool ui_composer_attachment_strip_paint_overlay(const UiComposerAttachmentStripView& view, const Theme& theme,
                                                PaintStream* paint) noexcept {
    return paint_strip(view, theme, paint, true);
}

bool ui_composer_attachment_strip_text(const UiComposerAttachmentStripView& view, const Theme& theme,
                                       UiTextOutput* output) noexcept {
#if defined(MAICORD_TOUCH_SHELL)
    // The touch strip's tiles carry no text.
    if (view.touch) return true;
#endif
    for (u32 i = 0; i < view.tiles.count; ++i) {
        const auto& tile = view.tiles[i];
        const auto geometry = ui_composer_attachment_tile_geometry(view.strip, tile, i, view.scroll);
        const UiRect visible = ui_rect_intersection(geometry.card, view.strip);
        if (!ui_rect_has_area(visible)) continue;
        const Utf8View name = tile.phase == UiComposerAttachmentPhase::preparing && !tile.filename.bytes
                                  ? utf8_literal("Preparing files\xE2\x80\xA6")
                                  : tile.filename;
        const UiRect name_clip = ui_rect_intersection(geometry.name, view.strip);
        if (name.bytes && ui_rect_has_area(name_clip) &&
            !ui_text_output_push(output, {name, view.owner, geometry.name, name_clip, theme.text_primary,
                                          text_style_subtext, UiTextAlignment::start, UiTextAlignment::center,
                                          TextWrapping::no_wrap, TextOverflow::ellipsis}))
            return false;
        char status[24];
        const u32 status_bytes = status_text(tile, {status, 24});
        const UiRect size_clip = ui_rect_intersection(geometry.size, view.strip);
        if (status_bytes && ui_rect_has_area(size_clip) &&
            !ui_text_output_push_owned(
                output, {{status, status_bytes}, view.owner, geometry.size, size_clip,
                         tile.phase == UiComposerAttachmentPhase::failed ? theme.tokens.text.danger
                                                                         : ui_background_muted_text_color(theme),
                         text_style_subtext, UiTextAlignment::end, UiTextAlignment::center, TextWrapping::no_wrap,
                         TextOverflow::clip}))
            return false;
        UiComposerAttachmentTag tags[kUiComposerAttachmentTags];
        char duration[16];
        const u32 tag_count =
            ui_composer_attachment_tile_tags(tile, geometry.media, {tags, kUiComposerAttachmentTags}, {duration, 16});
        for (u32 t = 0; t < tag_count; ++t) {
            const UiRect clip = ui_rect_intersection(tags[t].rectangle, view.strip);
            if (!ui_rect_has_area(clip)) continue;
            if (!ui_text_output_push_owned(output, {tags[t].text, view.owner, tags[t].rectangle, clip,
                                                    theme.tokens.text.on_accent, text_style_subtext | text_style_bold,
                                                    UiTextAlignment::center, UiTextAlignment::center,
                                                    TextWrapping::no_wrap, TextOverflow::clip}))
                return false;
        }
    }
    return true;
}

} // namespace maicord
