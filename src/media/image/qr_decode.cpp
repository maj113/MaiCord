// QR Model 2 reading (qr_decode.hpp). The detection follows ZXing's (Apache-2.0; github.com/zxing/zxing, core/src/main/
// java/com/google/zxing): HybridBinarizer's block thresholds, FinderPatternFinder's run ratios and cross checks,
// Detector's module size, dimension and alignment estimate, PerspectiveTransform's square-to-quadrilateral mapping.
// The symbol layout, the masks, the format and version codes and the block structure are ISO/IEC 18004:2015 (sections
// 7.7 to 7.9, tables 9 and C.1); the Reed-Solomon decoder is Berlekamp-Massey with a Chien search and Forney's formula.
#include "maicord/media/image/qr_decode.hpp"
#include "maicord/media/image/qr_symbol.hpp"

namespace maicord {
namespace {

constexpr u32 kMaximumVersion = kQrSymbolMaximumVersion;
constexpr u32 kMaximumSize = 17 + 4 * kMaximumVersion;
constexpr u32 kMaximumCodewords = 346;
constexpr u32 kMaximumBlockBytes = 146; // version 9-L: 116 data and 30 error codewords
constexpr u32 kMaximumErrorPerBlock = 30;
constexpr u32 kMaximumFinders = 24;
constexpr u32 kBlocksWide = kQrDecodeMaximumWidth / 8;

struct Point {
    float x, y;
};

struct Finder {
    Point at;
    float module;
    u32 count;
};

struct Decoder {
    u8 thresholds[kQrDecodeMaximumBlocks];
    u8 means[5][kBlocksWide];
    u16 sums[kQrDecodeMaximumWidth], half_sums[kQrDecodeMaximumWidth / 2];
    u8 lows[kQrDecodeMaximumWidth], half_lows[kQrDecodeMaximumWidth / 2];
    u8 highs[kQrDecodeMaximumWidth], half_highs[kQrDecodeMaximumWidth / 2];
    u8 modules[kMaximumSize * kMaximumSize];
    u8 codewords[kMaximumCodewords];
    u8 data[kMaximumCodewords];
    u8 block[kMaximumBlockBytes];
    Finder finders[kMaximumFinders];
    u32 finder_count;
    const u8* pixels;
    i32 width, height;
    u32 stride, blocks_wide;
};
static_assert(sizeof(Decoder) <= kQrDecoderBytes);

bool inside(const Decoder& d, i32 x, i32 y) noexcept {
    return static_cast<u32>(x) < static_cast<u32>(d.width) && static_cast<u32>(y) < static_cast<u32>(d.height);
}

bool dark(const Decoder& d, i32 x, i32 y) noexcept {
    return d.pixels[static_cast<u32>(y) * d.stride + static_cast<u32>(x)] <=
           d.thresholds[static_cast<u32>(y >> 3) * d.blocks_wide + static_cast<u32>(x >> 3)];
}

void halve(const u16* __restrict sums, const u8* __restrict lows, const u8* __restrict highs, u16* __restrict sums_out,
           u8* __restrict lows_out, u8* __restrict highs_out, u32 count) noexcept {
    for (u32 i = 0; i < count; ++i) {
        sums_out[i] = static_cast<u16>(sums[2 * i] + sums[2 * i + 1]);
        lows_out[i] = minimum(lows[2 * i], lows[2 * i + 1]);
        highs_out[i] = maximum(highs[2 * i], highs[2 * i + 1]);
    }
}

void block_means(Decoder* d, u32 by) noexcept {
    const u32 width = static_cast<u32>(d->width), stride = d->stride;
    const u8* p = d->pixels + minimum(by * 8, static_cast<u32>(d->height) - 8) * stride;
    for (u32 x = 0; x < width; ++x) {
        const u8 a = p[x], b = p[x + 2 * stride], c = p[x + 4 * stride], e = p[x + 6 * stride];
        d->sums[x] = static_cast<u16>(a + b + c + e);
        d->lows[x] = minimum(minimum(a, b), minimum(c, e));
        d->highs[x] = maximum(maximum(a, b), maximum(c, e));
    }
    halve(d->sums, d->lows, d->highs, d->half_sums, d->half_lows, d->half_highs, width / 2);
    halve(d->half_sums, d->half_lows, d->half_highs, d->sums, d->lows, d->highs, width / 4);
    halve(d->sums, d->lows, d->highs, d->half_sums, d->half_lows, d->half_highs, width / 8);
    u8* row = d->means[by % 5];
    const u8* above = d->means[(by + 4) % 5];
    for (u32 bx = 0; bx < d->blocks_wide; ++bx) {
        const u32 low = d->half_lows[bx];
        u32 mean = d->half_sums[bx] >> 5;
        if (d->half_highs[bx] - low <= 24) {
            mean = low >> 1;
            if (by && bx) {
                const u32 neighbours = (above[bx] + 2 * row[bx - 1] + above[bx - 1]) >> 2;
                if (low < neighbours) mean = neighbours;
            }
        }
        row[bx] = static_cast<u8>(mean);
    }
}

void make_thresholds(Decoder* d) noexcept {
    const u32 bw = d->blocks_wide, bh = (static_cast<u32>(d->height) + 7) / 8;
    u32 computed = 0;
    u16 columns[kBlocksWide];
    for (u32 by = 0; by < bh; ++by) {
        const u32 cy = clamp_value(by, 2u, bh - 3);
        if (computed <= cy + 2) {
            while (computed <= cy + 2) block_means(d, computed++);
            for (u32 bx = 0; bx < bw; ++bx)
                columns[bx] = static_cast<u16>(d->means[0][bx] + d->means[1][bx] + d->means[2][bx] + d->means[3][bx] +
                                               d->means[4][bx]);
        }
        u8* out = d->thresholds + by * bw;
        for (u32 bx = 2; bx + 2 < bw; ++bx)
            out[bx] = static_cast<u8>(
                (columns[bx - 2] + columns[bx - 1] + columns[bx] + columns[bx + 1] + columns[bx + 2]) / 25);
        out[0] = out[1] = out[2];
        out[bw - 1] = out[bw - 2] = out[bw - 3];
    }
}

bool finder_runs(const u32 runs[5], bool lenient) noexcept {
    const i32 total = static_cast<i32>(runs[0] + runs[1] + runs[2] + runs[3] + runs[4]);
    if (!lenient && total < 14) return false;
    const i32 allowed = lenient ? 3 * total : 2 * total;
    for (u32 i = 0; i < 5; ++i)
        if (i != 2 && 2 * absolute_value(14 * static_cast<i32>(runs[i]) - 2 * total) >= allowed)
            return false;
    return 2 * absolute_value(14 * static_cast<i32>(runs[2]) - 6 * total) < 3 * allowed;
}

u32 run(const Decoder& d, i32* x, i32* y, i32 dx, i32 dy, bool color, u32 limit, bool tolerant) noexcept {
    u32 n = 0;
    while (n <= limit && inside(d, *x, *y) &&
           (dark(d, *x, *y) == color ||
            (tolerant && n && inside(d, *x + dx, *y + dy) && dark(d, *x + dx, *y + dy) == color))) {
        ++n;
        *x += dx;
        *y += dy;
    }
    return n;
}

bool cross(const Decoder& d, i32 x, i32 y, i32 dx, i32 dy, u32 limit, bool tolerant, u32* total,
           float* offset) noexcept {
    u32 runs[5];
    i32 px = x, py = y;
    const u32 back = run(d, &px, &py, -dx, -dy, true, limit, tolerant);
    runs[1] = run(d, &px, &py, -dx, -dy, false, limit, tolerant);
    runs[0] = run(d, &px, &py, -dx, -dy, true, limit, tolerant);
    if (!back || !inside(d, px, py)) return false;
    px = x + dx;
    py = y + dy;
    const u32 ahead = run(d, &px, &py, dx, dy, true, limit, tolerant);
    runs[3] = run(d, &px, &py, dx, dy, false, limit, tolerant);
    runs[4] = run(d, &px, &py, dx, dy, true, limit, tolerant);
    runs[2] = back + ahead;
    if (!inside(d, px, py) || runs[0] > limit || runs[1] > limit || runs[2] > limit || runs[3] > limit ||
        runs[4] > limit || !finder_runs(runs, true))
        return false;
    *total = runs[0] + runs[1] + runs[2] + runs[3] + runs[4];
    *offset = 1 + (static_cast<float>(ahead) - static_cast<float>(back)) * 0.5f;
    return true;
}

void found(Decoder* d, float x, i32 y, u32 row_total) noexcept {
    u32 column_total = 0, total = 0, diagonal = 0;
    float offset = 0;
    const i32 column = static_cast<i32>(x);
    const bool tolerant = row_total >= 28;
    if (!cross(*d, column, y, 0, 1, row_total, tolerant, &column_total, &offset) ||
        5 * static_cast<u32>(absolute_value(static_cast<i32>(column_total) - static_cast<i32>(row_total))) >=
            2 * row_total)
        return;
    const float cy = static_cast<float>(y) + offset;
    const i32 row = static_cast<i32>(cy);
    if (!cross(*d, column, row, 1, 0, row_total, tolerant, &total, &offset)) return;
    const float cx = static_cast<float>(column) + offset;
    if (!cross(*d, static_cast<i32>(cx), row, 1, 1, 2 * row_total, tolerant, &diagonal, &offset)) return;
    const float module = static_cast<float>(total + column_total) / 14;
    for (u32 i = 0; i < d->finder_count; ++i) {
        Finder& f = d->finders[i];
        if (absolute_value(f.at.x - cx) <= f.module && absolute_value(f.at.y - cy) <= f.module &&
            absolute_value(f.module - module) <= maximum(1.f, f.module)) {
            const float n = static_cast<float>(f.count);
            f.at = {(f.at.x * n + cx) / (n + 1), (f.at.y * n + cy) / (n + 1)};
            f.module = (f.module * n + module) / (n + 1);
            ++f.count;
            return;
        }
    }
    if (d->finder_count < kMaximumFinders) d->finders[d->finder_count++] = {{cx, cy}, module, 1};
}

void row_bits(const Decoder& d, i32 y, u64* words) noexcept {
    using Eight = u8 __attribute__((vector_size(8)));
    const u8* row = d.pixels + static_cast<u32>(y) * d.stride;
    const u8* levels = d.thresholds + static_cast<u32>(y >> 3) * d.blocks_wide;
    for (u32 bx = 0; bx < d.blocks_wide; ++bx) {
        Eight pixels;
        copy_bytes(&pixels, row + bx * 8, 8);
        const auto dark = (pixels <= levels[bx]) & 1;
        u64 lanes;
        copy_bytes(&lanes, &dark, 8);
        const u64 byte = (lanes * 0x0102040810204080ull) >> 56;
        words[bx >> 3] = ((bx & 7) ? words[bx >> 3] : 0) | byte << ((bx & 7) * 8);
    }
}

void scan(Decoder* d) noexcept {
    const i32 skip = d->height / 120;
    const u32 width = static_cast<u32>(d->width), count = (width + 63) / 64;
    u64 words[kQrDecodeMaximumWidth / 64];
    for (i32 y = skip / 2; y < d->height; y += skip) {
        row_bits(*d, y, words);
        u64 carry = words[0] & 1;
        for (u32 w = 0; w < count; ++w) {
            const u64 c = words[w], left = c << 1 | carry;
            const u64 right = c >> 1 | (w + 1 < count ? words[w + 1] : c >> 63) << 63;
            carry = c >> 63;
            words[w] = (left & c) | (left & right) | (c & right);
        }
        u32 runs[5]{};
        u32 seen = 0, start = 0;
        const auto end = [&](u32 x, bool dark_run) noexcept {
            runs[0] = runs[1];
            runs[1] = runs[2];
            runs[2] = runs[3];
            runs[3] = runs[4];
            runs[4] = x - start;
            start = x;
            seen += seen < 5;
            if (dark_run && runs[2] > runs[1] && runs[2] > runs[3] && seen == 5 && finder_runs(runs, false))
                found(d, static_cast<float>(x - runs[4] - runs[3]) - static_cast<float>(runs[2]) * 0.5f, y,
                      runs[0] + runs[1] + runs[2] + runs[3] + runs[4]);
        };
        u64 previous = words[0] & 1;
        for (u32 w = 0; w < count; ++w) {
            u64 changes = words[w] ^ ((words[w] << 1) | previous);
            previous = words[w] >> 63;
            if (w == count - 1 && width % 64) changes &= (1ull << (width % 64)) - 1;
            for (; changes; changes &= changes - 1) {
                const u32 bit = static_cast<u32>(__builtin_ctzll(changes));
                end(w * 64 + bit, ((words[w] >> bit) & 1) == 0);
            }
        }
        end(width, ((words[(width - 1) / 64] >> ((width - 1) % 64)) & 1) != 0);
    }
}

#pragma clang attribute push(__attribute__((minsize)), apply_to = function)

float root(float value) noexcept { return __builtin_elementwise_sqrt(value); }

float distance(Point a, Point b) noexcept {
    const float dx = a.x - b.x, dy = a.y - b.y;
    return root(dx * dx + dy * dy);
}

struct Corners {
    Point top_left, top_right, bottom_left;
    float rank;
    float module;
};

u32 choose(const Decoder& d, Corners best[3]) noexcept {
    u32 count = 0;
    const u32 n = d.finder_count;
    for (u32 i = 0; i < n; ++i)
        for (u32 j = i + 1; j < n; ++j)
            for (u32 k = j + 1; k < n; ++k) {
                const Finder* f[3]{&d.finders[i], &d.finders[j], &d.finders[k]};
                const float small = minimum(f[0]->module, minimum(f[1]->module, f[2]->module));
                const float large = maximum(f[0]->module, maximum(f[1]->module, f[2]->module));
                if (large > 1.8f * small) continue;
                float side[3];
                for (u32 s = 0; s < 3; ++s) {
                    const Point a = f[(s + 1) % 3]->at, b = f[(s + 2) % 3]->at;
                    side[s] = (a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y);
                }
                const u32 corner = side[0] >= side[1] && side[0] >= side[2] ? 0 : side[1] >= side[2] ? 1 : 2;
                const float c = side[corner], a = side[(corner + 1) % 3], b = side[(corner + 2) % 3];
                const float score = (absolute_value(c - 2 * a) + absolute_value(c - 2 * b)) / c;
                const float legs = root(minimum(a, b)) * 3 / (f[0]->module + f[1]->module + f[2]->module);
                if (score > 0.75f || legs < 9 || legs > 64) continue;
                const float rank =
                    score + static_cast<float>((f[0]->count == 1) + (f[1]->count == 1) + (f[2]->count == 1));
                Corners set{f[corner]->at, f[(corner + 1) % 3]->at, f[(corner + 2) % 3]->at, rank,
                            (f[0]->module + f[1]->module + f[2]->module) / 3};
                const Point p = set.top_right, q = set.bottom_left, o = set.top_left;
                if ((p.x - o.x) * (q.y - o.y) - (p.y - o.y) * (q.x - o.x) < 0) {
                    set.top_right = q;
                    set.bottom_left = p;
                }
                u32 at = count < 3 ? count++ : 3;
                while (at > 0 && best[at - 1].rank > rank) {
                    if (at < 3) best[at] = best[at - 1];
                    --at;
                }
                if (at < 3) best[at] = set;
            }
    return count;
}

float runs_towards(const Decoder& d, Point from, Point to, bool tolerant) noexcept {
    const float dx = to.x - from.x, dy = to.y - from.y;
    const float steps = maximum(absolute_value(dx), absolute_value(dy));
    if (steps < 1) return -1;
    const float sx = dx / steps, sy = dy / steps;
    u32 state = 0;
    float x = from.x, y = from.y;
    for (u32 i = 0; i < static_cast<u32>(steps); ++i, x += sx, y += sy) {
        const i32 px = static_cast<i32>(x), py = static_cast<i32>(y);
        if (!inside(d, px, py)) return -1;
        const i32 nx = static_cast<i32>(x + sx), ny = static_cast<i32>(y + sy);
        if (dark(d, px, py) == (state == 1) &&
            (!tolerant || !inside(d, nx, ny) || dark(d, nx, ny) == (state == 1)) && ++state == 3)
            return static_cast<float>(i) * root(sx * sx + sy * sy);
    }
    return -1;
}

float module_size(const Decoder& d, const Corners& c) noexcept {
    float sum = 0;
    u32 count = 0;
    const Point pairs[4][2]{{c.top_left, c.top_right},
                            {c.top_right, c.top_left},
                            {c.top_left, c.bottom_left},
                            {c.bottom_left, c.top_left}};
    for (const auto& [from, to] : pairs) {
        const float ahead = runs_towards(d, from, to, c.module >= 4);
        const float behind = runs_towards(d, from, {2 * from.x - to.x, 2 * from.y - to.y}, c.module >= 4);
        const float width = ahead + behind - 1;
        if (ahead >= 0 && behind >= 0 && width > 0) {
            sum += width;
            ++count;
        }
    }
    return count ? sum / (7.f * static_cast<float>(count)) : 0;
}

struct Homography {
    float m[9];
};

Homography square_to_quad(Point p0, Point p1, Point p2, Point p3) noexcept {
    const float dx3 = p0.x - p1.x + p2.x - p3.x, dy3 = p0.y - p1.y + p2.y - p3.y;
    if (dx3 == 0 && dy3 == 0)
        return {{p1.x - p0.x, p3.x - p0.x, p0.x, p1.y - p0.y, p3.y - p0.y, p0.y, 0, 0, 1}};
    const float dx1 = p1.x - p2.x, dx2 = p3.x - p2.x, dy1 = p1.y - p2.y, dy2 = p3.y - p2.y;
    const float denominator = dx1 * dy2 - dx2 * dy1;
    const float g = (dx3 * dy2 - dx2 * dy3) / denominator, h = (dx1 * dy3 - dx3 * dy1) / denominator;
    return {{p1.x - p0.x + g * p1.x, p3.x - p0.x + h * p3.x, p0.x, p1.y - p0.y + g * p1.y, p3.y - p0.y + h * p3.y, p0.y,
             g, h, 1}};
}

Homography adjugate(const Homography& a) noexcept {
    const float* m = a.m;
    return {{m[4] * m[8] - m[5] * m[7], m[2] * m[7] - m[1] * m[8], m[1] * m[5] - m[2] * m[4],
             m[5] * m[6] - m[3] * m[8], m[0] * m[8] - m[2] * m[6], m[2] * m[3] - m[0] * m[5],
             m[3] * m[7] - m[4] * m[6], m[1] * m[6] - m[0] * m[7], m[0] * m[4] - m[1] * m[3]}};
}

Homography compose(const Homography& a, const Homography& b) noexcept {
    Homography r;
    for (u32 i = 0; i < 3; ++i)
        for (u32 j = 0; j < 3; ++j)
            r.m[i * 3 + j] = a.m[i * 3] * b.m[j] + a.m[i * 3 + 1] * b.m[3 + j] + a.m[i * 3 + 2] * b.m[6 + j];
    return r;
}

Point apply(const Homography& h, float u, float v) noexcept {
    const float w = h.m[6] * u + h.m[7] * v + h.m[8];
    return {(h.m[0] * u + h.m[1] * v + h.m[2]) / w, (h.m[3] * u + h.m[4] * v + h.m[5]) / w};
}

bool alignment_at(const Decoder& d, Point centre, Point across, Point down) noexcept {
    u32 wrong = 0;
    for (i32 j = -2; j <= 2; ++j)
        for (i32 i = -2; i <= 2; ++i) {
            const float x = centre.x + static_cast<float>(i) * across.x + static_cast<float>(j) * down.x;
            const float y = centre.y + static_cast<float>(i) * across.y + static_cast<float>(j) * down.y;
            const i32 px = static_cast<i32>(x), py = static_cast<i32>(y);
            const bool ring = maximum(absolute_value(i), absolute_value(j)) == 1;
            if (!inside(d, px, py) || dark(d, px, py) == ring) ++wrong;
        }
    return wrong <= 2;
}

bool alignment_runs(const Decoder& d, i32 x, i32 y, i32 dx, i32 dy, float module, float* length,
                    float* offset) noexcept {
    const u32 limit = static_cast<u32>(module * 2.5f) + 1;
    i32 px = x, py = y;
    const bool tolerant = module >= 4;
    const u32 back = run(d, &px, &py, -dx, -dy, true, limit, tolerant);
    const u32 before = run(d, &px, &py, -dx, -dy, false, limit, tolerant);
    px = x + dx;
    py = y + dy;
    const u32 ahead = run(d, &px, &py, dx, dy, true, limit, tolerant);
    const u32 after = run(d, &px, &py, dx, dy, false, limit, tolerant);
    *length = static_cast<float>(back + ahead);
    if (!back || !before || !after || before > limit || after > limit || *length < module * 0.5f ||
        *length > module * 2)
        return false;
    *offset = 1 + (static_cast<float>(ahead) - static_cast<float>(back)) * 0.5f;
    return true;
}

bool find_alignment(const Decoder& d, Point estimate, float module, Point across, Point down, Point* out) noexcept {
    for (u32 allowance = 4; allowance <= 8; allowance *= 2) {
        const float reach = static_cast<float>(allowance) * module;
        const i32 x0 = maximum(0, static_cast<i32>(estimate.x - reach));
        const i32 x1 = minimum(d.width, static_cast<i32>(estimate.x + reach));
        const i32 y0 = maximum(0, static_cast<i32>(estimate.y - reach));
        const i32 y1 = minimum(d.height, static_cast<i32>(estimate.y + reach));
        if (x1 - x0 < static_cast<i32>(3 * module) || y1 - y0 < static_cast<i32>(3 * module)) continue;
        const i32 middle = static_cast<i32>(estimate.y);
        for (i32 i = 0; i < 2 * (y1 - y0); ++i) {
            const i32 y = middle + ((i & 1) ? -((i + 1) >> 1) : (i >> 1));
            if (y < y0 || y >= y1) continue;
            for (i32 x = x0; x < x1; ++x) {
                float wide = 0, high = 0, offset = 0, vertical = 0;
                if (!dark(d, x, y) || (x > x0 && dark(d, x - 1, y)) ||
                    !alignment_runs(d, x, y, 1, 0, module, &wide, &offset) ||
                    !alignment_runs(d, x + static_cast<i32>(offset), y, 0, 1, module, &high, &vertical))
                    continue;
                const Point centre{static_cast<float>(x) + offset, static_cast<float>(y) + vertical};
                const float scale = (wide + high) / (2 * module);
                if (alignment_at(d, centre, {across.x * scale, across.y * scale}, {down.x * scale, down.y * scale})) {
                    *out = centre;
                    return true;
                }
            }
        }
    }
    return false;
}

bool module_at(const Decoder& d, u32 size, QrModule m) noexcept { return d.modules[m.y * size + m.x] != 0; }

i32 read_format(const Decoder& d, u32 size) noexcept {
    u32 first = 0, second = 0;
    for (u32 i = 0; i < 15; ++i) {
        first |= static_cast<u32>(module_at(d, size, qr_format_module(size, 0, i))) << i;
        second |= static_cast<u32>(module_at(d, size, qr_format_module(size, 1, i))) << i;
    }
    i32 best = -1;
    u32 nearest = 4;
    for (u32 data = 0; data < 32; ++data) {
        const u32 code = qr_format_code(data);
        const u32 off = minimum(__builtin_popcount(code ^ first), __builtin_popcount(code ^ second));
        if (off < nearest) {
            nearest = off;
            best = static_cast<i32>(data);
        }
    }
    return best;
}

u32 read_version(const Decoder& d, u32 size) noexcept {
    u32 first = 0, second = 0;
    for (u32 i = 0; i < 18; ++i) {
        first |= static_cast<u32>(module_at(d, size, {size - 11 + i % 3, i / 3})) << i;
        second |= static_cast<u32>(module_at(d, size, {i / 3, size - 11 + i % 3})) << i;
    }
    u32 best = 0, nearest = 4;
    for (u32 version = 7; version <= kMaximumVersion; ++version) {
        const u32 code = qr_version_code(version);
        const u32 off = minimum(__builtin_popcount(code ^ first), __builtin_popcount(code ^ second));
        if (off < nearest) {
            nearest = off;
            best = version;
        }
    }
    return best;
}

void read_codewords(Decoder* d, u32 size, u32 version, u32 mask, u32 count) noexcept {
    u32 bit = 0;
    const auto function = [&](u32 x, u32 y) noexcept { return qr_function_module(size, version, x, y); };
    qr_data_modules(size, function, [&](u32 x, u32 y) noexcept {
        if (bit < count * 8) {
            u8& byte = d->codewords[bit >> 3];
            byte = static_cast<u8>((byte << 1) | (module_at(*d, size, {x, y}) != qr_mask_bit(mask, x, y)));
        }
        ++bit;
    });
}

// Reed-Solomon over GF(256) with the polynomial 0x11D; generator roots 2^0 to 2^(n-1).
struct Field {
    u8 exp[512];
    u8 log[256];
};

constexpr Field make_field() noexcept {
    Field f{};
    u32 x = 1;
    for (u32 i = 0; i < 255; ++i) {
        f.exp[i] = f.exp[i + 255] = static_cast<u8>(x);
        f.log[x] = static_cast<u8>(i);
        x <<= 1;
        if (x & 0x100u) x ^= 0x11Du;
    }
    return f;
}
constexpr Field kField = make_field();

u8 multiply(u8 a, u8 b) noexcept { return a && b ? kField.exp[kField.log[a] + kField.log[b]] : 0; }

u8 divide(u8 a, u8 b) noexcept { return a ? kField.exp[kField.log[a] + 255 - kField.log[b]] : 0; }

bool correct(u8* block, u32 length, u32 error) noexcept {
    u8 syndromes[kMaximumErrorPerBlock];
    bool wrong = false;
    for (u32 j = 0; j < error; ++j) {
        u8 s = 0;
        for (u32 i = 0; i < length; ++i) s = static_cast<u8>(multiply(s, kField.exp[j]) ^ block[i]);
        syndromes[j] = s;
        wrong = wrong || s;
    }
    if (!wrong) return true;
    u8 locator[kMaximumErrorPerBlock + 1]{1}, previous[kMaximumErrorPerBlock + 1]{1};
    u32 errors = 0, shift = 1;
    u8 last = 1;
    for (u32 n = 0; n < error; ++n) {
        u8 discrepancy = syndromes[n];
        for (u32 i = 1; i <= errors; ++i) discrepancy ^= multiply(locator[i], syndromes[n - i]);
        if (!discrepancy) {
            ++shift;
            continue;
        }
        const u8 factor = divide(discrepancy, last);
        u8 saved[kMaximumErrorPerBlock + 1];
        const bool grow = 2 * errors <= n;
        if (grow) copy_bytes(saved, locator, sizeof(saved));
        for (u32 i = 0; i + shift <= kMaximumErrorPerBlock; ++i)
            locator[i + shift] ^= multiply(factor, previous[i]);
        if (grow) {
            errors = n + 1 - errors;
            copy_bytes(previous, saved, sizeof(saved));
            last = discrepancy;
            shift = 1;
        } else ++shift;
    }
    if (2 * errors > error) return false;
    u8 evaluator[kMaximumErrorPerBlock];
    for (u32 k = 0; k < errors; ++k) {
        u8 sum = 0;
        for (u32 i = 0; i <= k; ++i) sum ^= multiply(locator[i], syndromes[k - i]);
        evaluator[k] = sum;
    }
    u32 fixed = 0;
    for (u32 i = 0; i < length; ++i) {
        const u32 power = length - 1 - i;
        const u8 inverse = kField.exp[(255 - power % 255) % 255];
        u8 value = 0, derivative = 0, omega = 0, term = 1;
        for (u32 j = 0; j <= errors; ++j) {
            value ^= multiply(locator[j], term);
            if (j & 1u) derivative ^= multiply(locator[j], divide(term, inverse));
            if (j < errors) omega ^= multiply(evaluator[j], term);
            term = multiply(term, inverse);
        }
        if (value || !derivative) continue;
        block[i] ^= multiply(kField.exp[power % 255], divide(omega, derivative));
        ++fixed;
    }
    return fixed == errors;
}

struct Bits {
    const u8* data;
    u32 count;
    u32 at;
};

bool take(Bits* bits, u32 count, u32* value) noexcept {
    if (bits->count - bits->at < count) return false;
    u32 v = 0;
    for (u32 i = 0; i < count; ++i, ++bits->at)
        v = (v << 1) | ((bits->data[bits->at >> 3] >> (7 - (bits->at & 7))) & 1u);
    *value = v;
    return true;
}

struct Output {
    Slice<u8> payload;
    u32 bytes;
};

void put(Output* out, u32 byte) noexcept {
    if (out->bytes < out->payload.count) out->payload.data[out->bytes] = static_cast<u8>(byte);
    ++out->bytes;
}

bool parse(const u8* data, u32 bytes, u32 version, Output* out) noexcept {
    static constexpr char kAlphanumeric[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ $%*+-./:";
    Bits bits{data, bytes * 8, 0};
    const bool wide = version >= 10;
    u32 mode = 0;
    while (take(&bits, 4, &mode) && mode) {
        u32 count = 0, v = 0;
        switch (mode) {
        case 1: // numeric: three digits in 10 bits, two in 7, one in 4
            if (!take(&bits, wide ? 12 : 10, &count)) return false;
            for (; count >= 3; count -= 3) {
                if (!take(&bits, 10, &v) || v > 999) return false;
                put(out, '0' + v / 100);
                put(out, '0' + v / 10 % 10);
                put(out, '0' + v % 10);
            }
            if (count == 2) {
                if (!take(&bits, 7, &v) || v > 99) return false;
                put(out, '0' + v / 10);
                put(out, '0' + v % 10);
            } else if (count == 1) {
                if (!take(&bits, 4, &v) || v > 9) return false;
                put(out, '0' + v);
            }
            break;
        case 2: // alphanumeric: two characters in 11 bits, one in 6
            if (!take(&bits, wide ? 11 : 9, &count)) return false;
            for (; count >= 2; count -= 2) {
                if (!take(&bits, 11, &v) || v >= 45 * 45) return false;
                put(out, static_cast<u8>(kAlphanumeric[v / 45]));
                put(out, static_cast<u8>(kAlphanumeric[v % 45]));
            }
            if (count) {
                if (!take(&bits, 6, &v) || v >= 45) return false;
                put(out, static_cast<u8>(kAlphanumeric[v]));
            }
            break;
        case 4: // bytes
            if (!take(&bits, wide ? 16 : 8, &count)) return false;
            for (; count; --count) {
                if (!take(&bits, 8, &v)) return false;
                put(out, v);
            }
            break;
        case 7: // ECI designator: one, two or three bytes
            if (!take(&bits, 8, &v) || ((v & 0x80u) && !take(&bits, (v & 0xC0u) == 0x80u ? 8 : 16, &count)) ||
                (v & 0xE0u) == 0xE0u)
                return false;
            break;
        case 3: // structured append header
            if (!take(&bits, 16, &v)) return false;
            break;
        case 5: // FNC1 in the first position
            break;
        case 9: // FNC1 in the second position: the application indicator
            if (!take(&bits, 8, &v)) return false;
            break;
        default: // Kanji, Hanzi or not a mode
            return false;
        }
    }
    return true;
}

QrDecodeError decode_size(Decoder* d, const Corners& c, float module, u32 size, Output* out) noexcept {
    u32 version = (size - 17) / 4;
    const float far = static_cast<float>(size) - 3.5f;
    Point corner{c.top_right.x - c.top_left.x + c.bottom_left.x, c.top_right.y - c.top_left.y + c.bottom_left.y};
    float corner_module = far;
    if (version >= 2) {
        const float scale = 1 - 3 / (static_cast<float>(size) - 7);
        const Point estimate{c.top_left.x + scale * (corner.x - c.top_left.x),
                             c.top_left.y + scale * (corner.y - c.top_left.y)};
        const float span = static_cast<float>(size) - 7;
        const Point across{(c.top_right.x - c.top_left.x) / span, (c.top_right.y - c.top_left.y) / span};
        const Point down{(c.bottom_left.x - c.top_left.x) / span, (c.bottom_left.y - c.top_left.y) / span};
        Point found{};
        if (find_alignment(*d, estimate, module, across, down, &found)) {
            corner = found;
            corner_module = static_cast<float>(size) - 6.5f;
        }
    }
    const Homography from_symbol =
        compose(square_to_quad(c.top_left, c.top_right, corner, c.bottom_left),
                adjugate(square_to_quad({3.5f, 3.5f}, {far, 3.5f}, {corner_module, corner_module}, {3.5f, far})));
    const i32 reach = static_cast<i32>(module * 0.25f);
    for (u32 y = 0; y < size; ++y)
        for (u32 x = 0; x < size; ++x) {
            const Point p = apply(from_symbol, static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f);
            if (!(p.x > -2 && p.y > -2 && p.x < static_cast<float>(d->width) + 2 &&
                  p.y < static_cast<float>(d->height) + 2))
                return QrDecodeError::unreadable;
            const i32 px = clamp_value(static_cast<i32>(p.x), 0, d->width - 1);
            const i32 py = clamp_value(static_cast<i32>(p.y), 0, d->height - 1);
            const u8* row = d->pixels + static_cast<u32>(py) * d->stride;
            const u32 up = static_cast<u32>(maximum(py - reach, 0));
            const u32 below = static_cast<u32>(minimum(py + reach, d->height - 1));
            const u32 sum = row[px] + row[maximum(px - reach, 0)] + row[minimum(px + reach, d->width - 1)] +
                            d->pixels[up * d->stride + static_cast<u32>(px)] +
                            d->pixels[below * d->stride + static_cast<u32>(px)];
            d->modules[y * size + x] =
                sum <= 5u * d->thresholds[static_cast<u32>(py >> 3) * d->blocks_wide + static_cast<u32>(px >> 3)];
        }
    if (version >= 7) {
        const u32 named = read_version(*d, size);
        if (named && named != version) return QrDecodeError::unreadable;
    }
    const i32 format = read_format(*d, size);
    if (format < 0) return QrDecodeError::unreadable;
    const QrLevel level = kQrLevels[version - 1][(static_cast<u32>(format) >> 3) ^ 1];
    const u32 total = kQrCodewords[version - 1];
    read_codewords(d, size, version, static_cast<u32>(format) & 7, total);
    // Blocks interleave codeword by codeword: the data of every block (the longer ones last), then their error
    // codewords.
    const u32 data_total = total - level.error * level.blocks;
    const u32 short_data = data_total / level.blocks;
    const u32 short_blocks = level.blocks - data_total % level.blocks;
    u32 written = 0;
    for (u32 b = 0; b < level.blocks; ++b) {
        const u32 data = short_data + (b >= short_blocks);
        for (u32 i = 0; i < short_data; ++i) d->block[i] = d->codewords[i * level.blocks + b];
        if (b >= short_blocks)
            d->block[short_data] = d->codewords[short_data * level.blocks + b - short_blocks];
        for (u32 i = 0; i < level.error; ++i)
            d->block[data + i] = d->codewords[data_total + i * level.blocks + b];
        if (!correct(d->block, data + level.error, level.error)) return QrDecodeError::unreadable;
        copy_bytes(d->data + written, d->block, data);
        written += data;
    }
    out->bytes = 0;
    if (!parse(d->data, written, version, out)) return QrDecodeError::unreadable;
    return out->bytes <= out->payload.count ? QrDecodeError::none : QrDecodeError::output_too_small;
}

QrDecodeError decode_corners(Decoder* d, const Corners& c, Output* out) noexcept {
    float module = module_size(*d, c);
    if (module < 1) return QrDecodeError::unreadable;
    const i32 across = static_cast<i32>(distance(c.top_left, c.top_right) / module + 0.5f);
    const i32 down = static_cast<i32>(distance(c.top_left, c.bottom_left) / module + 0.5f);
    i32 size = (across + down) / 2 + 7;
    size += (size & 3) == 0 ? 1 : (size & 3) == 2 ? -1 : (size & 3) == 3 ? 2 : 0;
    const i32 sizes[3]{size, size - 4, size + 4};
    for (i32 candidate : sizes) {
        if (candidate < 21 || candidate > static_cast<i32>(kMaximumSize)) continue;
        const QrDecodeError error = decode_size(d, c, module, static_cast<u32>(candidate), out);
        if (error != QrDecodeError::unreadable) return error;
        if (candidate >= 45) {
            const u32 version = read_version(*d, static_cast<u32>(candidate));
            if (version && 17 + 4 * version != static_cast<u32>(candidate)) {
                const QrDecodeError named = decode_size(d, c, module, 17 + 4 * version, out);
                if (named != QrDecodeError::unreadable) return named;
            }
        }
    }
    return QrDecodeError::unreadable;
}

#pragma clang attribute pop

} // namespace

QrDecodeResult qr_decode(QrDecoder* decoder, const QrFrame& frame, Slice<u8> payload) noexcept {
    auto* d = __builtin_launder(reinterpret_cast<Decoder*>(decoder->storage));
    const bool hd = frame.size == QrFrameSize::hd;
    d->pixels = frame.pixels;
    d->width = hd ? 1280 : 640;
    d->height = hd ? 720 : 480;
    d->stride = static_cast<u32>(d->width) + frame.padding;
    d->blocks_wide = static_cast<u32>(d->width) / 8;
    d->finder_count = 0;
    make_thresholds(d);
    scan(d);
    if (d->finder_count < 3) return {0, QrDecodeError::no_symbol};
    Corners sets[3];
    const u32 count = choose(*d, sets);
    for (u32 i = 0; i < count; ++i) {
        Output out{payload, 0};
        const QrDecodeError error = decode_corners(d, sets[i], &out);
        if (error != QrDecodeError::unreadable)
            return {error == QrDecodeError::none ? out.bytes : 0, error};
    }
    return {0, QrDecodeError::unreadable};
}

} // namespace maicord
