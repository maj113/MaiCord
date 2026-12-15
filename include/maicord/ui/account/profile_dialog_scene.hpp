#pragma once
#include "maicord/model/user/image_crop.hpp"
#include "maicord/ui/widgets/button.hpp"
#include "maicord/ui/widgets/button_keyboard.hpp"
#include "maicord/ui/account/profile_media.hpp"
#include "maicord/ui/text/measure_cache.hpp"
#include "maicord/ui/text/presentation.hpp"

namespace maicord {

// Modal dialogs of the profile editor, drawn above its settings page:
// the "Edit Image" cropper for avatar and banner uploads, and the
// avatar decoration / profile effect / nameplate pickers. The host owns all values and
// requests; the scene is a retained projection with hit testing.
enum class UiProfileDialogKind : u8 { none, crop, decoration, effect, nameplate };
enum class UiProfileDialogAction : u8 {
    none,
    close,
    cancel,
    apply,
    rotate,
    reset,
    // The zoom slider track or thumb (drag through ui_profile_dialog_zoom_at).
    zoom,
    // The crop viewport (drag pans the image).
    pan,
    // A picker tile; the part's source is the item index.
    item,
};

// One picker tile: zero sku is "None". The thumbnail comes from the CDN.
struct UiProfileDialogItem {
    u64 sku;
    Utf8View label;
    ProfileString<384> url;
    bool animated, owned;
    MediaAssetKey key;
};
inline constexpr u32 kUiProfileDialogItemCapacity = 96;

struct UiProfileDialogContent {
    UiProfileDialogKind kind;
    Utf8View title, apply_label;
    // Crop: the picked image in the preview atlas and the crop state. The
    // scene lays out the viewport and writes it back to crop_viewport; the host keeps zoom and offset.
    MediaAssetKey image;
    ImageCropState crop;
    bool image_ready;
    // Pickers: tiles and the selected one; the preview shows the avatar
    // (and its decoration) or the effect over a mini profile card.
    ConstSlice<UiProfileDialogItem> items;
    u32 selected;
    // Pickers: the avatar the decoration previews on (url + key, circular)
    // and the label under the large preview.
    ProfileMedia avatar;
    Utf8View preview_label;
    Utf8View status;
    bool busy, failed, can_apply, can_reset;
#if defined(MAICORD_TOUCH_SHELL)
    // A touch page of its own, as Discord's mobile pickers and image editor: the whole viewport (the window clear of
    // the system bars) with no scrim or corner, 48-DIP buttons, close and zoom slider a finger holds.
    bool page;
#endif
};

struct UiProfileDialogPart {
    UiWidgetHandle widget;
    u32 style;
    Utf8View text;
    UiProfileDialogAction action;
    u16 source;
    u8 role;
};
// The most parts any dialog lays out: a picker's frame, grid, section header,
// at most 7 rows of 3 visible tiles, previews, status and buttons come to
// about 35.
inline constexpr u32 kUiProfileDialogPartCapacity = 64;

struct UiProfileDialogScene {
    UiWidgetManager widgets;
    UiWidget widget_storage[kUiProfileDialogPartCapacity + 4];
    UiLayoutNode node_storage[kUiProfileDialogPartCapacity + 4];
    UiProfileDialogPart parts[kUiProfileDialogPartCapacity];
    u32 part_count;
    UiProfileDialogContent content;
    UiTextMeasureCache* measure;
    UiButtonKeyboard keyboard;
    UiRect viewport, rectangle, crop_viewport, slider_track, grid_viewport;
    float grid_scroll, grid_height;
    u32 revision;
    bool active, focus_visible, failed; // failed: a part could not be added during the last update
};

// The crop editor area for a viewport: the host lays its ImageCropState out
// in this size (image_crop_begin / image_crop_resize) before updating.
UiRect ui_profile_dialog_crop_editor(const UiRect& viewport) noexcept;
#if defined(MAICORD_TOUCH_SHELL)
// The crop editor area of a touch page (UiProfileDialogContent::page) in `viewport`.
UiRect ui_profile_dialog_crop_editor_page(const UiRect& viewport) noexcept;
#endif
// Opens (or refreshes) the dialog for `content`; strings and items are
// borrowed until the next update.
bool ui_profile_dialog_update(UiProfileDialogScene* scene, const UiProfileDialogContent& content,
                              const UiRect& viewport) noexcept;
void ui_profile_dialog_close(UiProfileDialogScene* scene) noexcept;
UiWidgetHandle ui_profile_dialog_hit_test(const UiProfileDialogScene& scene, float x, float y) noexcept;
UiProfileDialogAction ui_profile_dialog_action(const UiProfileDialogScene& scene, UiWidgetHandle widget,
                                               u32* source = nullptr) noexcept;
// Zoom slider value in [0, 1] at a pointer x.
float ui_profile_dialog_zoom_at(const UiProfileDialogScene& scene, float x) noexcept;
bool ui_profile_dialog_scroll(UiProfileDialogScene* scene, float delta) noexcept;
// Media in draw order, one per call: the cursor starts at 0 and the walk ends at false.
bool ui_profile_dialog_next_media(const UiProfileDialogScene& scene, u32* cursor, ProfileMedia* output) noexcept;
bool ui_profile_dialog_paint(const UiProfileDialogScene& scene, const Theme& theme, PaintStream* paint) noexcept;
// Over the media: crop mask edge, slider and selection rings.
bool ui_profile_dialog_foreground(const UiProfileDialogScene& scene, const Theme& theme,
                                  PaintStream* paint) noexcept;
bool ui_profile_dialog_text_output(const UiProfileDialogScene& scene, const Theme& theme,
                                   UiTextOutput* output) noexcept;

} // namespace maicord
