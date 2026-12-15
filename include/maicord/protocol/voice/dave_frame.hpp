#pragma once
#include "maicord/core/slice.hpp"

namespace maicord {
constexpr u32 kDaveFrameTagBytes = 8;
// 255 supplemental bytes minus tag, minimum nonce, size and marker; each
// range requires at least two ULEB128 bytes. This is a wire-format bound.
constexpr u32 kDaveMaximumClearRanges = 121;
struct DaveClearRange {
    u32 offset, bytes;
};
struct DaveFrameView {
    ConstSlice<u8> frame;
    ConstSlice<DaveClearRange> clear_ranges;
    u32 body_bytes, clear_bytes, nonce;
};
// Borrow input and caller range storage of kDaveMaximumClearRanges entries (the
// wire bound, so every valid frame fits); frame, ranges and output are distinct
// valid caller objects. Full validation precedes writes to either output. Keep
// metadata/ranges alive and unchanged through the cryptographic operation.
// False for an unmarked frame too: that is NOT permission for plaintext playback.
// Noncanonical ULEB encodings are accepted as in libdave; overflow is rejected.
bool dave_frame_parse(ConstSlice<u8> frame, DaveClearRange* ranges, DaveFrameView* output) noexcept;
// The next two take only a view that dave_frame_parse published for a live
// frame (so its ranges are ordered and inside the body) and spans sized from
// it: aad holds clear_bytes, cipher body_bytes - clear_bytes. aad/cipher stay
// disjoint from the frame unless cipher is the whole untouched body.
//
// Copy the clear ranges to aad and every other body byte to cipher, in order.
void dave_frame_gather(const DaveFrameView& view, u8* aad, u8* cipher) noexcept;
// Interleave the plaintext that the cipher bytes of a gather into output + clear_bytes became: every gap moves
// down to its place in output (body_bytes) and the clear ranges are copied from the frame, which output does not
// overlap. This does not authenticate.
void dave_frame_spread(const DaveFrameView& view, u8* output) noexcept;
} // namespace maicord
