// Scan QR Code's page (ui/media/qr_scanner.hpp): the viewfinder of Discord's mobile scanner (the code-scanner view's
// defaults with the brand colour): a mask of 0x77 black outside a centred square of three quarters of the smaller side,
// and 50 DIP corner brackets 2 DIPs wide drawn on the square's edges.
#include "maicord/ui/media/qr_scanner.hpp"

#if defined(MAICORD_TOUCH_SHELL)
namespace maicord {

UiRect ui_qr_scanner_frame(const UiQrScanner& s) noexcept {
    const UiRect& v = s.viewport;
    const float half = minimum(ui_rect_width(v), ui_rect_height(v)) * kUiQrScannerFrameFraction * .5f;
    const float x = (v.left + v.right) * .5f, y = (v.top + v.bottom) * .5f;
    return {x - half, y - half, x + half, y + half};
}

UiRect ui_qr_scanner_close(const UiQrScanner& s) noexcept {
    const float left = s.viewport.left + kUiQrScannerCloseInset, top = s.viewport.top + s.top_inset;
    return {left, top, left + kUiQrScannerCloseTarget, top + kUiQrScannerCloseTarget};
}

UiRect ui_qr_scanner_picture(const UiQrScanner& s) noexcept {
    const UiRect& v = s.viewport;
    if (!s.picture_width || !s.picture_height) return v;
    const float width = static_cast<float>(s.picture_width), height = static_cast<float>(s.picture_height);
    const float scale = maximum(ui_rect_width(v) / width, ui_rect_height(v) / height);
    const float half_width = width * scale * .5f, half_height = height * scale * .5f;
    const float x = (v.left + v.right) * .5f, y = (v.top + v.bottom) * .5f;
    return {x - half_width, y - half_height, x + half_width, y + half_height};
}

bool ui_qr_scanner_paint(const UiQrScanner& s, PaintStream* stream) noexcept {
    return paint_stream_push(stream, s.viewport, {0, 0, 0, 1});
}

bool ui_qr_scanner_paint_overlay(const UiQrScanner& s, const Theme& theme, PaintStream* stream) noexcept {
    const UiRect& v = s.viewport;
    const UiRect f = ui_qr_scanner_frame(s);
    const Color mask{0, 0, 0, kUiQrScannerMaskAlpha};
    bool ok = paint_stream_push(stream, v.left, v.top, v.right, f.top, mask) &&
              paint_stream_push(stream, v.left, f.bottom, v.right, v.bottom, mask) &&
              paint_stream_push(stream, v.left, f.top, f.left, f.bottom, mask) &&
              paint_stream_push(stream, f.right, f.top, v.right, f.bottom, mask);
    const Color brand = theme.tokens.accent.brand;
    const float w = kUiQrScannerBracketWidth * .5f, l = kUiQrScannerBracketLength;
    for (u32 corner = 0; ok && corner < 4; ++corner) {
        const bool right = corner & 1, bottom = corner >> 1;
        const float x = right ? f.right : f.left, y = bottom ? f.bottom : f.top;
        const float dx = right ? -l : l, dy = bottom ? -l : l;
        ok = paint_stream_push(stream, minimum(x - w, x + dx), y - w, maximum(x + w, x + dx), y + w, brand) &&
             paint_stream_push(stream, x - w, minimum(y - w, y + dy), x + w, maximum(y + w, y + dy), brand);
    }
    // The close glyph: an X of 14 DIPs in the middle of its target.
    const UiRect c = ui_qr_scanner_close(s);
    const float cx = (c.left + c.right) * .5f, cy = (c.top + c.bottom) * .5f, arm = 7;
    const Color white{1, 1, 1, 1};
    return ok && paint_stream_push_line(stream, {cx - arm, cy - arm}, {cx + arm, cy + arm}, 2, white) &&
           paint_stream_push_line(stream, {cx + arm, cy - arm}, {cx - arm, cy + arm}, 2, white);
}

} // namespace maicord
#endif
