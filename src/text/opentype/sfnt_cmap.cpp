#include "maicord/text/opentype/sfnt.hpp"
#include "maicord/core/memory.hpp"
#include "sfnt_read.hpp"

namespace maicord {
namespace {
using namespace sfnt_read;
inline bool scalar_valid(u32 scalar) noexcept {
    return scalar <= 0x10ffffu && (scalar < 0xd800u || scalar > 0xdfffu);
}
inline bool selector_valid(u32 scalar) noexcept {
    return (scalar >= 0xfe00u && scalar <= 0xfe0fu) ||
           (scalar >= 0xe0100u && scalar <= 0xe01efu) ||
           (scalar >= 0x180bu && scalar <= 0x180du) || scalar == 0x180fu;
}

// Validate before exposing a view. Multiplications follow count/span checks.
// The validators run once per face from sfnt_cmap_open: compiled for size.
__attribute__((minsize)) SfntStatus subtable(ConstSlice<u8> table, u32 offset, ConstSlice<u8>* out) noexcept {
    reset_value(out);
    if (offset > table.count || table.count - offset < 2) return SfntStatus::truncated;
    const u8* p = table.data + offset;
    const u32 available = table.count - offset;
    const u16 format = be16(p);
    u32 size = 0, header = 0;
    if (format == 0 || format == 4 || format == 6) {
        if (available < 6) return SfntStatus::truncated;
        size = be16(p + 2); header = 6;
    } else if (format == 10 || format == 12 || format == 13) {
        if (available < 16) return SfntStatus::truncated;
        size = be32(p + 4); header = 16;
    } else if (format == 14) {
        if (available < 10) return SfntStatus::truncated;
        size = be32(p + 2); header = 10;
    } else return SfntStatus::unsupported;
    if (size < header) return SfntStatus::malformed;
    if (size > available) return SfntStatus::truncated;
    *out = {p, size};
    return SfntStatus::ok;
}

__attribute__((minsize)) SfntStatus validate_base(ConstSlice<u8> table, u16 glyphs) noexcept {
    const u8* p = table.data;
    const u16 format = be16(p);
    if (format == 0) return table.count >= 262 ? SfntStatus::ok : SfntStatus::truncated;
    if (format == 6 || format == 10) {
        const u32 header = format == 6 ? 10u : 20u;
        if (table.count < header) return SfntStatus::truncated;
        const u32 first = format == 6 ? be16(p + 6) : be32(p + 12);
        const u32 count = format == 6 ? be16(p + 8) : be32(p + 16);
        const u32 limit = format == 6 ? 0xffffu : 0x10ffffu;
        if (first > limit || (count && count - 1 > limit - first)) return SfntStatus::malformed;
        return count <= (table.count - header) / 2u ? SfntStatus::ok : SfntStatus::truncated;
    }
    if (format == 4) {
        if (table.count < 16) return SfntStatus::truncated;
        const u32 doubled = be16(p + 6), count = doubled / 2;
        if (!count || (doubled & 1u)) return SfntStatus::malformed;
        if (count > (table.count - 16u) / 8u) return SfntStatus::truncated;
        u32 previous = 0;
        for (u32 i = 0; i < count; ++i) {
            const u32 end = be16(p + 14 + i * 2);
            const u32 start = be16(p + 16 + count * 2 + i * 2);
            if (start > end || (i && start <= previous)) return SfntStatus::malformed;
            previous = end;
            const u32 word = 16 + count * 6 + i * 2, range = be16(p + word);
            if (range) {
                if (range & 1u) return SfntStatus::malformed;
                const u32 begin = word + range;
                if (begin < 16 + count * 8) return SfntStatus::malformed;
                if (begin > table.count || end - start + 1 > (table.count - begin) / 2u)
                    return SfntStatus::truncated;
            }
        }
        return previous == 0xffffu ? SfntStatus::ok : SfntStatus::malformed;
    }
    // Formats 12 and 13: format_rank admits no other base format.
    const u32 count = be32(p + 12);
    if (count > (table.count - 16u) / 12u) return SfntStatus::truncated;
    u32 previous = 0;
    for (u32 i = 0; i < count; ++i) {
        const u8* group = p + 16 + i * 12;
        const u32 first = be32(group), last = be32(group + 4), glyph = be32(group + 8);
        if (first > last || last > 0x10ffffu || (i && first <= previous) ||
            glyph >= glyphs || (format == 12 && last - first >= glyphs - glyph))
            return SfntStatus::malformed;
        previous = last;
    }
    return SfntStatus::ok;
}

__attribute__((minsize)) SfntStatus validate_uvs(ConstSlice<u8> table, u16 glyphs) noexcept {
    const u8* p = table.data;
    const u32 count = be32(p + 6);
    if (count > (table.count - 10u) / 11u) return SfntStatus::truncated;
    const u32 records_end = 10 + count * 11;
    u32 previous = 0;
    for (u32 i = 0; i < count; ++i) {
        const u8* record = p + 10 + i * 11;
        const u32 selector = be24(record);
        if (!selector_valid(selector) || (i && selector <= previous)) return SfntStatus::malformed;
        previous = selector;
        for (u32 kind = 0; kind < 2; ++kind) {
            const u32 offset = be32(record + 3 + kind * 4);
            if (!offset) continue;
            if (offset < records_end) return SfntStatus::malformed;
            if (offset > table.count || table.count - offset < 4) return SfntStatus::truncated;
            const u32 ranges = be32(p + offset), stride = kind ? 5u : 4u;
            if (ranges > (table.count - offset - 4u) / stride) return SfntStatus::truncated;
            u32 last = 0;
            for (u32 j = 0; j < ranges; ++j) {
                const u8* range = p + offset + 4 + j * stride;
                const u32 first = be24(range), end = first + (kind ? 0 : range[3]);
                // end >= first: the range holds only scalars when end is one and the range misses the surrogates.
                if (end > 0x10ffffu || (end >= 0xd800u && first <= 0xdfffu) || (j && first <= last) ||
                    (kind && be16(range + 3) >= glyphs)) return SfntStatus::malformed;
                last = end;
            }
        }
    }
    return SfntStatus::ok;
}

// Rank by subtable format, indexed by format 0..14: full repertoire mappings
// take precedence over BMP, and last-resort format 13 is selected only when no
// ordinary mapping is available. Zero marks formats that never carry a base map.
constexpr u8 format_rank[]{2, 0, 0, 0, 4, 0, 3, 0, 0, 0, 5, 0, 6, 1, 0};

__declspec(noinline) SfntStatus nominal(const SfntCmap& cmap, u32 scalar, u16* out) noexcept {
    const u8* p = cmap.base.data;
    u32 glyph = 0;
    if (cmap.format == 0) {
        glyph = scalar < 256 ? p[6 + scalar] : 0;
    } else if (cmap.format == 6 || cmap.format == 10) {
        const bool short_map = cmap.format == 6;
        const u32 first = short_map ? be16(p + 6) : be32(p + 12);
        const u32 count = short_map ? be16(p + 8) : be32(p + 16);
        if (scalar >= first && scalar - first < count)
            glyph = be16(p + (short_map ? 10u : 20u) + (scalar - first) * 2u);
    } else if (cmap.format == 4) {
        if (scalar > 0xffffu) return SfntStatus::ok;
        const u32 count = be16(p + 6) / 2u;
        // validate_base checked that the last segment ends at 0xFFFF, so the search ends on a segment.
        u32 low = 0, high = count;
        while (low < high) {
            const u32 middle = low + (high - low) / 2;
            if (be16(p + 14 + middle * 2) < scalar) low = middle + 1;
            else high = middle;
        }
        const u32 first = be16(p + 16 + count * 2 + low * 2);
        if (scalar < first) return SfntStatus::ok;
        const u32 delta = be16(p + 16 + count * 4 + low * 2);
        const u32 word = 16 + count * 6 + low * 2, range = be16(p + word);
        if (!range) glyph = (scalar + delta) & 0xffffu;
        else {
            glyph = be16(p + word + range + (scalar - first) * 2);
            // A zero array entry stays .notdef even with a nonzero delta.
            if (glyph) glyph = (glyph + delta) & 0xffffu;
        }
    } else {
        u32 low = 0, high = be32(p + 12);
        const u32 count = high;
        while (low < high) {
            const u32 middle = low + (high - low) / 2;
            if (be32(p + 20 + middle * 12) < scalar) low = middle + 1;
            else high = middle;
        }
        if (low == count) return SfntStatus::ok;
        const u8* group = p + 16 + low * 12;
        const u32 first = be32(group);
        if (scalar < first) return SfntStatus::ok;
        glyph = be32(group + 8) + (cmap.format == 12 ? scalar - first : 0);
    }
    if (glyph >= cmap.glyph_count) return SfntStatus::glyph_out_of_range;
    *out = static_cast<u16>(glyph);
    return SfntStatus::ok;
}

// Kept out of line so the common nominal lookup needs no frame.
__declspec(noinline) SfntStatus variation(const SfntCmap& cmap, u32 scalar, u32 selector, u16* glyph) noexcept {
    if (!cmap.variations.data) return SfntStatus::unsupported_sequence;
    const u8* p = cmap.variations.data;
    u32 low = 0, high = be32(p + 6);
    const u32 count = high;
    while (low < high) {
        const u32 middle = low + (high - low) / 2;
        if (be24(p + 10 + middle * 11) < selector) low = middle + 1;
        else high = middle;
    }
    if (low == count || be24(p + 10 + low * 11) != selector) return SfntStatus::unsupported_sequence;
    const u8* record = p + 10 + low * 11;
    // A non-default mapping takes precedence. A default range opts
    // into the nominal cmap; an absent sequence must not.
    for (u32 pass = 0; pass < 2; ++pass) {
        const bool nondefault = pass == 0;
        const u32 offset = be32(record + (nondefault ? 7u : 3u));
        if (!offset) continue;
        const u8* ranges = p + offset + 4;
        const u32 ranges_count = be32(p + offset), stride = nondefault ? 5u : 4u;
        low = 0; high = ranges_count;
        while (low < high) {
            const u32 middle = low + (high - low) / 2;
            const u8* range = ranges + middle * stride;
            const u32 end = be24(range) + (nondefault ? 0u : range[3]);
            if (end < scalar) low = middle + 1;
            else high = middle;
        }
        if (low < ranges_count) {
            const u8* range = ranges + low * stride;
            if (be24(range) <= scalar) {
                if (!nondefault) return nominal(cmap, scalar, glyph);
                *glyph = be16(range + 3);
                return SfntStatus::ok;
            }
        }
    }
    return SfntStatus::unsupported_sequence;
}

// Builds sfnt_cmap_coverage's pages one at a time from scalars in increasing order. Compiled for size, as coverage_walk.
struct CoverageBuilder {
    u16 *pages, *entries;
    u64* bits;
    u32 count, quads, page, touched, next;
    u64 words[8]; // the open page's bits: mapped to a glyph in range, then mapped past the font's glyph count
    __attribute__((minsize)) void close() noexcept {
        const bool errors = (words[4] | words[5] | words[6] | words[7]) != 0;
        if (!errors && !(words[0] | words[1] | words[2] | words[3])) return;
        const bool full = !errors && (words[0] & words[1] & words[2] & words[3]) == ~u64{0};
        pages[count] = static_cast<u16>(page);
        entries[count++] = full ? u16{0xffff} : static_cast<u16>(quads | (errors ? 0x8000u : 0u));
        if (full) return;
        copy_bytes(bits + quads * 4, words, errors ? 64u : 32u);
        quads += errors ? 2u : 1u;
    }
    void open(u32 scalar) noexcept {
        if (scalar >> 8 == page) return;
        close();
        clear_bytes(words, sizeof(words));
        page = scalar >> 8;
    }
    // Scalars from..to map to glyphs in range (half 0) or past the glyph count (half 4).
    __attribute__((minsize)) void mark(u32 from, u32 to, u32 half) noexcept {
        for (;;) {
            open(from);
            const u32 end = minimum(to, from | 255u), low = from & 255u, high = end & 255u;
            for (u32 word = low >> 6; word <= high >> 6; ++word) {
                const u32 a = word == low >> 6 ? low & 63u : 0u, b = word == high >> 6 ? high & 63u : 63u;
                words[half + word] |= (~u64{0} >> (63u - (b - a))) << a;
            }
            if (end == to) return;
            from = end + 1;
        }
    }
};

// Walks the base map's segments or groups in increasing order (validate_base checked it). Without pages it counts the
// pages they touch, at least the pages the coverage lists. With them it marks the scalars: nominal() decides each
// scalar of formats 0, 4, 6 and 10; a format 12 or 13 group maps all its scalars to glyphs in range, but a format 12
// group whose first glyph is zero maps its first scalar to .notdef and a format 13 one maps none.
// Once per face that leaves a coverage cache: compiled for size.
__attribute__((minsize)) void coverage_walk(const SfntCmap& cmap, CoverageBuilder& b) noexcept {
    const u8* p = cmap.base.data;
    const u32 format = cmap.format, groups = format >= 12, segments = format == 4 ? be16(p + 6) / 2u : 0u;
    const u32 count = groups ? be32(p + 12) : segments ? segments : format == 0 ? 1u : format == 6 ? be16(p + 8) != 0 : be32(p + 16) != 0;
    for (u32 i = 0; i < count; ++i) {
        u32 first = 0, last = 255;
        if (groups) first = be32(p + 16 + i * 12), last = be32(p + 20 + i * 12);
        else if (segments) first = be16(p + 16 + segments * 2 + i * 2), last = be16(p + 14 + i * 2);
        else if (format == 6) first = be16(p + 6), last = first + be16(p + 8) - 1;
        else if (format == 10) first = be32(p + 12), last = first + be32(p + 16) - 1;
        if (!b.pages) {
            const u32 from = maximum(first >> 8, b.next), to = last >> 8;
            if (from <= to) b.touched += to - from + 1, b.next = to + 1;
            continue;
        }
        if (groups) {
            const u32 glyph = be32(p + 24 + i * 12);
            if (!glyph && format == 12) ++first;
            if ((glyph || format == 12) && first <= last) b.mark(first, last, 0);
            continue;
        }
        for (u32 scalar = first; scalar <= last; ++scalar) {
            u16 glyph = 0;
            if (nominal(cmap, scalar, &glyph) != SfntStatus::ok) b.mark(scalar, scalar, 4);
            else if (glyph) b.mark(scalar, scalar, 0);
        }
    }
    if (b.pages) b.close();
}

} // namespace

// Once per face, before any lookup: compiled for size.
__attribute__((minsize))
SfntStatus sfnt_cmap_open(const SfntFace& face, SfntCmap* cmap) noexcept {
    reset_value(cmap);
    SfntCmap result{};
    auto status = sfnt_glyph_count(face, &result.glyph_count);
    if (status != SfntStatus::ok) return status;
    ConstSlice<u8> table{};
    status = sfnt_table(face, sfnt_tag('c', 'm', 'a', 'p'), &table);
    if (status != SfntStatus::ok) return status;
    if (table.count < 4) return SfntStatus::truncated;
    if (be16(table.data)) return SfntStatus::unsupported;
    const u32 count = be16(table.data + 2);
    if (count > (table.count - 4u) / 8u) return SfntStatus::truncated;
    u32 selected_rank = 0;
    for (u32 i = 0; i < count; ++i) {
        const u8* record = table.data + 4 + i * 8;
        const u16 platform = be16(record), encoding = be16(record + 2);
        if (platform != 0 && !(platform == 3 && (encoding == 1 || encoding == 10))) continue;
        const u32 offset = be32(record + 4);
        if (offset < 4 + count * 8) return SfntStatus::malformed;
        ConstSlice<u8> candidate{};
        status = subtable(table, offset, &candidate);
        if (status == SfntStatus::unsupported) continue;
        if (status != SfntStatus::ok) return status;
        const u16 format = be16(candidate.data);
        if (platform == 0 && encoding == 5) {
            if (format != 14) continue;
            if (result.variations.data) return SfntStatus::malformed;
            status = validate_uvs(candidate, result.glyph_count);
            if (status != SfntStatus::ok) return status;
            result.variations = candidate;
            continue;
        }
        // A Windows mapping wins a tie with the Unicode platform.
        const u32 kind = format_rank[format], rank = kind * 2 + (platform == 3 ? 1u : 0u);
        if (!kind || rank <= selected_rank) continue;
        selected_rank = rank;
        result.base = candidate;
        result.format = format;
    }
    if (!result.base.data) return SfntStatus::unsupported;
    status = validate_base(result.base, result.glyph_count);
    if (status != SfntStatus::ok) return status;
    *cmap = result;
    return SfntStatus::ok;
}

SfntStatus sfnt_cmap_glyph(const SfntCmap& cmap, u32 scalar, u32 selector,
                            u16* glyph) noexcept {
    *glyph = 0;
    // sfnt_cmap_open leaves a zero cmap, or a base map with a nonzero glyph count.
    if (!cmap.glyph_count || !scalar_valid(scalar) || (selector && !selector_valid(selector)))
        return SfntStatus::invalid_input;
    if (!selector) return nominal(cmap, scalar, glyph);
    return variation(cmap, scalar, selector, glyph);
}

// Layout: u32 page count, the sorted page numbers (u16), their entries (u16), then at an 8-byte offset the bit sets.
// An entry is 0xffff for a page that maps all 256 scalars, else the index of its four-word bit set, with bit 15 when a
// second bit set of scalars mapped past the glyph count follows it. The build lays the entries and bit sets out for
// every touched page, then moves them down over the pages that map nothing.
// Formats 12 and 13 map no glyph past the glyph count (validate_base); the others may, which takes a second bit set.
__attribute__((minsize)) u32 sfnt_cmap_coverage_bound(const SfntCmap& cmap) noexcept {
    CoverageBuilder sizes{};
    coverage_walk(cmap, sizes);
    return ((4 + sizes.touched * 4 + 7) & ~7u) + sizes.touched * (cmap.format >= 12 ? 32u : 64u);
}

__attribute__((minsize)) u32 sfnt_cmap_coverage(const SfntCmap& cmap, u8* output) noexcept {
    CoverageBuilder b{};
    coverage_walk(cmap, b);
    const u32 touched = b.touched;
    b.pages = reinterpret_cast<u16*>(output + 4);
    b.entries = b.pages + touched;
    b.bits = reinterpret_cast<u64*>(output + ((4 + touched * 4 + 7) & ~7u));
    b.page = 0xffffffffu;
    coverage_walk(cmap, b);
    const u32 count = b.count, header = (4 + count * 4 + 7) & ~7u;
    copy_bytes(output, &count, 4);
    copy_bytes(b.pages + count, b.entries, count * 2);
    clear_bytes(output + 4 + count * 4, header - (4 + count * 4)); // equal maps give equal bytes
    copy_bytes(output + header, b.bits, b.quads * 32);
    return header + b.quads * 32;
}

SfntStatus sfnt_cmap_covers(const u8* coverage, u32 scalar, bool* covered) noexcept {
    u32 count = 0;
    copy_bytes(&count, coverage, 4);
    const u16* pages = reinterpret_cast<const u16*>(coverage + 4);
    const u32 page = scalar >> 8;
    // Lower bound of the page among the sorted page numbers.
    const u16* at = pages;
    for (u32 n = count; n > 1;) {
        const u32 half = n / 2;
        at = at[half] < page ? at + half : at;
        n -= half;
    }
    *covered = false;
    if (!count) return SfntStatus::ok;
    at += *at < page;
    if (at == pages + count || *at != page) return SfntStatus::ok;
    const u32 entry = at[count];
    if (entry == 0xffffu) {
        *covered = true;
        return SfntStatus::ok;
    }
    const u64* bits = reinterpret_cast<const u64*>(coverage + ((4 + count * 4 + 7) & ~7u)) + (entry & 0x7fffu) * 4;
    const u32 word = (scalar & 255u) >> 6, bit = scalar & 63u;
    if ((entry & 0x8000u) && (bits[4 + word] >> bit & 1u)) return SfntStatus::glyph_out_of_range;
    *covered = (bits[word] >> bit & 1u) != 0;
    return SfntStatus::ok;
}

} // namespace maicord
