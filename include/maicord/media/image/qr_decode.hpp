#pragma once

#include "maicord/core/slice.hpp"

namespace maicord {

// Reads one QR Model 2 symbol (ISO/IEC 18004) of versions 1 to 10, at any error-correction level, from a camera's luma
// plane: its numeric, alphanumeric and byte segments in order (ECI designators, structured append and FNC1 headers are
// skipped; a Kanji segment fails the symbol). Dark modules on a light ground only. One call per frame, in the caller's
// QrDecoder: nothing is allocated.
inline constexpr u32 kQrDecodeMaximumWidth = 1280;
inline constexpr u32 kQrDecodeMaximumBlocks = 160 * 90;
inline constexpr u32 kQrDecoderBytes = 27 * 1024;

// The two luma picture sizes the camera gives Scan QR Code (platform/capture/camera_capture.hpp).
enum class QrFrameSize : u8 {
    hd,  // 1280 x 720
    vga, // 640 x 480
};

struct QrFrame {
    const u8* pixels; // row y starts at pixels + y * (width + padding), one byte per pixel
    QrFrameSize size;
    u32 padding; // the bytes after each row's pixels
};

enum class QrDecodeError : u8 {
    none,
    no_symbol,        // fewer than three finder patterns
    unreadable,       // finder patterns, but no symbol decoded from them
    output_too_small, // a symbol decoded whose payload is longer than the output
};

struct QrDecodeResult {
    u32 bytes;
    QrDecodeError error;

    constexpr bool ok() const noexcept { return error == QrDecodeError::none; }
};

// The working memory of qr_decode; its content does not outlive a call.
struct QrDecoder {
    alignas(16) u8 storage[kQrDecoderBytes];
};

// Writes the payload of the symbol the frame shows into `payload`; a failed call may leave any bytes there.
QrDecodeResult qr_decode(QrDecoder* decoder, const QrFrame& frame, Slice<u8> payload) noexcept;

} // namespace maicord
