#pragma once
#include "maicord/media/core/asset.hpp"
#include "maicord/ui/core/paint.hpp"

namespace maicord {

// Scan QR Code's page on a touch screen, as Discord's mobile scanner (a full-screen camera view with no header) looks:
// the camera's picture filling the window on black, a dimmed mask around the viewfinder (a square of three quarters of
// the window's smaller side, centred) whose corners carry brand-coloured brackets, and a close button at the top start
// under the status bar. The renderer draws it over everything while it is active.
inline constexpr float kUiQrScannerFrameFraction = .75f;
inline constexpr float kUiQrScannerBracketLength = 50, kUiQrScannerBracketWidth = 2; // DIPs
inline constexpr float kUiQrScannerMaskAlpha = 0x77 / 255.f;
inline constexpr float kUiQrScannerCloseInset = 8, kUiQrScannerCloseTarget = 48;

struct UiQrScanner {
    UiRect viewport;   // the window, DIPs
    float top_inset;   // the status bar's height (the close button sits under it)
    MediaAssetKey picture; // the camera's picture in the preview media atlas
    u32 picture_width, picture_height; // upright, 0 before the first picture
    u32 revision;      // changes with every field above
    bool active;
};

// The viewfinder: a square of kUiQrScannerFrameFraction of the viewport's smaller side, centred.
UiRect ui_qr_scanner_frame(const UiQrScanner& scanner) noexcept;
// The close button's touch target (its glyph is centred in it).
UiRect ui_qr_scanner_close(const UiQrScanner& scanner) noexcept;
// Where the picture draws: scaled to cover the viewport and centred (its overflow is clipped to the viewport).
UiRect ui_qr_scanner_picture(const UiQrScanner& scanner) noexcept;
// The black ground, under the picture.
bool ui_qr_scanner_paint(const UiQrScanner& scanner, PaintStream* stream) noexcept;
// Over the picture: the mask, the brackets and the close glyph (white).
bool ui_qr_scanner_paint_overlay(const UiQrScanner& scanner, const Theme& theme, PaintStream* stream) noexcept;

} // namespace maicord
