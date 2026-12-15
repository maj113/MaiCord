#pragma once
// The color glyph owner behind D3D11GlyphTextOwner::color; the GPU footprint probes read its resources.
#include "maicord/render/effects/colr_paint.hpp"

#if defined(__ANDROID__)
#include "bitmap_glyph_decoder.hpp"
#endif

namespace maicord {
struct D3D11ColorGlyphOwner {
    ColrPaintProgram program;
    ColrPaintGpu gpu;
    // Direct-mapped dependency hints. Identity includes face and glyph; a
    // collision only causes a rebuild, never reuse with the wrong foreground.
    u32 foreground_hints[256];
#if !defined(_WIN32)
    // The decode, scaled tile and upload copy of one bitmap glyph (a phone's CBDT emoji), rewound after each: its pages
    // stay committed and warm instead of being reserved, faulted in and unmapped again for every emoji.
    Arena bitmap_scratch;
#endif
#if defined(__ANDROID__)
    // The worker that decodes them (bitmap_glyph_decoder.hpp), started with the first; the upload time of the text
    // being built, within the budget the host sets (renderer_set_color_upload_budget; 0 takes the default).
    BitmapGlyphDecoder* decoder;
    BitmapUploadBudget uploads;
    u64 upload_budget_ns;
    u8 prewarm_pages; // glyph atlas pages backed ahead of use (d3d11_glyph_text_prewarm_pages)
#endif
};
} // namespace maicord
