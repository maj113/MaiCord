#pragma once

#include "maicord/render/effects/colr_program.hpp"

namespace maicord {
// Licensed artwork from the same pinned Twemoji revision as the Unicode
// identity table, compiled at build time (tools/generate_regional_flag_bundle.py
// documents the record) into one binary record per flag: its filled layers in
// paint order, each a fill, a fill rule and either SVG path commands in tenths
// of the 36-unit view box or a circle or ellipse. The records ship as one deflate
// stream that the first request inflates for the process lifetime (into private
// pages; inflated_block.hpp), so a record stays valid and readable from any thread.
// Absent for unsupported sequences; no network work.
inline constexpr u32 kRegionalFlagMaximumRecordBytes = 18 * 1024;
ConstSlice<u8> regional_flag_bundled_record(u16 sequence) noexcept;

// Hundredths of a view-box unit per stored path number (the generator's PATH_UNIT).
inline constexpr u32 kRegionalFlagPathUnit = 10;
inline constexpr u32 kRegionalFlagMaximumLayers = 64;
inline constexpr u32 kRegionalFlagMaximumCommands = 2048;
// Flags are compiled for (and rasterized into) 64 px cells of the 36-unit viewBox.
inline constexpr float kRegionalFlagPixelsPerUnit = 64.f / 36;

struct RegionalFlagLayer {
    // The path: its commands (letters and number counts), their zero end, then its x and y number streams; empty
    // for a circle or ellipse.
    ConstSlice<u8> path;
    u32 command_bytes, x_bytes; // Of path: the commands before their zero end, and the x stream.
    ColrColor color;
    float cx, cy, rx, ry, rotation;
    GlyphFillRule fill_rule;
    u32 command_bound; // Conservative outline command count.
};
struct RegionalFlagArt {
    RegionalFlagLayer layers[kRegionalFlagMaximumLayers];
    u32 count;
};

// The layers borrow the record; outlines follow the SVG path rules the sources were written in. The record is a
// bundled one (regional_flag_bundled_record), which tools/generate_regional_flag_bundle.py checked when it made the
// bundle, so the parser does not check it again. An outline takes a layer that regional_flag_record_parse made.
void regional_flag_record_parse(ConstSlice<u8> record, RegionalFlagArt* output) noexcept;
bool regional_flag_layer_outline(const RegionalFlagLayer& layer, GlyphOutline* output) noexcept;
bool regional_flag_compile(const RegionalFlagArt& art, ColrPaintProgram* program) noexcept;

} // namespace maicord
