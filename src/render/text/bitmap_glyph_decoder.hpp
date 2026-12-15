#pragma once
// Android: the colour bitmap glyphs (a phone's CBDT emoji) of the expression keyboard decode on a worker thread. A
// text build asks for a glyph it does not have, leaves it out while the worker decodes its PNG and scales it, and
// uploads the tile in a later build: a fling through rows of new emoji then costs the frame an upload per emoji, not a
// PNG decode. Requests the last two builds did not ask for again (rows scrolled away) drop before they decode, and the
// newest decode first. A fling's landing rows are prefetched: their requests decode before any other and stay until
// the next fling replaces them.
#include "maicord/text/opentype/bitmap_color.hpp"

namespace maicord {

struct BitmapGlyphDecoder;

enum class BitmapGlyphDecode : u8 {
    missing, // never asked for (or dropped): bitmap_glyph_decoder_queue asks
    pending, // queued or decoding: the build leaves the glyph out for now
    ready,   // *tile holds the decoded glyph until bitmap_glyph_decoder_finish
    absent,  // the face has no image for the glyph
    failed,  // the image did not decode
    here,    // larger than a slot holds: the caller decodes it itself
};

// The decoder (made, with its thread, on the first call; null when the thread cannot start) starts a text build: the
// requests of the two latest builds are the ones still wanted.
void bitmap_glyph_decoder_begin_build(BitmapGlyphDecoder** decoder) noexcept;
// The request for glyph `key`, which this build wants again. A finished one names its slot in *slot; the caller frees
// it with bitmap_glyph_decoder_finish once it has the tile.
BitmapGlyphDecode bitmap_glyph_decoder_find(BitmapGlyphDecoder* decoder, u64 key, BitmapColorGlyph* tile,
                                            u32* slot) noexcept;
// Queues the decode of `key` (`glyph` of `font` at `pixels_per_em`) in a free slot, or one whose decode no build took;
// a build's request also takes a prefetch's slot. None when every slot is busy (a later build asks again). A prefetch
// (a fling's landing rows) decodes before the builds' requests and is not dropped until the fling ends. The font's
// bytes must outlive the decoder.
void bitmap_glyph_decoder_queue(BitmapGlyphDecoder* decoder, u64 key, const CbdtFont& font, u16 glyph,
                                float pixels_per_em, bool prefetch) noexcept;
// A fling starts: its prefetch replaces the last one's.
void bitmap_glyph_decoder_begin_prefetch(BitmapGlyphDecoder* decoder) noexcept;
// The fling came to rest: its requests become plain ones, wanted by the current build (the rows show now).
void bitmap_glyph_decoder_end_prefetch(BitmapGlyphDecoder* decoder) noexcept;
void bitmap_glyph_decoder_finish(BitmapGlyphDecoder* decoder, u32 slot) noexcept;
// Whether a decode finished since the latest build began: only then can a build draw more than the last one.
bool bitmap_glyph_decoder_ready(const BitmapGlyphDecoder* decoder) noexcept;
// Stops and joins the thread and frees every slot. Before the fonts the requests read are released.
void bitmap_glyph_decoder_release(BitmapGlyphDecoder** decoder) noexcept;

// The time a text build may spend uploading decoded emoji: it uploads while what it spent plus the next upload's
// expected cost (the running mean of those before) stays within the budget, and always at least one. A frame whose
// uploads run slow uploads fewer; a quick one, or one at rest with a larger budget, catches up at once.
struct BitmapUploadBudget {
    u64 budget_ns, spent_ns, mean_ns;
};
void bitmap_upload_budget_begin(BitmapUploadBudget* budget, u64 budget_ns) noexcept;
bool bitmap_upload_budget_allows(const BitmapUploadBudget& budget) noexcept;
void bitmap_upload_budget_spend(BitmapUploadBudget* budget, u64 ns) noexcept;

} // namespace maicord
