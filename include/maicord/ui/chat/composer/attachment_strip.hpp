#pragma once

#include "maicord/media/core/asset_key.hpp"
#include "maicord/ui/core/geometry.hpp"
#include "maicord/ui/core/paint.hpp"
#include "maicord/ui/theme/theme.hpp"

namespace maicord {
struct UiTextOutput;
enum class UiIcon : u8;

// Composer upload area: a horizontally scrolling row of fixed 200 x 200 tiles
// inside the input surface, each with its media (contain-fit thumbnail or
// file-type icon), filename and a top-right action bar. Pure geometry, paint
// and text; the host owns drafts and thumbnails.
inline constexpr u32 kUiComposerAttachmentMaximum = 10;

// Classifier order: image/video MIME families, then extension classes. Unknown
// names use the generic file card.
enum class UiAttachmentFileKind : u8 {
    unknown,
    image,
    video,
    audio,
    archive,
    code,
    document,
    spreadsheet,
    webcode,
    acrobat,
};
UiAttachmentFileKind ui_attachment_file_kind(Utf8View filename) noexcept;
UiIcon ui_attachment_file_icon(UiAttachmentFileKind kind) noexcept;
// Lower-case ASCII extension (at most 8 bytes) without the dot; zero when absent.
u32 ui_attachment_file_extension(const Utf8View& filename, const Slice<char>& output) noexcept;
// "12 B", "3.4 KB", "56 MB", "1.2 GB" (binary units).
u32 ui_attachment_format_size(u64 bytes, Slice<char> output) noexcept;
// "<name> is 27.3 MB, over the 10 MB limit." (sizes with one decimal, trailing ".0" dropped). When the size would
// read like the limit ("10 MB") the exact count follows instead ("10485761 bytes"); unknown (zero) bytes read
// "<name> is over the 10 MB limit."; an unknown (zero) limit reads "over Discord's limit"; an empty name reads
// "This file". The name is cut at 96 bytes on a scalar boundary.
u32 ui_attachment_over_limit_text(Utf8View name, u64 bytes, u64 limit, Slice<char> output) noexcept;
// "0:07", "12:34", "1:02:03".
u32 ui_attachment_format_duration(u32 milliseconds, Slice<char> output) noexcept;

enum class UiComposerAttachmentPhase : u8 {
    preparing, // The picker/clipboard is still preparing files; click cancels.
    waiting,
    uploading,
    ready,
    failed,
};

enum class UiComposerAttachmentPart : u8 { none, tile, retry, spoiler, edit, remove };

struct UiComposerAttachmentTile {
    u64 id;
    Utf8View filename;
    u64 bytes;
    u64 uploaded_bytes;
    // Valid when a thumbnail may be resident in the preview atlas.
    MediaAssetKey preview;
    u32 duration_ms;
    UiAttachmentFileKind kind;
    UiComposerAttachmentPhase phase;
    bool spoiler;
    bool described;
    bool animated;
    bool preview_ready;
    bool can_retry;
};

struct UiComposerAttachmentStripStyle {
    float tile = 200;
    float padding = 8;
    float gap = 24;
    float leading = 10;
    float top = 16;
    float bottom = 8;
    float trailing = 30;
    float name_height = 18;
    float name_gap = 8;
    float action = 28;
    float action_padding = 3;
    float tag_height = 16;
    float progress = 3;
    float icon = 48;
};

inline constexpr UiComposerAttachmentStripStyle kUiComposerAttachmentStripStyle{};

constexpr float ui_composer_attachment_strip_height() noexcept {
    return kUiComposerAttachmentStripStyle.top + kUiComposerAttachmentStripStyle.tile +
           kUiComposerAttachmentStripStyle.bottom;
}

inline constexpr u32 kUiComposerAttachmentButtons = 4;
inline constexpr u32 kUiComposerAttachmentTags = 4;
struct UiComposerAttachmentTag {
    UiRect rectangle;
    Utf8View text;
};
struct UiComposerAttachmentTileGeometry {
    UiRect card;
    UiRect media;
    UiRect name;
    UiRect size;
    UiRect actions;
    UiRect progress;
    UiRect buttons[kUiComposerAttachmentButtons];
    UiComposerAttachmentPart parts[kUiComposerAttachmentButtons];
    u32 button_count;
};

float ui_composer_attachment_strip_content_width(u32 count) noexcept;
float ui_composer_attachment_strip_clamp_scroll(const UiRect& strip, u32 count, float scroll) noexcept;
// Smallest scroll change that shows the whole tile (and its action bar).
float ui_composer_attachment_strip_reveal(UiRect strip, u32 count, u32 index, float scroll) noexcept;
UiComposerAttachmentTileGeometry ui_composer_attachment_tile_geometry(const UiRect& strip,
                                                                      const UiComposerAttachmentTile& tile,
                                                                      u32 index, float scroll) noexcept;
// Media rule: object-fit contain, centred, never upscaled past 2x.
UiRect ui_composer_attachment_fit(UiRect media, u32 width, u32 height) noexcept;
// Spoilered upload media blur with a 44 px deviation (CSS blur(44px)) and keep
// the SPOILER tag; small thumbnails cap the deviation at a quarter of their
// shorter side so they stay a soft image instead of a flat fill.
inline constexpr float kUiComposerAttachmentSpoilerBlur = 44.f;
// Gaussian standard deviation (DIPs) the renderer applies to a fitted
// thumbnail; zero for tiles that are not spoilered.
float ui_composer_attachment_thumbnail_blur(const UiComposerAttachmentTile& tile, UiRect fitted) noexcept;
// Bottom-left pills: duration or GIF, ALT, SPOILER. Text views point at
// literals or duration_storage, which must outlive their use.
u32 ui_composer_attachment_tile_tags(const UiComposerAttachmentTile& tile, const UiRect& media,
                                     const Slice<UiComposerAttachmentTag>& output, const Slice<char>& duration_storage) noexcept;

struct UiComposerAttachmentHit {
    u32 index;
    UiComposerAttachmentPart part;
};
inline constexpr u32 kUiComposerAttachmentNoTile = 0xffffffffu;
UiComposerAttachmentHit ui_composer_attachment_strip_hit(UiRect strip, ConstSlice<UiComposerAttachmentTile> tiles,
                                                         float scroll, float x, float y) noexcept;

struct UiComposerAttachmentStripView {
    ConstSlice<UiComposerAttachmentTile> tiles;
    UiRect strip;
    float scroll;
    u32 hovered;
    UiComposerAttachmentPart hovered_part;
    u32 selected;
    bool focus_visible;
#if defined(MAICORD_TOUCH_SHELL)
    // The touch shell's strip (ui_composer_touch_strip_*): the paint, text and thumbnail functions take its geometry,
    // its tiles drawn at `opacity` (g_ui_composer_touch_strip.shown while it opens), a preparing tile's spinner at
    // `spinner_phase`.
    bool touch;
    float opacity;
    u8 spinner_phase;
#endif
    UiWidgetReference owner;
};

#if defined(MAICORD_TOUCH_SHELL)
// The touch shell's strip (Discord Android's), over the composer box. A tap on a tile opens its sheet, on its button
// removes it; a horizontal drag scrolls the row.
inline constexpr float kUiComposerTouchStripTile = 60, kUiComposerTouchStripGap = 8, kUiComposerTouchStripLeading = 12,
                       kUiComposerTouchStripTop = 8, kUiComposerTouchStripBottom = 12, kUiComposerTouchStripRadius = 8,
                       kUiComposerTouchStripRemove = 20, kUiComposerTouchStripRemoveX = 8, kUiComposerTouchStripRemoveY = 4,
                       kUiComposerTouchStripTarget = 36;
inline constexpr float kUiComposerTouchStripHeight =
    kUiComposerTouchStripTop + kUiComposerTouchStripTile + kUiComposerTouchStripBottom;
// The strip opens and closes (Discord's layout animation): its height and its tiles' opacity follow `shown` from 0 to
// 1 over kUiComposerTouchStripMotionUs, eased out (cubic). Once a host moves it (`hosted`,
// ui_composer_touch_strip_step, laying the shell out at each step), the empty strip stays while it closes after its
// last tile went; the scene, the composer's height and the paint read it. Without a host (the probes) it rests open.
inline constexpr u64 kUiComposerTouchStripMotionUs = 200'000;
// `spinner_phase`: the loading spinners' step (the frame clock's, while ui_composer_touch_strip_spinning).
struct UiComposerTouchStripMotion {
    float shown = 1, from = 1, to = 1;
    u64 start_us;
    bool hosted;
    u8 spinner_phase;
};
inline constinit UiComposerTouchStripMotion g_ui_composer_touch_strip{};
inline float ui_composer_touch_strip_height() noexcept {
    return kUiComposerTouchStripHeight * g_ui_composer_touch_strip.shown;
}
// The empty strip closing (it keeps its row).
inline bool ui_composer_touch_strip_closing() noexcept {
    return g_ui_composer_touch_strip.hosted && g_ui_composer_touch_strip.shown > 0;
}
// Moves `motion` toward open (`tiles`) or closed at now_us: a change of side starts from where it is; `jump` (another
// conversation, reduced motion) puts it there at once. True while it moves.
bool ui_composer_touch_strip_step(UiComposerTouchStripMotion* motion, bool tiles, bool jump, u64 now_us) noexcept;
float ui_composer_touch_strip_clamp_scroll(const UiRect& strip, u32 count, float scroll) noexcept;
float ui_composer_touch_strip_reveal(const UiRect& strip, u32 count, u32 index, float scroll) noexcept;
// card and media: the tile; actions: its remove button; buttons[0]: the button's target.
UiComposerAttachmentTileGeometry ui_composer_touch_tile_geometry(const UiRect& strip,
                                                                 const UiComposerAttachmentTile& tile, u32 index,
                                                                 float scroll) noexcept;
UiComposerAttachmentHit ui_composer_touch_strip_hit(const UiRect& strip, ConstSlice<UiComposerAttachmentTile> tiles,
                                                    float scroll, float x, float y) noexcept;
// A thumbnail `width` x `height` covering `tile` (centred; the tile clips it).
UiRect ui_composer_touch_strip_cover(const UiRect& tile, u32 width, u32 height) noexcept;
// The strip shows a tile the picker prepares without a picture: its loading spinner turns.
bool ui_composer_touch_strip_spinning(const UiComposerAttachmentStripView& view) noexcept;
#endif
// Cards, media wells, file icons and spoiler veils: drawn below thumbnails.
bool ui_composer_attachment_strip_paint_base(const UiComposerAttachmentStripView& view, const Theme& theme,
                                             PaintStream* paint) noexcept;
// Tags, progress, failure outline, selection ring and the action bar: drawn
// above thumbnails and below text.
bool ui_composer_attachment_strip_paint_overlay(const UiComposerAttachmentStripView& view, const Theme& theme,
                                                PaintStream* paint) noexcept;
bool ui_composer_attachment_strip_text(const UiComposerAttachmentStripView& view, const Theme& theme,
                                       UiTextOutput* output) noexcept;
// Visible media wells that should show a resident thumbnail; spoilered tiles
// show theirs blurred (ui_composer_attachment_thumbnail_blur).
bool ui_composer_attachment_thumbnail_visible(const UiComposerAttachmentStripView& view, u32 index,
                                              UiRect* media, UiRect* clip) noexcept;

} // namespace maicord
