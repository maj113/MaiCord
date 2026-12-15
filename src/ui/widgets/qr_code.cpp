#include "maicord/ui/widgets/qr_code.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/media/image/qr_symbol.hpp"

namespace maicord {
namespace {

constexpr u32 kMaximumCodewords = 346;
constexpr u32 kMaximumDataCodewords = 216;
constexpr u32 kMaximumErrorPerBlock = 26;
constexpr u32 kMaximumBlocks = 5;

static_assert(kQrCodeMaximumVersion == kQrSymbolMaximumVersion);

constexpr u32 data_codewords(u32 version) noexcept {
    const QrLevel level = kQrLevels[version - 1][1];
    return kQrCodewords[version - 1] - level.error * level.blocks;
}
static_assert(data_codewords(5) == 86 && data_codewords(10) == kMaximumDataCodewords);

struct BitBuffer {
    u8 data[kMaximumDataCodewords];
    u32 bits;
};

void append_bits(BitBuffer* buffer, u32 value, u32 count) noexcept {
    for (u32 i = count; i; --i, ++buffer->bits)
        buffer->data[buffer->bits >> 3] |= static_cast<u8>(((value >> (i - 1)) & 1u) << (7 - (buffer->bits & 7)));
}

u8 multiply(u8 a, u8 b) noexcept {
    u8 product = 0;
    for (; b; b >>= 1) {
        if (b & 1) product ^= a;
        a = static_cast<u8>((a << 1) ^ ((a & 0x80) ? 0x1D : 0));
    }
    return product;
}

// The generator polynomial of `degree` error codewords, from the roots 2^0 .. 2^(degree-1).
void make_divisor(u32 degree, u8* divisor) noexcept {
    clear_bytes(divisor, degree);
    divisor[degree - 1] = 1;
    u8 root = 1;
    for (u32 step = 0; step < degree; ++step, root = multiply(root, 2))
        for (u32 i = 0; i < degree; ++i)
            divisor[i] = static_cast<u8>(multiply(divisor[i], root) ^ (i + 1 < degree ? divisor[i + 1] : 0));
}

void make_remainder(const u8* data, u32 count, const u8* divisor, u32 degree, u8* remainder) noexcept {
    clear_bytes(remainder, degree);
    for (u32 index = 0; index < count; ++index) {
        const u8 factor = data[index] ^ remainder[0];
        for (u32 i = 0; i < degree; ++i)
            remainder[i] = static_cast<u8>((i + 1 < degree ? remainder[i + 1] : 0) ^ multiply(divisor[i], factor));
    }
}

struct Grid {
    u32 size, version;
    u8 modules[kQrCodeMaximumSize * kQrCodeMaximumSize];
    u8 functions[kQrCodeMaximumSize * kQrCodeMaximumSize];
};

void set(Grid* grid, i32 x, i32 y, bool dark) noexcept {
    if (x >= 0 && y >= 0 && x < static_cast<i32>(grid->size) && y < static_cast<i32>(grid->size)) {
        grid->modules[y * static_cast<i32>(grid->size) + x] = dark;
        grid->functions[y * static_cast<i32>(grid->size) + x] = 1;
    }
}

void draw_format(Grid* grid, u32 mask) noexcept {
    // Error-correction level M has format bits 00.
    const u32 bits = qr_format_code(mask);
    for (u32 i = 0; i < 15; ++i)
        for (u32 copy = 0; copy < 2; ++copy) {
            const QrModule m = qr_format_module(grid->size, copy, i);
            set(grid, static_cast<i32>(m.x), static_cast<i32>(m.y), (bits >> i) & 1);
        }
    set(grid, 8, static_cast<i32>(grid->size) - 8, true);
}

void draw_functions(Grid* grid) noexcept {
    const i32 size = static_cast<i32>(grid->size);
    for (i32 i = 0; i < size; ++i) {
        set(grid, 6, i, !(i & 1));
        set(grid, i, 6, !(i & 1));
    }
    const i32 finders[3][2]{{3, 3}, {size - 4, 3}, {3, size - 4}};
    for (const auto& finder : finders)
        for (i32 y = -4; y <= 4; ++y)
            for (i32 x = -4; x <= 4; ++x) {
                const i32 ring = maximum(absolute_value(x), absolute_value(y));
                set(grid, finder[0] + x, finder[1] + y, ring != 2 && ring != 4);
            }
    if (grid->version >= 2) {
        const i32 last = size - 7;
        const i32 centres[3]{6, grid->version >= 7 ? (6 + last) / 2 : last, last};
        const u32 count = grid->version >= 7 ? 3 : 2;
        for (u32 row = 0; row < count; ++row)
            for (u32 column = 0; column < count; ++column) {
                if ((row == 0 && column == 0) || (row == 0 && column == count - 1) || (row == count - 1 && column == 0))
                    continue;
                for (i32 y = -2; y <= 2; ++y)
                    for (i32 x = -2; x <= 2; ++x)
                        set(grid, centres[column] + x, centres[row] + y,
                            maximum(absolute_value(x), absolute_value(y)) != 1);
            }
    }
    draw_format(grid, 0);
    if (grid->version >= 7) {
        const u32 bits = qr_version_code(grid->version);
        for (u32 i = 0; i < 18; ++i) {
            const i32 a = size - 11 + static_cast<i32>(i % 3), b = static_cast<i32>(i / 3);
            set(grid, a, b, (bits >> i) & 1);
            set(grid, b, a, (bits >> i) & 1);
        }
    }
}

void apply_mask(Grid* grid, u32 mask) noexcept {
    for (u32 y = 0; y < grid->size; ++y)
        for (u32 x = 0; x < grid->size; ++x)
            if (!grid->functions[y * grid->size + x] && qr_mask_bit(mask, x, y))
                grid->modules[y * grid->size + x] ^= 1;
}

// The runs of one line, newest first; the light border outside the symbol counts as `size` modules.
void push_run(u32 size, u32 run, u32 history[7]) noexcept {
    if (!history[0]) run += size;
    for (u32 i = 6; i; --i) history[i] = history[i - 1];
    history[0] = run;
}

u32 finder_like(const u32 history[7]) noexcept {
    const u32 n = history[1];
    const bool core = n > 0 && history[2] == n && history[3] == n * 3 && history[4] == n && history[5] == n;
    return static_cast<u32>(core && history[0] >= n * 4 && history[6] >= n) +
           static_cast<u32>(core && history[6] >= n * 4 && history[0] >= n);
}

// The mask penalty of section 7.8.3.
u32 penalty(const Grid& grid) noexcept {
    const u32 size = grid.size, modules = size * size;
    const u8* m = grid.modules;
    u32 score = 0;
    for (u32 axis = 0; axis < 2; ++axis)
        for (u32 line = 0; line < size; ++line) {
            bool previous = false;
            u32 run = 0;
            u32 history[7]{};
            for (u32 offset = 0; offset < size; ++offset) {
                const bool dark = m[axis ? offset * size + line : line * size + offset] != 0;
                if (dark == previous) {
                    score += ++run == 5 ? 3 : run > 5;
                    continue;
                }
                push_run(size, run, history);
                if (!previous) score += finder_like(history) * 40;
                previous = dark;
                run = 1;
            }
            if (previous) {
                push_run(size, run, history);
                run = 0;
            }
            push_run(size, run + size, history);
            score += finder_like(history) * 40;
        }
    for (u32 y = 0; y + 1 < size; ++y)
        for (u32 x = 0; x + 1 < size; ++x) {
            const u8 color = m[y * size + x];
            score += 3 * (m[y * size + x + 1] == color && m[(y + 1) * size + x] == color &&
                          m[(y + 1) * size + x + 1] == color);
        }
    u32 dark = 0;
    for (u32 i = 0; i < modules; ++i) dark += m[i];
    const u32 balance = dark * 20 > modules * 10 ? dark * 20 - modules * 10 : modules * 10 - dark * 20;
    const u32 quotient = (balance + modules - 1) / modules;
    return score + (quotient ? quotient - 1 : 0) * 10;
}

bool packed_module(const u8* modules, u32 size, u32 x, u32 y) noexcept {
    const u32 index = y * size + x;
    return (modules[index >> 3] >> (index & 7u)) & 1u;
}

} // namespace

bool qr_code_encode_m(ConstSlice<u8> payload, u32 minimum_version, u32 maximum_size, u8* modules, u8* size,
                      u8* mask) noexcept {
    const u32 maximum_version = (maximum_size - 17) / 4;
    u32 version = minimum_version;
    while (version <= maximum_version && 4 + (version < 10 ? 8 : 16) + payload.count * 8 > data_codewords(version) * 8)
        ++version;
    if (version > maximum_version) return false;
    const u32 data_count = data_codewords(version);
    BitBuffer bits{};
    append_bits(&bits, 0x4, 4);
    append_bits(&bits, payload.count, version < 10 ? 8 : 16);
    for (u32 index = 0; index < payload.count; ++index) append_bits(&bits, payload[index], 8);
    append_bits(&bits, 0, minimum(data_count * 8 - bits.bits, 4u));
    bits.bits = (bits.bits + 7) & ~7u;
    for (bool alternate = false; bits.bits < data_count * 8; alternate = !alternate)
        append_bits(&bits, alternate ? 0x11u : 0xECu, 8);

    const QrLevel level = kQrLevels[version - 1][1];
    const u32 blocks = level.blocks, error_count = level.error;
    const u32 short_blocks = blocks - kQrCodewords[version - 1] % blocks;
    const u32 short_data = kQrCodewords[version - 1] / blocks - error_count;
    u8 divisor[kMaximumErrorPerBlock];
    make_divisor(error_count, divisor);
    u8 error[kMaximumBlocks][kMaximumErrorPerBlock];
    u32 block_start[kMaximumBlocks];
    for (u32 block = 0, at = 0; block < blocks; ++block) {
        const u32 length = short_data + (block >= short_blocks);
        block_start[block] = at;
        make_remainder(bits.data + at, length, divisor, error_count, error[block]);
        at += length;
    }
    u8 codewords[kMaximumCodewords];
    u32 codeword_count = 0;
    for (u32 index = 0; index <= short_data; ++index)
        for (u32 block = 0; block < blocks; ++block)
            if (index < short_data || block >= short_blocks)
                codewords[codeword_count++] = bits.data[block_start[block] + index];
    for (u32 index = 0; index < error_count; ++index)
        for (u32 block = 0; block < blocks; ++block)
            codewords[codeword_count++] = error[block][index];

    static Grid grid;
    grid.size = 17 + 4 * version;
    grid.version = version;
    clear_bytes(grid.functions, grid.size * grid.size);
    draw_functions(&grid);
    u32 bit = 0;
    const auto function = [&](u32 x, u32 y) noexcept { return grid.functions[y * grid.size + x] != 0; };
    qr_data_modules(grid.size, function, [&](u32 x, u32 y) noexcept {
        // The remainder bits after the last codeword stay light.
        grid.modules[y * grid.size + x] = bit < codeword_count * 8 && ((codewords[bit >> 3] >> (7 - (bit & 7))) & 1);
        ++bit;
    });
    u32 best_mask = 0, best_penalty = ~0u;
    for (u32 candidate = 0; candidate < 8; ++candidate) {
        apply_mask(&grid, candidate);
        draw_format(&grid, candidate);
        const u32 current = penalty(grid);
        if (current < best_penalty) {
            best_penalty = current;
            best_mask = candidate;
        }
        apply_mask(&grid, candidate);
    }
    apply_mask(&grid, best_mask);
    draw_format(&grid, best_mask);

    clear_bytes(modules, (maximum_size * maximum_size + 7) / 8);
    for (u32 index = 0; index < grid.size * grid.size; ++index)
        modules[index >> 3] |= static_cast<u8>(grid.modules[index] << (index & 7u));
    *size = static_cast<u8>(grid.size);
    *mask = static_cast<u8>(best_mask);
    return true;
}

bool qr_code_paint(PaintStream* stream, const UiRect& area, QrCodeModules code, float dpi_scale, float quiet_dip,
                   Color dark) noexcept {
    const i32 modules = static_cast<i32>(code.size);
    const i32 left_px = static_cast<i32>(area.left * dpi_scale + 0.5f);
    const i32 top_px = static_cast<i32>(area.top * dpi_scale + 0.5f);
    const i32 extent_px = static_cast<i32>((area.right - area.left) * dpi_scale + 0.5f);
    const i32 quiet_px = static_cast<i32>(quiet_dip * dpi_scale + 0.5f);
    const i32 module_px = modules ? (extent_px - 2 * quiet_px) / modules : 0;
    if (module_px <= 0) return false;
    const i32 symbol_px = module_px * modules;
    const i32 origin_x_px = left_px + (extent_px - symbol_px) / 2;
    const i32 origin_y_px = top_px + (extent_px - symbol_px) / 2;
    const float dip_per_pixel = 1.0f / dpi_scale;
    struct Run {
        u8 left, right, top;
    };
    constexpr u32 kMaximumRunsPerRow = (kQrCodeMaximumSize + 1) / 2;
    const auto push = [&](const Run& run, u32 bottom) noexcept {
        return paint_stream_push(stream, static_cast<float>(origin_x_px + run.left * module_px) * dip_per_pixel,
                                 static_cast<float>(origin_y_px + run.top * module_px) * dip_per_pixel,
                                 static_cast<float>(origin_x_px + run.right * module_px) * dip_per_pixel,
                                 static_cast<float>(origin_y_px + static_cast<i32>(bottom) * module_px) * dip_per_pixel,
                                 dark);
    };
    const u32 size = code.size;
    Run active[kMaximumRunsPerRow];
    u32 active_count = 0;
    for (u32 y = 0; y < size; ++y) {
        Run next[kMaximumRunsPerRow];
        bool matched[kMaximumRunsPerRow]{};
        u32 next_count = 0;
        for (u32 x = 0; x < size;) {
            if (!packed_module(code.modules, size, x, y)) {
                ++x;
                continue;
            }
            Run run{static_cast<u8>(x), 0, static_cast<u8>(y)};
            while (x < size && packed_module(code.modules, size, x, y)) ++x;
            run.right = static_cast<u8>(x);
            for (u32 index = 0; index < active_count; ++index)
                if (!matched[index] && active[index].left == run.left && active[index].right == run.right) {
                    run.top = active[index].top;
                    matched[index] = true;
                    break;
                }
            next[next_count++] = run;
        }
        for (u32 index = 0; index < active_count; ++index)
            if (!matched[index] && !push(active[index], y)) return false;
        active_count = next_count;
        copy_bytes(active, next, next_count * sizeof(Run));
    }
    for (u32 index = 0; index < active_count; ++index)
        if (!push(active[index], size)) return false;
    return true;
}

} // namespace maicord
