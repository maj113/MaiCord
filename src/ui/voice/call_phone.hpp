#pragma once
#include "maicord/ui/voice/call_scene.hpp"
#include "maicord/ui/kit/scene_kit.hpp"

#if defined(MAICORD_TOUCH_SHELL)
// A phone's voice panel (UiCallPhone; internal to call_scene.cpp): its layout, tiles, hits, paint and labels.
namespace maicord::call_phone {
// The header, drawer, tile area and controls of s.phone in `viewport`.
void layout(UiCallScene& s, const UiRect& viewport) noexcept;
// The tiles of s.participants in s.stage (s.scroll clamped to their extent).
void place_tiles(UiCallScene& s) noexcept;
UiCallHit hit(const UiCallScene& s, float x, float y) noexcept;
// The point lies on your own tile while it shows your camera (ui_call_scene_zoom_tile).
bool zoom_tile_contains(const UiCallScene& s, float x, float y) noexcept;
bool tile_media(const UiCallScene& s, u32 index, UiCallTileMedia* output) noexcept;
bool paint(const UiCallScene& s, const Theme& theme, PaintStream* paint) noexcept;
bool paint_foreground(const UiCallScene& s, const Theme& theme, PaintStream* paint) noexcept;
bool text(const UiCallScene& s, const Theme& theme, UiTextOutput* out) noexcept;
// A raised drawer row's label (`row`: UiCallDrawerRow order).
Utf8View row_label(u32 row) noexcept;
} // namespace maicord::call_phone
#endif
