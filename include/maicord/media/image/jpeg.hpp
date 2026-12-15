#pragma once

#include "maicord/core/slice.hpp"

namespace maicord {

inline constexpr u32 kJpegEncodedMaximumBytes = 2u * 1'024u * 1'024u;
inline constexpr u16 kJpegDimensionMaximum = 512;
inline constexpr u32 kJpegComponentMaximum = 4;
inline constexpr u32 kJpegTableMaximum = 4;
inline constexpr u32 kJpegProgressiveScanMaximum = 64;
inline constexpr u32 kJpegIccChunkMaximum = 255;
inline constexpr u32 kJpegIccProfileMaximumBytes = 1u * 1'024u * 1'024u;
inline constexpr u32 kJpegIccCurveEntryMaximum = 4'096;
inline constexpr u32 kJpegIccCurveChannelCount = 3;
inline constexpr u32 kJpegIccInputChannelMaximum = 4;
inline constexpr u32 kJpegIccLutGridMaximum = 16;
inline constexpr u32 kJpegIccLutClutEntryMaximum = kJpegIccLutGridMaximum * kJpegIccLutGridMaximum *
                                                   kJpegIccLutGridMaximum * kJpegIccLutGridMaximum *
                                                   kJpegIccCurveChannelCount;
inline constexpr u32 kJpegIccEntryMaximum =
    (kJpegIccInputChannelMaximum + kJpegIccCurveChannelCount) * kJpegIccCurveEntryMaximum +
    kJpegIccLutClutEntryMaximum;
inline constexpr u32 kJpegCoefficientBlockMaximum =
    kJpegComponentMaximum * (kJpegDimensionMaximum / 8u) * (kJpegDimensionMaximum / 8u);

enum class JpegColorTransform : u8 {
    grayscale,
    ycbcr,
    rgb,
    // Chromium-compatible inverted CMYK; also assumed when APP14 is absent.
    cmyk,
    ycck,
};

// CIPA Exif Orientation tag values. The names describe which stored edge
// occupies the visual top/left position.
enum class JpegOrientation : u8 {
    top_left = 1,
    top_right = 2,
    bottom_right = 3,
    bottom_left = 4,
    left_top = 5,
    right_top = 6,
    right_bottom = 7,
    left_bottom = 8,
};

enum class JpegIccDisposition : u8 {
    none,
    applied,
    incomplete_ignored,
    malformed_ignored,
    unsupported_ignored,
};

enum class JpegIccCurveKind : u8 { identity, parametric, table };

enum class JpegIccTransformKind : u8 { none, matrix_trc, gray_trc, lut };

enum class JpegIccPcs : u8 { xyz, lab };

struct JpegIccCurve {
    // ICC parametric curves are normalized to the skcms-compatible form:
    // x < d ? c*x+f : (a*x+b)^g+e. Table offsets are u16 indices.
    float g;
    float a;
    float b;
    float c;
    float d;
    float e;
    float f;
    u32 table_offset;
    u16 table_count;
    JpegIccCurveKind kind;
    u8 reserved;
};

struct JpegIccLut {
    JpegIccCurve input_curves[kJpegIccInputChannelMaximum];
    JpegIccCurve output_curves[kJpegIccCurveChannelCount];
    u32 clut_offset;
    u32 clut_entry_count;
    u8 grid_points[kJpegIccInputChannelMaximum];
    u8 input_channels;
    // One for mft1 and two for mft2. This also selects the specified
    // modern versus legacy normalized PCSLAB encoding.
    u8 precision_bytes;
    u8 reserved;
};

struct JpegIccProfile {
    const u16* entries;
    // Row-major transform to linear sRGB. Matrix/TRC profiles precombine
    // source RGB-to-XYZD50; gray/LUT profiles use XYZD50-to-sRGB.
    float to_linear_srgb[9];
    JpegIccCurve curves[kJpegIccCurveChannelCount];
    JpegIccLut lut;
    u32 entry_count;
    JpegIccDisposition disposition;
    JpegIccTransformKind transform_kind;
    JpegIccPcs pcs;
    u8 reserved;
};

struct JpegIccWorkspace {
    JpegIccProfile profile;
    u16 entries[kJpegIccEntryMaximum];
};

constexpr bool jpeg_orientation_valid(JpegOrientation orientation) noexcept {
    return static_cast<u8>(orientation) >= static_cast<u8>(JpegOrientation::top_left) &&
           static_cast<u8>(orientation) <= static_cast<u8>(JpegOrientation::left_bottom);
}

constexpr bool jpeg_orientation_swaps_dimensions(JpegOrientation orientation) noexcept {
    return static_cast<u8>(orientation) >= static_cast<u8>(JpegOrientation::left_top);
}

// Where the pixel at (x, y) of a stored w x h picture goes in the displayed picture.
constexpr void jpeg_oriented_position(JpegOrientation orientation, u32 w, u32 h, u32 x, u32 y, u32* dx,
                                      u32* dy) noexcept {
    switch (orientation) {
    case JpegOrientation::top_right: *dx = w - 1 - x; *dy = y; break;
    case JpegOrientation::bottom_right: *dx = w - 1 - x; *dy = h - 1 - y; break;
    case JpegOrientation::bottom_left: *dx = x; *dy = h - 1 - y; break;
    case JpegOrientation::left_top: *dx = y; *dy = x; break;
    case JpegOrientation::right_top: *dx = h - 1 - y; *dy = x; break;
    case JpegOrientation::right_bottom: *dx = h - 1 - y; *dy = w - 1 - x; break;
    case JpegOrientation::left_bottom: *dx = y; *dy = w - 1 - x; break;
    default: *dx = x; *dy = y; break;
    }
}

enum class JpegError : u8 {
    none,
    encoded_limit,
    truncated,
    signature,
    marker,
    segment,
    order,
    duplicate,
    unsupported_process,
    unsupported_precision,
    unsupported_components,
    unsupported_sampling,
    unsupported_color,
    dimensions,
    quantization,
    huffman,
    scan,
    restart,
    entropy,
    coefficient,
    trailing_data,
    sink,
};

struct JpegQuantizationTable {
    u16 values[64];
    bool present;
    u8 reserved;
};

struct JpegHuffmanTable {
    // Empty code lengths use minimum 0xffff and maximum 0 (an inverted range).
    u16 minimum_code[16];
    u16 maximum_code[16];
    i32 value_offset[16];
    u8 symbols[256];
    bool present;
    u8 reserved[3];
};

struct JpegTables {
    JpegQuantizationTable quantization[kJpegTableMaximum];
    JpegHuffmanTable dc[kJpegTableMaximum];
    JpegHuffmanTable ac[kJpegTableMaximum];
    JpegIccWorkspace* icc;
};

struct JpegComponent {
    u32 block_offset;
    u32 block_count;
    u16 block_columns;
    u16 block_rows;
    u8 identifier;
    u8 horizontal_sampling;
    u8 vertical_sampling;
    u8 quantization_table;
    u8 dc_table;
    u8 ac_table;
    u8 reserved[2];
};

struct JpegImage {
    JpegTables* tables;
    JpegComponent components[kJpegComponentMaximum];
    u32 entropy_offset;
    u32 entropy_bytes;
    u32 coefficient_blocks;
    u16 width;
    u16 height;
    u16 mcu_columns;
    u16 mcu_rows;
    u16 restart_interval;
    u16 scan_count;
    u8 component_count;
    u8 maximum_horizontal_sampling;
    u8 maximum_vertical_sampling;
    JpegColorTransform color_transform;
    bool has_jfif;
    bool has_adobe;
    bool progressive;
    u8 scan_order[kJpegComponentMaximum];
    JpegOrientation orientation;
};

constexpr u16 jpeg_display_width(const JpegImage& image) noexcept {
    return jpeg_orientation_swaps_dimensions(image.orientation) ? image.height : image.width;
}

constexpr u16 jpeg_display_height(const JpegImage& image) noexcept {
    return jpeg_orientation_swaps_dimensions(image.orientation) ? image.width : image.height;
}

struct JpegCoefficientBlock {
    // Quantized coefficients in raster order. Dequantization and IDCT are
    // deferred to the hardware presentation stage.
    i16 values[64];
};

// From 128 KiB of coefficient blocks. Below it, rows lose on the GPU when its reads are batched (a 128 px 4:2:0
// image, 384 blocks, by 2%; 16-100 px images by 5%), and break even at 768 blocks.
inline constexpr u32 kJpegStoredRowsMinimumBlocks = 1024;

// The decoded coefficients as the GPU reads them (src/render/shaders/jpeg.hlsl), so the upload is one copy of
// what the image holds. A baseline decode of at least kJpegStoredRowsMinimumBlocks blocks writes a word per block,
// then, from the first 16-byte boundary after the words, each block in decode order as its rows (eight
// coefficients in raster order) up to the last its coefficients reach. A block's word holds how many of its rows
// are stored, from the first (bits 0-3; a row not stored is zero), and the index of its first stored row (bits
// 8-31). A progressive decode refines every block across its scans, and a smaller image gains nothing from the
// rows (the GPU's read of a block's word costs more than the bytes it saves), so those keep whole blocks in block
// order at that boundary instead, without words (whole_blocks).
struct JpegCoefficientWorkspace {
    u32 stored_rows;
    u32 whole_blocks;
    u32 reserved[2];
    u8 bytes[kJpegCoefficientBlockMaximum * (sizeof(u32) + sizeof(JpegCoefficientBlock))];
};

constexpr u32 jpeg_coefficient_row_offset(u32 blocks) noexcept { return (blocks * 4u + 15u) & ~15u; }

// The bytes of a workspace a decode of `blocks` blocks may write (every row stored).
constexpr u32 jpeg_coefficient_workspace_bytes(u32 blocks) noexcept {
    return static_cast<u32>(sizeof(u32) * 4) + jpeg_coefficient_row_offset(blocks) +
           blocks * static_cast<u32>(sizeof(JpegCoefficientBlock));
}

// What the GPU reads of a decode of `blocks` blocks: the words and the stored rows, or the whole blocks.
constexpr ConstSlice<u8> jpeg_coefficient_upload(const JpegCoefficientWorkspace& coefficients, u32 blocks) noexcept {
    return coefficients.whole_blocks
               ? ConstSlice<u8>{coefficients.bytes + jpeg_coefficient_row_offset(blocks),
                                blocks * static_cast<u32>(sizeof(JpegCoefficientBlock))}
               : ConstSlice<u8>{coefficients.bytes,
                                jpeg_coefficient_row_offset(blocks) + coefficients.stored_rows * 16u};
}

// The coefficients come last: an owner may commit the tables and ICC profile alone and the coefficient blocks
// a parsed image holds as it decodes.
struct JpegWorkspace {
    JpegTables tables;
    JpegIccWorkspace icc;
    JpegCoefficientWorkspace coefficients;
};

struct JpegParseResult {
    u32 segments;
    u32 scans;
    JpegError error;

