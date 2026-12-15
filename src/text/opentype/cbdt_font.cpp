// CBLC and CBDT: strikes, index subtable formats 1 to 5, PNG image formats 17, 18 and 19; and sbix: strikes of PNG
// graphics ('png ', 'dupe'). Every offset is checked against its table before it is read, so a corrupt font fails with
// a status and never reads past a table.
#include "maicord/core/byte_order.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/text/opentype/bitmap_color.hpp"

namespace maicord {
namespace {

constexpr u32 kHeaderBytes = 8;
constexpr u32 kStrikeBytes = 48;
constexpr u32 kSubtableArrayEntryBytes = 8;
constexpr u32 kSubtableHeaderBytes = 8;
constexpr u32 kSmallMetricsBytes = 5;
constexpr u32 kBigMetricsBytes = 8;
constexpr u32 kStrikeLimit = 64;
constexpr u32 kSbixHeaderBytes = 8;       // version, flags, strike count
constexpr u32 kSbixStrikeHeaderBytes = 4; // ppem, ppi
constexpr u32 kSbixGraphicHeaderBytes = 8; // originOffsetX, originOffsetY, graphicType
constexpr u32 kPngHeaderBytes = 24;        // signature, the IHDR chunk's length and type, width and height

bool span(ConstSlice<u8> table, u64 offset, u64 bytes) noexcept {
    return offset <= table.count && bytes <= table.count - offset;
}

u32 be16(ConstSlice<u8> table, u32 offset) noexcept { return byte_load_be16(table.data + offset); }

u32 be32(ConstSlice<u8> table, u32 offset) noexcept { return byte_load_be32(table.data + offset); }

// Where one glyph's image sits in CBDT, and the metrics its index subtable supplies for format 19.
struct Location {
    u32 offset;
    u32 image_format;
    bool has_metrics; // formats 2 and 5: every image of the subtable has the same size and these big metrics
    u8 metrics[kBigMetricsBytes];
};

SfntStatus locate(const CbdtFont& font, u32 subtable, u16 first, u16 last, u16 glyph, Location* output) noexcept {
    const ConstSlice<u8> table = font.locations;
    if (!span(table, subtable, kSubtableHeaderBytes)) return SfntStatus::truncated;
    const u32 index_format = be16(table, subtable);
    const u32 image_format = be16(table, subtable + 2);
    const u32 data_offset = be32(table, subtable + 4);
    const u32 position = static_cast<u32>(glyph) - first;
    const u32 glyph_count = static_cast<u32>(last) - first + 1;
    Location location{};
    location.image_format = image_format;
    u64 start = 0;
    u32 end = 0; // formats 1, 3 and 4: where the image ends
    switch (index_format) {
    case 1:
    case 3: {
        const u32 width = index_format == 1 ? 4 : 2;
        // glyph_count + 1 offsets follow the header.
        if (!span(table, subtable + kSubtableHeaderBytes, static_cast<u64>(glyph_count + 1) * width))
            return SfntStatus::truncated;
        const u32 base = subtable + kSubtableHeaderBytes;
        start = width == 4 ? be32(table, base + position * 4) : be16(table, base + position * 2);
        end = width == 4 ? be32(table, base + (position + 1) * 4) : be16(table, base + (position + 1) * 2);
        break;
    }
    case 2:
    case 5: {
        // The image size and the big metrics; format 5 then lists its glyphs.
        const u32 fixed = kSubtableHeaderBytes + 4 + kBigMetricsBytes + (index_format == 5 ? 4 : 0);
        if (!span(table, subtable, fixed)) return SfntStatus::truncated;
        const u32 image_size = be32(table, subtable + kSubtableHeaderBytes);
        u32 index = position;
        if (index_format == 5) {
            const u32 count = be32(table, subtable + fixed - 4);
            if (image_size == 0 || count > 0xFFFF || !span(table, subtable + fixed, static_cast<u64>(count) * 2))
                return SfntStatus::truncated;
            for (index = 0; index < count && be16(table, subtable + fixed + index * 2) != glyph; ++index) {
            }
            if (index == count) return SfntStatus::glyph_out_of_range;
        } else if (image_size == 0) {
            return SfntStatus::malformed;
        }
        start = static_cast<u64>(index) * image_size;
        copy_bytes(location.metrics, table.data + subtable + kSubtableHeaderBytes + 4, kBigMetricsBytes);
        location.has_metrics = true;
        break;
    }
    case 4: {
        if (!span(table, subtable + kSubtableHeaderBytes, 4)) return SfntStatus::truncated;
        const u32 count = be32(table, subtable + kSubtableHeaderBytes);
        const u32 pairs = subtable + kSubtableHeaderBytes + 4;
        // count glyph/offset pairs and a final one that only carries the end offset.
        if (count > 0xFFFF || !span(table, pairs, static_cast<u64>(count + 1) * 4))
            return SfntStatus::truncated;
        u32 i = 0;
        while (i < count && be16(table, pairs + i * 4) != glyph) ++i;
        if (i == count) return SfntStatus::glyph_out_of_range;
        start = be16(table, pairs + i * 4 + 2);
        end = be16(table, pairs + (i + 1) * 4 + 2);
        break;
    }
    default: return SfntStatus::unsupported;
    }
    if (!location.has_metrics && end <= start)
        return end < start ? SfntStatus::malformed : SfntStatus::glyph_out_of_range;
    const u64 absolute = data_offset + start;
    if (absolute > 0xFFFFFFFFull) return SfntStatus::malformed;
    location.offset = static_cast<u32>(absolute);
    *output = location;
    return SfntStatus::ok;
}

// sbix: the strike count and every strike's glyph offset array in the table; the graphics are checked when read.
SfntStatus sbix_open(const SfntFace& face, CbdtFont* font) noexcept {
    SfntStatus status = sfnt_table(face, sfnt_tag('s', 'b', 'i', 'x'), &font->sbix);
    if (status == SfntStatus::ok) status = sfnt_glyph_count(face, &font->glyph_count);
    if (status == SfntStatus::ok) status = sfnt_horizontal_metrics_open(face, &font->metrics);
    if (status != SfntStatus::ok) return status;
    const ConstSlice<u8> table = font->sbix;
    if (!span(table, 0, kSbixHeaderBytes)) return SfntStatus::truncated;
    if (be16(table, 0) != 1) return SfntStatus::unsupported;
    font->strike_count = be32(table, 4);
    if (font->strike_count == 0 || font->strike_count > kStrikeLimit || font->glyph_count == 0 ||
        font->metrics.units_per_em == 0)
        return SfntStatus::malformed;
    if (!span(table, kSbixHeaderBytes, static_cast<u64>(font->strike_count) * 4))
        return SfntStatus::truncated;
    for (u32 i = 0; i < font->strike_count; ++i)
        if (!span(table, be32(table, kSbixHeaderBytes + i * 4),
                  kSbixStrikeHeaderBytes + (static_cast<u64>(font->glyph_count) + 1) * 4))
            return SfntStatus::truncated;
    return SfntStatus::ok;
}

// The graphic of `glyph` in `strike`, with the advance of `advance_glyph` (the glyph asked for, when a 'dupe' points
// elsewhere).
SfntStatus sbix_glyph(const CbdtFont& font, const CbdtStrike& strike, u16 glyph, u16 advance_glyph, bool duplicate,
                      CbdtGlyph* output) noexcept {
    const ConstSlice<u8> table = font.sbix;
    const u32 offsets = strike.subtable_array_offset + kSbixStrikeHeaderBytes + glyph * 4u;
    const u64 begin = be32(table, offsets), end = be32(table, offsets + 4);
    if (end <= begin)
        return SfntStatus::glyph_out_of_range; // no graphic for the glyph in this strike
    const u64 at = strike.subtable_array_offset + begin, bytes = end - begin;
    if (!span(table, at, bytes)) return SfntStatus::truncated;
    if (bytes < kSbixGraphicHeaderBytes) return SfntStatus::malformed;
    const u32 graphic = static_cast<u32>(at);
    const u32 type = be32(table, graphic + 4);
    if (type == sfnt_tag('d', 'u', 'p', 'e')) {
        // Another glyph's graphic in the same strike; a duplicate of a duplicate is refused (no chains, no cycles).
        if (duplicate || bytes < kSbixGraphicHeaderBytes + 2) return SfntStatus::malformed;
        const u32 other = be16(table, graphic + kSbixGraphicHeaderBytes);
        if (other >= font.glyph_count) return SfntStatus::malformed;
        return sbix_glyph(font, strike, static_cast<u16>(other), advance_glyph, true, output);
    }
    if (type != sfnt_tag('p', 'n', 'g', ' ')) return SfntStatus::unsupported;
    const ConstSlice<u8> png{table.data + graphic + kSbixGraphicHeaderBytes,
                             static_cast<u32>(bytes - kSbixGraphicHeaderBytes)};
    if (!span(png, 0, kPngHeaderBytes) || be32(png, 12) != sfnt_tag('I', 'H', 'D', 'R'))
        return SfntStatus::malformed;
    const u32 width = be32(png, 16), height = be32(png, 20);
    if (width == 0 || height == 0 || width > 0xFFFF || height > 0xFFFF) return SfntStatus::malformed;
    // The origin offsets place the graphic's left and bottom edges, in the strike's pixels, from the glyph origin.
    const i32 left = static_cast<i16>(be16(table, graphic)), bottom = static_cast<i16>(be16(table, graphic + 2));
    const i32 top = bottom + static_cast<i32>(height);
    if (top > 0x7FFF) return SfntStatus::malformed;
    SfntGlyphMetrics metrics{};
    const SfntStatus status = sfnt_horizontal_metrics(font.metrics, advance_glyph, &metrics);
    if (status != SfntStatus::ok) return status;
    const u32 advance = (static_cast<u32>(metrics.advance) * strike.ppem_y + font.metrics.units_per_em / 2) /
                        font.metrics.units_per_em;
    *output = {png, static_cast<u16>(width), static_cast<u16>(height), static_cast<i16>(left), static_cast<i16>(top),
               static_cast<u16>(advance > 0xFFFF ? 0xFFFF : advance)};
    return SfntStatus::ok;
}

} // namespace

SfntStatus cbdt_open(const SfntFace& face, CbdtFont* output) noexcept {
    reset_value(output);
    CbdtFont font{};
    SfntStatus status = sfnt_table(face, sfnt_tag('C', 'B', 'L', 'C'), &font.locations);
    if (status == SfntStatus::missing_table) {
        font = {};
        status = sbix_open(face, &font);
        if (status == SfntStatus::ok) *output = font;
        return status;
    }
    if (status != SfntStatus::ok) return status;
    status = sfnt_table(face, sfnt_tag('C', 'B', 'D', 'T'), &font.data);
    if (status != SfntStatus::ok) return status;
    if (!span(font.locations, 0, kHeaderBytes) || !span(font.data, 0, 4)) return SfntStatus::truncated;
    if (be16(font.locations, 0) != 3 || be16(font.data, 0) != 3) return SfntStatus::unsupported;
    font.strike_count = be32(font.locations, 4);
    if (font.strike_count == 0 || font.strike_count > kStrikeLimit) return SfntStatus::malformed;
    if (!span(font.locations, kHeaderBytes, static_cast<u64>(font.strike_count) * kStrikeBytes))
        return SfntStatus::truncated;
    *output = font;
    return SfntStatus::ok;
}

SfntStatus cbdt_strike(const CbdtFont& font, u32 index, CbdtStrike* output) noexcept {
    reset_value(output);
    if ((!font.locations.data && !font.sbix.data) || index >= font.strike_count)
        return SfntStatus::invalid_input;
    if (font.sbix.data) {
        // The offsets were checked at open.
        CbdtStrike strike{};
        strike.subtable_array_offset = be32(font.sbix, kSbixHeaderBytes + index * 4);
        strike.last_glyph = static_cast<u16>(font.glyph_count - 1u);
        strike.ppem_y = static_cast<u16>(be16(font.sbix, strike.subtable_array_offset));
        if (strike.ppem_y == 0) return SfntStatus::malformed;
        *output = strike;
        return SfntStatus::ok;
    }
    const u32 at = kHeaderBytes + index * kStrikeBytes;
    const ConstSlice<u8> table = font.locations;
    CbdtStrike strike{};
    strike.subtable_array_offset = be32(table, at);
    strike.subtable_count = be32(table, at + 8);
    // After the offsets, sizes, colour reference and two SbitLineMetrics of 12 bytes: the glyph range and ppemY.
    strike.first_glyph = static_cast<u16>(be16(table, at + 40));
    strike.last_glyph = static_cast<u16>(be16(table, at + 42));
    strike.ppem_y = table.data[at + 45];
    if (strike.last_glyph < strike.first_glyph || strike.ppem_y == 0) return SfntStatus::malformed;
    if (!span(table, strike.subtable_array_offset, static_cast<u64>(strike.subtable_count) * kSubtableArrayEntryBytes))
        return SfntStatus::truncated;
    *output = strike;
    return SfntStatus::ok;
}

namespace {

// The image of `glyph` in `strike` (cbdt_glyph for a strike already read).
SfntStatus strike_glyph(const CbdtFont& font, const CbdtStrike& strike, u16 glyph, CbdtGlyph* output) noexcept {
    if (glyph < strike.first_glyph || glyph > strike.last_glyph) return SfntStatus::glyph_out_of_range;
    if (font.sbix.data) return sbix_glyph(font, strike, glyph, glyph, false, output);
    const ConstSlice<u8> table = font.locations;
    Location location{};
    bool found = false;
    for (u32 i = 0; i < strike.subtable_count && !found; ++i) {
        const u32 entry = strike.subtable_array_offset + i * kSubtableArrayEntryBytes;
        const u16 first = static_cast<u16>(be16(table, entry));
        const u16 last = static_cast<u16>(be16(table, entry + 2));
        if (glyph < first || glyph > last) continue;
        const u64 subtable = static_cast<u64>(strike.subtable_array_offset) + be32(table, entry + 4);
        if (subtable > 0xFFFFFFFFull) return SfntStatus::malformed;
        const SfntStatus status = locate(font, static_cast<u32>(subtable), first, last, glyph, &location);
        if (status == SfntStatus::glyph_out_of_range) continue;
        if (status != SfntStatus::ok) return status;
        found = true;
    }
    if (!found) return SfntStatus::glyph_out_of_range;

    const ConstSlice<u8> data = font.data;
    u32 at = location.offset;
    const u32 format = location.image_format;
    const u8* m = location.metrics;
    if (format == 17 || format == 18) {
        const u32 metrics = format == 17 ? kSmallMetricsBytes : kBigMetricsBytes;
        if (!span(data, at, metrics + 4)) return SfntStatus::truncated;
        m = data.data + at;
        at += metrics;
    } else if (format != 19 || !location.has_metrics) {
        return SfntStatus::unsupported;
    } else if (!span(data, at, 4)) {
        return SfntStatus::truncated;
    }
    CbdtGlyph result{};
    result.height = m[0];
    result.width = m[1];
    result.bearing_x = static_cast<i8>(m[2]);
    result.bearing_y = static_cast<i8>(m[3]);
    result.advance = m[4];
    const u32 png_bytes = be32(data, at);
    at += 4;
    if (png_bytes == 0 || !span(data, at, png_bytes)) return SfntStatus::truncated;
    result.png = {data.data + at, png_bytes};
    *output = result;
    return SfntStatus::ok;
}

} // namespace

SfntStatus cbdt_glyph(const CbdtFont& font, u32 strike_index, u16 glyph, CbdtGlyph* output) noexcept {
    reset_value(output);
    CbdtStrike strike;
    const SfntStatus status = cbdt_strike(font, strike_index, &strike);
    return status == SfntStatus::ok ? strike_glyph(font, strike, glyph, output) : status;
}

SfntStatus cbdt_select_strike(const CbdtFont& font, float pixels_per_em, u16 glyph, CbdtStrike* output,
                              CbdtGlyph* image) noexcept {
    if (!(pixels_per_em > 0.0f) || (!font.locations.data && !font.sbix.data))
        return SfntStatus::invalid_input;
    // The preferred strike that has the glyph: a strike at least as large as the target before one that would be
    // scaled up, the smallest of the first kind, the largest of the second, the first of equal ones.
    const u32 target = pixels_per_em > 65535.0f ? 65535u : static_cast<u32>(pixels_per_em + 0.999f);
    u32 best = 0xFFFFFFFFu;
    for (u32 i = 0; i < font.strike_count; ++i) {
        CbdtStrike strike;
        CbdtGlyph found;
        if (cbdt_strike(font, i, &strike) != SfntStatus::ok) continue;
        const u32 ppem = strike.ppem_y;
        const u32 score = ppem >= target ? ppem - target : (1u << 16) + (target - ppem);
        if (score >= best || strike_glyph(font, strike, glyph, &found) != SfntStatus::ok) continue;
        best = score;
        *output = strike;
        *image = found;
    }
    return best == 0xFFFFFFFFu ? SfntStatus::glyph_out_of_range : SfntStatus::ok;
}

} // namespace maicord
