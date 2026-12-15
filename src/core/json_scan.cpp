#include "maicord/core/json_scan.hpp"
#include "maicord/core/memory.hpp"

#include "maicord/core/intrinsics.hpp"
#include "maicord/sys/simd_haswell.hpp"

namespace maicord {
namespace {

// One 64-byte chunk as bit masks (bit i = byte i).
struct ChunkMasks {
    u64 quotes;
    u64 backslashes;
    u64 structurals;
    u64 controls;
};

MAICORD_HASWELL __forceinline u64 lane_mask(__m256i lane, u32 shift) noexcept {
    return static_cast<u64>(static_cast<u32>(_mm256_movemask_epi8(lane))) << shift;
}

// {}[]:, by nibble lookup: a byte is structural when the classes selected by
// its low and high nibbles intersect (',' 2C, ':' 3A, '[' 5B, ']' 5D, '{' 7B,
// '}' 7D). Bytes >= 0x80 select an empty high-nibble class. Each table holds its
// 16 classes twice, one copy for each 128-bit lane of a shuffle.
alignas(32) constexpr char kLowClasses[32]{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 4, 1, 4, 0, 0,
                                          0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 4, 1, 4, 0, 0};
alignas(32) constexpr char kHighClasses[32]{0, 0, 1, 2, 0, 4, 0, 4, 0, 0, 0, 0, 0, 0, 0, 0,
                                           0, 0, 1, 2, 0, 4, 0, 4, 0, 0, 0, 0, 0, 0, 0, 0};
MAICORD_HASWELL __forceinline ChunkMasks classify_chunk(const char* input) noexcept {
    const __m256i low_table = _mm256_loadu_si256(reinterpret_cast<const __m256i_u*>(kLowClasses));
    const __m256i high_table = _mm256_loadu_si256(reinterpret_cast<const __m256i_u*>(kHighClasses));
    const __m256i nibble = _mm256_set1_epi8(0x0F);
    const __m256i quote = _mm256_set1_epi8('"');
    const __m256i backslash = _mm256_set1_epi8('\\');
    const __m256i control_bits = _mm256_set1_epi8(-32);
    const __m256i zero = _mm256_setzero_si256();
    ChunkMasks masks{};
    for (u32 lane = 0; lane < 2; ++lane) {
        const __m256i bytes = _mm256_loadu_si256(reinterpret_cast<const __m256i_u*>(input + lane * 32));
        const __m256i low = _mm256_shuffle_epi8(low_table, _mm256_and_si256(bytes, nibble));
        const __m256i high = _mm256_shuffle_epi8(high_table, _mm256_and_si256(_mm256_srli_epi16(bytes, 4), nibble));
        const __m256i structural = _mm256_cmpeq_epi8(_mm256_and_si256(low, high), zero);
        masks.quotes |= lane_mask(_mm256_cmpeq_epi8(bytes, quote), lane * 32);
        masks.backslashes |= lane_mask(_mm256_cmpeq_epi8(bytes, backslash), lane * 32);
        masks.structurals |= lane_mask(structural, lane * 32);
        masks.controls |= lane_mask(_mm256_cmpeq_epi8(_mm256_and_si256(bytes, control_bits), zero), lane * 32);
    }
    masks.structurals = ~masks.structurals;
    return masks;
}

// Bits of characters preceded by an odd run of backslashes. A run carried in
// from the previous chunk escapes this chunk's first byte.
__forceinline u64 escaped_bits(u64 backslashes, u64* carried) noexcept {
    constexpr u64 odd = 0xAAAAAAAAAAAAAAAAull;
    const u64 potential = backslashes & ~*carried;
    const u64 maybe_escaped = potential << 1;
    const u64 series = ((maybe_escaped | odd) - potential) ^ odd;
    const u64 escaped = series ^ (backslashes | *carried);
    *carried = (series & backslashes) >> 63;
    return escaped;
}

// Bit i: an odd number of quotes at or before i (inclusive prefix XOR).
__forceinline u64 prefix_xor(u64 bits) noexcept {
    const __m128i product =
        _mm_clmulepi64_si128(_mm_cvtsi64_si128(static_cast<long long>(bits)), _mm_set1_epi8(-1), 0);
    return static_cast<u64>(_mm_cvtsi128_si64(product));
}

JsonScanResult scan_scalar(Utf8View input, Slice<u32> output) noexcept {
    u32 output_count = 0;
    u32 preceding_backslashes = 0;
    bool inside_string = false;
    for (u32 offset = 0; offset < input.bytes; ++offset) {
        const u8 value = static_cast<u8>(input.data[offset]);
        const bool quote = value == '"' && (preceding_backslashes & 1u) == 0;
        if (quote) {
            if (output_count >= output.count) return JsonScanResult{offset, JsonScanError::output_overflow};
            output[output_count++] = offset;
            inside_string = !inside_string;
        } else if (inside_string && value < 0x20) {
            return JsonScanResult{offset, JsonScanError::control_in_string};
        } else if (!inside_string &&
                   (value == '{' || value == '}' || value == '[' || value == ']' || value == ':' ||
                    value == ',')) {
            if (output_count >= output.count) return JsonScanResult{offset, JsonScanError::output_overflow};
            output[output_count++] = offset;
        }
        preceding_backslashes = value == '\\' ? preceding_backslashes + 1 : 0;
    }
    return inside_string ? JsonScanResult{input.bytes, JsonScanError::unterminated_string}
                         : JsonScanResult{output_count, JsonScanError::none};
}

struct ScanState {
    u64 escape_carry;
    u64 inside;  // all ones while a string continues into the next chunk
    u32 count;
};

enum class ChunkResult : u8 { ok, overflow, control };

// Eight offsets from the lowest set bits of *bits. An empty mask stores 63 + base: the high bit
// keeps the scan input nonzero, so there is no branch for "no bit left". The empty asm hides each
// offset from the vectorizer, so the compiler keeps eight scalar stores and does not pack them into
// vector inserts (larger, more uops). It is not volatile: -fms-volatile makes a volatile store a
// release store, an stlr on AArch64.
__forceinline void store_eight(u32* out, u64* bits, u32 base) noexcept {
    u64 rest = *bits;
    for (u32 k = 0; k < 8; ++k) {
        u32 offset = base + lowest_set_bit(rest | 1ull << 63);
        __asm__("" : "+r"(offset));
        out[k] = offset;
        rest &= rest - 1;
    }
    *bits = rest;
}

// valid: bytes of this chunk that belong to the input (all for whole chunks).
MAICORD_HASWELL __forceinline ChunkResult scan_chunk(const char* chunk, u64 valid, u32 base, ScanState* state,
                                                     Slice<u32> output, u32* error_offset) noexcept {
    const ChunkMasks masks = classify_chunk(chunk);
    // Without a backslash in the chunk or a run carried in, nothing is escaped and the carry stays clear.
    const u64 escaped = masks.backslashes | state->escape_carry ? escaped_bits(masks.backslashes, &state->escape_carry) : 0;
    const u64 quotes = masks.quotes & ~escaped & valid;
    const u64 inside = prefix_xor(quotes) ^ state->inside;
    if (masks.controls & inside & valid) return ChunkResult::control;
    state->inside = static_cast<u64>(static_cast<i64>(inside) >> 63);
    u64 emitted = quotes | (masks.structurals & ~inside & valid);
    const u32 pending = population_count(emitted);
    u32* out = output.data + state->count;
    const u32 room = output.count - state->count;
    if (room >= 64) {
        // Whole blocks of eight stores, past `pending` when it is not a multiple: with 64 slots free they
        // stay inside the output, and the next chunk (or nothing) overwrites them.
        state->count += pending;
        store_eight(out, &emitted, base);
        store_eight(out + 8, &emitted, base);
        // The target attribute changes the unroll heuristics. The loops of this function stay as written: unrolled,
        // they cost more bytes than the AVX2 classification saves.
#pragma nounroll
        for (u32 i = 16; i < pending; i += 8) store_eight(out + i, &emitted, base);
        return ChunkResult::ok;
    }
    if (pending <= room) {
        state->count += pending;
#pragma nounroll
        while (emitted) {
            *out++ = base + lowest_set_bit(emitted);
            emitted &= emitted - 1;
        }
        return ChunkResult::ok;
    }
#pragma nounroll
    for (u32 left = room; left; --left) {
        *out++ = base + lowest_set_bit(emitted);
        emitted &= emitted - 1;
    }
    state->count = output.count;
    *error_offset = base + lowest_set_bit(emitted);
    return ChunkResult::overflow;
}

// Containers shorter than this are cheaper to scan than to look up.
constexpr u32 kServedMinimumBytes = 256;

// The document json_scan_source_set registered: input, its exact structural index, and the thread that owns it. One
// thread at a time owns it: json_scan_source_set claims it with a compare-exchange from 0 (or from the caller's own
// id) and writes the other fields only after the claim, and the owner gives it up with a release store of 0. Only the
// owner reads the other fields, after its own writes. Other threads only compare `owner` with their own id, which
// they find there only after their own claim.
struct ScanSource {
    const char* input;
    u32 bytes;
    const u32* index;
    u32 count;
    u32 owner;
};
ScanSource g_source;

inline u32 source_owner() noexcept { return __atomic_load_n(&g_source.owner, __ATOMIC_RELAXED); }
// The owner's last read of the fields comes before the store, so the next claim's writes come after it.
inline void release_source() noexcept { __atomic_store_n(&g_source.owner, 0u, __ATOMIC_RELEASE); }

u32 first_at_or_after(const u32* index, u32 count, u32 value) noexcept {
    u32 first = 0, last = count;
    while (first < last) {
        const u32 middle = first + (last - first) / 2;
        if (index[middle] < value) first = middle + 1;
        else last = middle;
    }
    return first;
}

// The scan of a container inside the registered document, answered by rebasing its entries; false when the
// scan has to run (another input, a range that is not a whole container, output over the index).
bool serve_from_source(const Utf8View& input, const Slice<u32>& output, JsonScanResult* result) noexcept {
    const auto at = reinterpret_cast<usize>(input.data), base = reinterpret_cast<usize>(g_source.input);
    if (at < base || at - base > g_source.bytes || input.bytes > g_source.bytes - (at - base) ||
        (input.data[0] != '{' && input.data[0] != '[') ||
        (input.data[input.bytes - 1] != '}' && input.data[input.bytes - 1] != ']'))
        return false;
    const auto out = reinterpret_cast<usize>(output.data), index = reinterpret_cast<usize>(g_source.index);
    if (out < index + usize{g_source.count} * 4 && index < out + usize{output.count} * 4) {
        // The scan would overwrite the index: it stops being a source.
        release_source();
        return false;
    }
    const u32 begin = static_cast<u32>(at - base), end = begin + input.bytes;
    const u32 first = first_at_or_after(g_source.index, g_source.count, begin);
    const u32 last = first + first_at_or_after(g_source.index + first, g_source.count - first, end);
    if (first == last || g_source.index[first] != begin || g_source.index[last - 1] != end - 1)
        return false;
    const u32 count = last - first;
    const u32 stored = count < output.count ? count : output.count;
    for (u32 i = 0; i < stored; ++i) output.data[i] = g_source.index[first + i] - begin;
    *result = stored < count ? JsonScanResult{g_source.index[first + stored] - begin, JsonScanError::output_overflow}
                             : JsonScanResult{count, JsonScanError::none};
    return true;
}

// The scan proper. It needs callee-saved XMM registers, so it stays out of line: a document the source serves,
// or an invalid view, returns without saving them. The fields come one by one: views as arguments made LTO pass
// json_scan_structurals_avx1's views through memory. The views are rebuilt as value copies, so the structural
// stores do not force reloads.
MAICORD_HASWELL __declspec(noinline) JsonScanResult scan_chunks(const char* data, u32 bytes, u32* structurals,
                                                                u32 capacity) noexcept {
    const Utf8View input{data, bytes};
    const Slice<u32> output{structurals, capacity};
    ScanState state{};
    u32 error_offset = 0;
    alignas(16) char tail[64];
    // One chunk site: the final partial chunk is padded into `tail` and runs
    // the same inlined body with only its valid bytes enabled.
    for (u32 offset = 0; offset < input.bytes; offset += 64) {
        const u32 remaining = input.bytes - offset;
        const char* chunk = input.data + offset;
        u64 valid = ~0ull;
        if (remaining < 64) {
            clear_bytes(tail, sizeof(tail));
            copy_bytes(tail, chunk, remaining);
            chunk = tail;
            valid = (1ull << remaining) - 1;
        }
        const ChunkResult result = scan_chunk(chunk, valid, offset, &state, output, &error_offset);
        if (result == ChunkResult::control) return scan_scalar(input, output);
        if (result == ChunkResult::overflow)
            return JsonScanResult{error_offset, JsonScanError::output_overflow};
    }

    if (state.inside) return scan_scalar(input, output);
    return JsonScanResult{state.count, JsonScanError::none};
}

} // namespace

void json_scan_source_set(const Utf8View& input, const ConstSlice<u32>& index) noexcept {
    const u32 self = current_thread_id();
    u32 owner = 0;
    // Another thread's source stays as it is: this thread then scans as if it had registered none.
    if (!__atomic_compare_exchange_n(&g_source.owner, &owner, self, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED) &&
        owner != self)
        return;
    if (!input.data || !index.data || !index.count) {
        release_source();
        return;
    }
    g_source.input = input.data;
    g_source.bytes = input.bytes;
    g_source.index = index.data;
    g_source.count = index.count;
}

void json_scan_source_clear() noexcept {
    if (source_owner() == current_thread_id()) release_source();
}

// 64-byte chunks: quote, backslash, structural and control masks from AVX2
// lookups, odd backslash runs resolved with carries, string interiors from a
// carry-less prefix XOR. Malformed input (a control character inside a string
// or an unterminated string) is rescanned by the scalar reference so results
// and error offsets match it exactly.
JsonScanResult json_scan_structurals_avx1(const Utf8View& input_view, const Slice<u32>& output_view) noexcept {
    // Value copies: each view is read once, and LTO passes its fields in registers.
    const Utf8View input = input_view;
    const Slice<u32> output = output_view;
    JsonScanResult served;
    const u32 owner = source_owner();
    if (owner && input.bytes >= kServedMinimumBytes && owner == current_thread_id() &&
        serve_from_source(input, output, &served))
        return served;
    return scan_chunks(input.data, input.bytes, output.data, output.count);
}

} // namespace maicord