    constexpr bool ok() const noexcept { return error == JpegError::none; }
};

struct JpegDecodeResult {
    JpegParseResult parse;
    JpegError error;

    constexpr bool ok() const noexcept { return error == JpegError::none; }
};

JpegParseResult jpeg_parse(ConstSlice<u8> encoded, JpegImage* image, JpegWorkspace* workspace) noexcept;
// `image` is the result of a successful jpeg_parse of `encoded`: the decode does not check it again.
JpegDecodeResult jpeg_decode_parsed_coefficients(ConstSlice<u8> encoded, const JpegImage& image,
                                                 JpegCoefficientWorkspace* coefficients) noexcept;

// Local-file thumbnails (composer upload previews). The parse accepts photos
// up to 16384 px per side; decoding reconstructs each 8x8 block at 1, 2, 4
// or 8 samples per axis (box average of a 16-bit integer IDCT, DC only at 1) into
// per-component planes, then converts to straight RGBA8. Baseline scans
// stream without coefficient storage; progressive scans retain coefficients.
// EXIF orientation is reported, not applied.
inline constexpr u32 kJpegThumbnailEncodedMaximumBytes = 48u * 1'024u * 1'024u;
inline constexpr u32 kJpegThumbnailDimensionMaximum = 16'384;
inline constexpr u64 kJpegThumbnailScratchMaximumBytes = 160ull * 1'024u * 1'024u;
struct JpegThumbnailLayout {
    u32 width;
    u32 height;
    u64 coefficient_bytes;
    u64 plane_bytes;
    u64 rgba_bytes;
    u32 plane_offsets[kJpegComponentMaximum];
    u32 plane_pitches[kJpegComponentMaximum];
    u8 samples;
};
// samples is the smallest per-block reconstruction reaching target_extent.
JpegParseResult jpeg_thumbnail_parse(ConstSlice<u8> encoded, u32 target_extent, JpegImage* image,
                                     JpegWorkspace* workspace, JpegThumbnailLayout* layout) noexcept;
using JpegThumbnailRowSink = bool (*)(void* context, u32 row_index, const u8* rgba) noexcept;
// scratch holds coefficient_bytes + plane_bytes (16-byte aligned). The row
// holds width*4 bytes, with no alignment requirement. The synchronous
// sink consumes each row before the next row overwrites it. Rows start only
// after entropy decode succeeds. A false callback stops output with sink error.
JpegDecodeResult jpeg_thumbnail_decode_rows(ConstSlice<u8> encoded, const JpegImage& image,
                                            const JpegThumbnailLayout& layout, Slice<u8> scratch,
                                            Slice<u8> row, JpegThumbnailRowSink sink, void* context) noexcept;

static_assert(sizeof(JpegQuantizationTable) == 130);
static_assert(sizeof(JpegHuffmanTable) == 388);
static_assert(sizeof(JpegComponent) == 20);
static_assert(sizeof(JpegImage) == 128);
static_assert(sizeof(JpegIccCurve) == 36);
static_assert(sizeof(JpegIccLut) == 268);
static_assert(sizeof(JpegIccProfile) == 432);
static_assert(sizeof(JpegIccWorkspace) == 450'992);
static_assert(sizeof(JpegCoefficientBlock) == 128);
static_assert(sizeof(JpegCoefficientWorkspace) == 2'162'704);
static_assert(jpeg_coefficient_workspace_bytes(kJpegCoefficientBlockMaximum) == sizeof(JpegCoefficientWorkspace));

} // namespace maicord
