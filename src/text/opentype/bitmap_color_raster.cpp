// A colour bitmap glyph at a size: the strike's PNG decoded by the in-house decoder and scaled to the pixel size the
// glyph is drawn at, premultiplied, with its placement. Box averaging when shrinking (a 109 px strike drawn at 20 px
// averages about 5 by 5 source pixels per target pixel), bilinear when enlarging.
#include "maicord/core/memory.hpp"
#include "maicord/media/image/png.hpp"
#include "maicord/sys/simd_haswell.hpp"
#include "maicord/text/opentype/bitmap_color.hpp"

namespace maicord {
namespace {

// A pixel's four channels in the lanes of one vector; each lane is one channel's own sum.
using Float4 = float __attribute__((ext_vector_type(4)));
using Int4 = i32 __attribute__((ext_vector_type(4)));
using Byte4 = u8 __attribute__((ext_vector_type(4)));
// Source rows filtered together: they share each column's taps and weights.
constexpr u32 kRowGroup = 4;

float floor_float(float value) noexcept { return __builtin_elementwise_floor(value) + 0.f; }

float ceil_float(float value) noexcept { return -floor_float(-value); }

float minimum(float a, float b) noexcept { return a < b ? a : b; }

float maximum(float a, float b) noexcept { return a > b ? a : b; }

// One sample of a packed or byte-aligned single-channel row at pixel `x`: 1, 2, 4, 8 or 16 bits.
__forceinline u32 single_sample(const u8* row, u32 x, u32 depth) noexcept {
    if (depth == 16) return static_cast<u32>(row[x * 2]) << 8 | row[x * 2 + 1];
    if (depth == 8) return row[x];
    const u32 bit = x * depth;
    return (row[bit >> 3] >> (8 - depth - (bit & 7))) & ((1u << depth) - 1);
}

// A pixel's colour and 255 (each 0..255), times its alpha over 255: what the filters below weigh, in output units.
__forceinline Float4 premultiplied(u32 red, u32 green, u32 blue, u32 alpha) noexcept {
    return Float4{static_cast<float>(red), static_cast<float>(green), static_cast<float>(blue), 255.0f} *
           (static_cast<float>(alpha) * (1.0f / 255.0f));
}

// sum + value * weight in each lane, rounded once.
MAICORD_HASWELL_FMA __forceinline Float4 multiply_add(Float4 value, float weight, Float4 sum) noexcept {
    const __m128 weights = __builtin_bit_cast(__m128, Float4(weight));
    return __builtin_bit_cast(Float4, _mm_fmadd_ps(__builtin_bit_cast(__m128, value), weights,
                                                   __builtin_bit_cast(__m128, sum)));
}

// A decoded row's pixels, premultiplied, for every colour type and bit depth png_parse admits (gray of 1 to 16 bits,
// palette of 1 to 8, the others of 8 or 16), with tRNS palette alphas and colour keys; sixteen-bit samples keep their
// high byte. `palette` holds the palette's entries premultiplied; the decode checked every index against it.
void premultiply_row(const PngImage& png, const Float4* palette, const u8* row, Float4* output) noexcept {
    const u32 depth = png.bit_depth;
    const u32 step = depth == 16 ? 2 : 1;
    const u32 bytes = png.bytes_per_pixel;
    switch (png.color_type) {
    case 0:
        for (u32 x = 0; x < png.width; ++x) {
            const u32 sample = single_sample(row, x, depth);
            const u32 gray = depth == 16 ? sample >> 8 : sample * 255 / ((1u << depth) - 1);
            const u32 alpha = png.has_transparency && sample == png.transparent_gray ? 0 : 255;
            output[x] = premultiplied(gray, gray, gray, alpha);
        }
        return;
    case 2:
        for (u32 x = 0; x < png.width; ++x) {
            const u8* p = row + x * bytes;
            const u32 raw_r = depth == 16 ? static_cast<u32>(p[0]) << 8 | p[1] : p[0];
            const u32 raw_g = depth == 16 ? static_cast<u32>(p[2]) << 8 | p[3] : p[1];
            const u32 raw_b = depth == 16 ? static_cast<u32>(p[4]) << 8 | p[5] : p[2];
            const bool keyed = png.has_transparency && raw_r == png.transparent_red &&
                               raw_g == png.transparent_green && raw_b == png.transparent_blue;
            output[x] = premultiplied(p[0], p[step], p[2 * step], keyed ? 0 : 255);
        }
        return;
    case 3:
        for (u32 x = 0; x < png.width; ++x) output[x] = palette[single_sample(row, x, depth)];
        return;
    case 4:
        for (u32 x = 0; x < png.width; ++x) {
            const u8* p = row + x * bytes;
            output[x] = premultiplied(p[0], p[0], p[0], p[step]);
        }
        return;
    default: // 6
        for (u32 x = 0; x < png.width; ++x) {
            const u8* p = row + x * bytes;
            output[x] = premultiplied(p[0], p[step], p[2 * step], p[3 * step]);
        }
    }
}

// The source samples that make target index `index` of one axis, as (first, count) and a weight per sample. `origin`
// is where the bitmap's edge sits in target pixels from the tile's edge, `scale` target pixels per source pixel and
// `extent` the source size. Weights are fractions of the target pixel; their sum is below one at the bitmap's edge.
struct Taps {
    u32 first;
    u32 count;
};

Taps taps(u32 index, float origin, float scale, u32 extent, float* weights) noexcept {
    Taps result{0, 0};
    if (scale <= 1.0f) {
        const float low = maximum(0.0f, (static_cast<float>(index) - origin) / scale);
        const float high = minimum(static_cast<float>(extent), (static_cast<float>(index) + 1.0f - origin) / scale);
        if (!(high > low)) return result;
        const u32 first = static_cast<u32>(low);
        u32 last = static_cast<u32>(ceil_float(high));
        if (last > extent) last = extent;
        for (u32 k = first; k < last; ++k) {
            const float overlap = minimum(static_cast<float>(k) + 1.0f, high) - maximum(static_cast<float>(k), low);
            weights[k - first] = overlap > 0.0f ? overlap * scale : 0.0f;
        }
        result = {first, last - first};
        return result;
    }
    const float centre = (static_cast<float>(index) + 0.5f - origin) / scale;
    if (centre < 0.0f || centre > static_cast<float>(extent)) return result;
    const float position = centre - 0.5f;
    const float base = floor_float(position);
    const float t = position - base;
    i32 k0 = static_cast<i32>(base);
    i32 k1 = k0 + 1;
    float w0 = 1.0f - t;
    float w1 = t;
    if (k0 < 0) {
        k0 = 0;
        w0 = 1.0f;
        w1 = 0.0f;
    }
    if (k1 >= static_cast<i32>(extent)) {
        k1 = static_cast<i32>(extent) - 1;
        if (k0 > k1) k0 = k1;
    }
    if (k0 == k1) {
        weights[0] = 1.0f;
        result = {static_cast<u32>(k0), 1};
        return result;
    }
    weights[0] = w0;
    weights[1] = w1;
    result = {static_cast<u32>(k0), 2};
    return result;
}

} // namespace

// Visible-only output: the multiply-adds fuse.
MAICORD_HASWELL_FMA SfntStatus bitmap_color_glyph_build(const CbdtFont& font, u16 glyph, float pixels_per_em,
                                                        Arena* arena, BitmapColorGlyph* output) noexcept {
#pragma clang fp contract(off)
    reset_value(output);
    if (!arena->base || !(pixels_per_em > 0.0f) || pixels_per_em > 4096.0f)
        return SfntStatus::invalid_input;
    CbdtStrike strike;
    CbdtGlyph image;
    const SfntStatus status = cbdt_select_strike(font, pixels_per_em, glyph, &strike, &image);
    if (status != SfntStatus::ok) return status;
    if (image.width == 0 || image.height == 0) return SfntStatus::malformed;

    const float scale = pixels_per_em / static_cast<float>(strike.ppem_y);
    const float x0 = static_cast<float>(image.bearing_x) * scale;
    const float y0 = -static_cast<float>(image.bearing_y) * scale;
    const float x1 = x0 + static_cast<float>(image.width) * scale;
    const float y1 = y0 + static_cast<float>(image.height) * scale;
    const float left = floor_float(x0);
    const float top = floor_float(y0);
    const float width_value = ceil_float(x1) - left;
    const float height_value = ceil_float(y1) - top;
    if (!(width_value >= 1.0f) || !(height_value >= 1.0f) || width_value > kBitmapColorGlyphExtentMaximum ||
        height_value > kBitmapColorGlyphExtentMaximum)
        return SfntStatus::unsupported;
    const u32 width = static_cast<u32>(width_value);
    const u32 height = static_cast<u32>(height_value);
    const float origin_x = x0 - left;
    const float origin_y = y0 - top;

    // The tile is allocated first and stays; the decode and the scaling run in scratch above it that the call
    // releases. A failure releases the tile too.
    const ArenaMark start{arena->offset};
    auto* pixels = arena_allocate<u32>(arena, width * height);
    if (!pixels) return SfntStatus::output_too_small;
    struct Rewind {
        Arena* arena;
        ArenaMark kept;
        ArenaMark failed;
        bool succeeded;
        ~Rewind() noexcept { arena_rewind(arena, succeeded ? kept : failed); }
    } rewind{arena, ArenaMark{arena->offset}, start, false};

    auto* png = arena_allocate<PngImage>(arena);
    auto* workspace = static_cast<DeflateWorkspace*>(arena_allocate(arena, sizeof(DeflateWorkspace), 64));
    if (!png || !workspace) return SfntStatus::output_too_small;
    if (!png_parse(image.png, png).ok()) return SfntStatus::malformed;
    if (png->width != image.width || png->height != image.height) return SfntStatus::malformed;
    // png_parse admits no interlace method above 1, and the dimension limits bound the decode buffer.
    const u32 buffer_bytes = png_decode_buffer_bytes(*png);
    auto* scanlines = static_cast<u8*>(arena_allocate(arena, buffer_bytes, 16));
    if (!scanlines) return SfntStatus::output_too_small;
    if (!png_decode_parsed_scanlines(png, workspace, {scanlines, buffer_bytes}).ok())
        return SfntStatus::malformed;

    // The column taps once for every row, their weights one after another: a column's box covers its own part of
    // the source row and at most two pixels it shares, so they hold at most the source width plus two per column. A
    // row's taps hold at most the source height.
    auto* palette = arena_allocate<Float4>(arena, png->palette_count + 1u);
    auto* columns = arena_allocate<Taps>(arena, width);
    auto* column_weights = arena_allocate<float>(arena, png->width + 2 * width);
    auto* weights = arena_allocate<float>(arena, png->height);
    auto* source = arena_allocate<Float4>(arena, kRowGroup * png->width);
    auto* rows = arena_allocate<Float4>(arena, png->height * width);
    if (!palette || !columns || !column_weights || !weights || !source || !rows) return SfntStatus::output_too_small;
    for (u32 index = 0; index < png->palette_count; ++index) {
        const u32 entry = png->palette_rgba[index];
        palette[index] = premultiplied(entry & 0xFF, (entry >> 8) & 0xFF, (entry >> 16) & 0xFF, entry >> 24);
    }
    for (u32 column = 0, used = 0; column < width; ++column) {
        columns[column] = taps(column, origin_x, scale, png->width, column_weights + used);
        used += columns[column].count;
    }
    // kRowGroup source rows at a time share each column's taps; past the last row the group repeats it, unstored.
    for (u32 y = 0; y < png->height; y += kRowGroup) {
        for (u32 i = 0; i < kRowGroup; ++i) {
            const u32 line = y + i < png->height ? y + i : png->height - 1;
            premultiply_row(*png, palette, scanlines + static_cast<u64>(line) * png->row_stride + 1,
                            source + i * png->width);
        }
        const float* weight = column_weights;
        for (u32 column = 0; column < width; ++column) {
            const Taps span = columns[column];
            Float4 sum[kRowGroup]{};
            for (u32 k = 0; k < span.count; ++k)
                for (u32 i = 0; i < kRowGroup; ++i)
                    sum[i] = multiply_add(source[i * png->width + span.first + k], weight[k], sum[i]);
            weight += span.count;
            for (u32 i = 0; i < kRowGroup && y + i < png->height; ++i)
                rows[static_cast<u64>(y + i) * width + column] = sum[i];
        }
    }

    for (u32 row = 0; row < height; ++row) {
        const Taps span = taps(row, origin_y, scale, png->height, weights);
        for (u32 column = 0; column < width; ++column) {
            Float4 sum{};
            for (u32 k = 0; k < span.count; ++k)
                sum = multiply_add(rows[static_cast<u64>(span.first + k) * width + column], weights[k], sum);
            // Rounded (none is negative), alpha at most 255 and the colour at most the alpha.
            Int4 level = __builtin_convertvector(sum + 0.5f, Int4);
            level = __builtin_elementwise_min(level, Int4(level.w < 255 ? level.w : 255));
            pixels[row * width + column] = __builtin_bit_cast(u32, __builtin_convertvector(level, Byte4));
        }
    }
    output->pixels = pixels;
    output->width = width;
    output->height = height;
    output->left = static_cast<i32>(left);
    output->top = static_cast<i32>(top);
    output->advance = static_cast<float>(image.advance) * scale;
    rewind.succeeded = true;
    return SfntStatus::ok;
}

} // namespace maicord
