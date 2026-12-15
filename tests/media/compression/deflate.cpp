// The inflater of src/media/compression/deflate.cpp: exact match expansion across fragmented input on fixed streams,
// then differential tests against a frozen copy of the original bit-serial canonical-code decoder on random valid,
// mutated, truncated and capacity-bound zlib streams.
#include "maicord/media/compression/deflate.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/sys/crt.hpp"
#include "../../fixtures/deflate_matches.hpp"

// The oracle of the differential tests, used for nothing else.
namespace maicord::deflate_reference {
namespace {

constexpr u32 kDeflateCodeSymbolCapacity = 19;

struct DeflatePrefixTable {
    u16 counts[16];
    u16 first_codes[16];
    u16 first_symbols[16];
    u8 maximum_bits;
    bool empty;
};

struct DeflateWorkspace {
    DeflatePrefixTable literal_table;
    DeflatePrefixTable distance_table;
    DeflatePrefixTable code_table;
    u16 literal_symbols[kDeflateLiteralSymbolCapacity];
    u16 distance_symbols[kDeflateDistanceSymbolCapacity];
    u16 code_symbols[kDeflateCodeSymbolCapacity];
    u8 lengths[kDeflateDynamicLengthCapacity];
};

struct BitReader {
    const DeflateInputSpan* spans;
    u32 span_count;
    u32 span_index;
    u32 span_offset;
    u32 input_bytes;
    u32 consumed_bytes;
    u32 bit_buffer;
    u8 bit_count;
};

struct InflateState {
    BitReader reader;
    Slice<u8> output;
    DeflateWorkspace* workspace;
    u32 output_bytes;
    u32 window_size;
    ZlibInflateError error;
};

inline constexpr u16 kLengthBases[29] = {
    3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23,  27,
    31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258,
};
inline constexpr u8 kLengthExtraBits[29] = {
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0,
};
inline constexpr u16 kDistanceBases[30] = {
    1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,
    193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577,
};
inline constexpr u8 kDistanceExtraBits[30] = {
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13,
};
inline constexpr u8 kCodeLengthOrder[19] = {
    16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15,
};

struct FixedDeflateTables {
    DeflatePrefixTable literal_table;
    DeflatePrefixTable distance_table;
    u16 literal_symbols[kDeflateLiteralSymbolCapacity];
    u16 distance_symbols[kDeflateDistanceSymbolCapacity];
};

constexpr void assign_canonical_symbols(const u8* lengths, u32 symbol_count, DeflatePrefixTable* table,
                                        u16* symbols) noexcept {
    u32 code = 0;
    u32 first_symbol = 0;
    for (u32 bits = 1; bits <= 15; ++bits) {
        code = (code + table->counts[bits - 1]) << 1;
        table->first_codes[bits] = static_cast<u16>(code);
        table->first_symbols[bits] = static_cast<u16>(first_symbol);
        first_symbol += table->counts[bits];
    }
    u16 offsets[16]{};
    for (u32 bits = 1; bits <= 15; ++bits) offsets[bits] = table->first_symbols[bits];
    for (u32 symbol = 0; symbol < symbol_count; ++symbol) {
        const u8 length = lengths[symbol];
        if (length != 0) symbols[offsets[length]++] = static_cast<u16>(symbol);
    }
}

consteval void make_constant_table(const u8* lengths, u32 symbol_count, DeflatePrefixTable* table,
                                   u16* symbols) noexcept {
    for (u32 symbol = 0; symbol < symbol_count; ++symbol) {
        const u8 length = lengths[symbol];
        if (length != 0) {
            ++table->counts[length];
            if (length > table->maximum_bits) table->maximum_bits = length;
        }
    }
    assign_canonical_symbols(lengths, symbol_count, table, symbols);
}

consteval FixedDeflateTables make_fixed_tables() noexcept {
    FixedDeflateTables tables{};
    u8 literal_lengths[kDeflateLiteralSymbolCapacity]{};
    for (u32 symbol = 0; symbol < kDeflateLiteralSymbolCapacity; ++symbol)
        literal_lengths[symbol] = symbol <= 143 ? 8 : symbol <= 255 ? 9 : symbol <= 279 ? 7 : 8;
    make_constant_table(literal_lengths, kDeflateLiteralSymbolCapacity, &tables.literal_table,
                        tables.literal_symbols);
    u8 distance_lengths[kDeflateDistanceSymbolCapacity]{};
    for (u32 symbol = 0; symbol < kDeflateDistanceSymbolCapacity; ++symbol) distance_lengths[symbol] = 5;
    make_constant_table(distance_lengths, kDeflateDistanceSymbolCapacity, &tables.distance_table,
                        tables.distance_symbols);
    return tables;
}

inline constexpr FixedDeflateTables kFixedTables = make_fixed_tables();

ZlibInflateResult failure(const InflateState& state, ZlibInflateError error) noexcept {
    return ZlibInflateResult{state.reader.input_bytes, state.output_bytes, error};
}

bool reader_initialize(BitReader* reader, ConstSlice<DeflateInputSpan> spans) noexcept {
    if (!reader || !spans.data || spans.count == 0) return false;
    *reader = BitReader{};
    reader->spans = spans.data;
    reader->span_count = spans.count;
    u64 total = 0;
    for (u32 index = 0; index < spans.count; ++index) {
        if (!spans[index].data && spans[index].bytes != 0) return false;
        total += spans[index].bytes;
        if (total > ~0u) return false;
    }
    reader->input_bytes = static_cast<u32>(total);
    return true;
}

bool read_raw_byte(BitReader* reader, u8* value) noexcept {
    if (!reader || !value) return false;
    while (reader->span_index < reader->span_count &&
           reader->span_offset >= reader->spans[reader->span_index].bytes) {
        ++reader->span_index;
        reader->span_offset = 0;
    }
    if (reader->span_index >= reader->span_count) return false;
    *value = reader->spans[reader->span_index].data[reader->span_offset++];
    ++reader->consumed_bytes;
    return true;
}

bool read_byte(BitReader* reader, u8* value) noexcept {
    return reader && reader->bit_count == 0 && read_raw_byte(reader, value);
}

bool fill_bits(BitReader* reader, u32 count) noexcept {
    while (reader->bit_count < count) {
        u8 byte = 0;
        if (!read_raw_byte(reader, &byte)) return false;
        reader->bit_buffer |= static_cast<u32>(byte) << reader->bit_count;
        reader->bit_count = static_cast<u8>(reader->bit_count + 8);
    }
    return true;
}

bool read_bits(BitReader* reader, u32 count, u32* value) noexcept {
    if (!reader || !value || count > 16 || !fill_bits(reader, count)) return false;
    const u32 mask = count == 0 ? 0 : (1u << count) - 1u;
    *value = reader->bit_buffer & mask;
    reader->bit_buffer >>= count;
    reader->bit_count = static_cast<u8>(reader->bit_count - count);
    return true;
}

void align_reader(BitReader* reader) noexcept {
    if (reader) {
        reader->bit_buffer = 0;
        reader->bit_count = 0;
    }
}

bool build_table(const u8* lengths, u32 symbol_count, DeflatePrefixTable* table, u16* symbols,
                 bool allow_empty, bool allow_single) noexcept {
    if (!lengths || !table || !symbols || symbol_count == 0) return false;
    *table = DeflatePrefixTable{};
    u32 used = 0;
    for (u32 symbol = 0; symbol < symbol_count; ++symbol) {
        const u8 length = lengths[symbol];
        if (length > 15) return false;
        if (length != 0) {
            ++table->counts[length];
            table->maximum_bits = maximum(table->maximum_bits, length);
            ++used;
        }
    }
    if (used == 0) {
        table->empty = true;
        return allow_empty;
    }

    i32 remaining = 1;
    for (u32 bits = 1; bits <= 15; ++bits) {
        remaining = (remaining << 1) - table->counts[bits];
        if (remaining < 0) return false;
    }
    if (remaining != 0 && !(allow_single && used == 1 && table->maximum_bits == 1)) return false;

    assign_canonical_symbols(lengths, symbol_count, table, symbols);
    return true;
}

bool decode_symbol(InflateState* state, const DeflatePrefixTable& table, const u16* symbols,
                   u32* symbol) noexcept {
    if (!state || !symbols || !symbol || table.empty) return false;
    u32 code = 0;
    for (u32 bits = 1; bits <= table.maximum_bits; ++bits) {
        u32 bit = 0;
        if (!read_bits(&state->reader, 1, &bit)) {
            state->error = ZlibInflateError::truncated;
            return false;
        }
        code = (code << 1) | bit;
        const u32 first = table.first_codes[bits];
        const u32 count = table.counts[bits];
        if (code >= first && code - first < count) {
            *symbol = symbols[table.first_symbols[bits] + code - first];
            return true;
        }
    }
    state->error = ZlibInflateError::invalid_huffman;
    return false;
}

bool ensure_output(InflateState* state, u32 bytes) noexcept {
    if (bytes <= state->output.count - state->output_bytes) return true;
    state->error = ZlibInflateError::output_capacity;
    return false;
}
bool emit_byte(InflateState* state, u8 value) noexcept {
    if (!ensure_output(state, 1)) return false;
    state->output[state->output_bytes++] = value;
    return true;
}

bool build_dynamic_tables(InflateState* state) noexcept {
    u32 hlit_bits = 0;
    u32 hdist_bits = 0;
    u32 hclen_bits = 0;
    if (!read_bits(&state->reader, 5, &hlit_bits) || !read_bits(&state->reader, 5, &hdist_bits) ||
        !read_bits(&state->reader, 4, &hclen_bits)) {
        state->error = ZlibInflateError::truncated;
        return false;
    }
    const u32 literal_count = hlit_bits + 257;
    const u32 distance_count = hdist_bits + 1;
    const u32 code_count = hclen_bits + 4;
    if (literal_count > 286 || distance_count > 32 || code_count > 19) {
        state->error = ZlibInflateError::invalid_block;
        return false;
    }

    for (u32 index = 0; index < 19; ++index) state->workspace->lengths[index] = 0;
    for (u32 index = 0; index < code_count; ++index) {
        u32 length = 0;
        if (!read_bits(&state->reader, 3, &length)) {
            state->error = ZlibInflateError::truncated;
            return false;
        }
        state->workspace->lengths[kCodeLengthOrder[index]] = static_cast<u8>(length);
    }
    if (!build_table(state->workspace->lengths, 19, &state->workspace->code_table,
                     state->workspace->code_symbols, false, false)) {
        state->error = ZlibInflateError::invalid_huffman;
        return false;
    }

    const u32 total = literal_count + distance_count;
    u32 cursor = 0;
    while (cursor < total) {
        u32 symbol = 0;
        if (!decode_symbol(state, state->workspace->code_table, state->workspace->code_symbols, &symbol))
            return false;
        if (symbol <= 15) {
            state->workspace->lengths[cursor++] = static_cast<u8>(symbol);
            continue;
        }
        u32 extra = 0;
        u32 repeat = 0;
        u8 value = 0;
        if (symbol == 16) {
            if (cursor == 0 || !read_bits(&state->reader, 2, &extra)) {
                state->error =
                    cursor == 0 ? ZlibInflateError::invalid_huffman : ZlibInflateError::truncated;
                return false;
            }
            repeat = extra + 3;
            value = state->workspace->lengths[cursor - 1];
        } else if (symbol == 17) {
            if (!read_bits(&state->reader, 3, &extra)) {
                state->error = ZlibInflateError::truncated;
                return false;
            }
            repeat = extra + 3;
        } else if (symbol == 18) {
            if (!read_bits(&state->reader, 7, &extra)) {
                state->error = ZlibInflateError::truncated;
                return false;
            }
            repeat = extra + 11;
        } else {
            state->error = ZlibInflateError::invalid_symbol;
            return false;
        }
        if (repeat > total - cursor) {
            state->error = ZlibInflateError::invalid_huffman;
            return false;
        }
        for (u32 index = 0; index < repeat; ++index) state->workspace->lengths[cursor++] = value;
    }
    if (state->workspace->lengths[256] == 0 ||
        !build_table(state->workspace->lengths, literal_count, &state->workspace->literal_table,
                     state->workspace->literal_symbols, false, true) ||
        !build_table(state->workspace->lengths + literal_count, distance_count,
                     &state->workspace->distance_table, state->workspace->distance_symbols, true, true)) {
        state->error = ZlibInflateError::invalid_huffman;
        return false;
    }
    return true;
}

bool decode_compressed_block(InflateState* state, const DeflatePrefixTable& literal_table,
                             const u16* literal_symbols, const DeflatePrefixTable& distance_table,
                             const u16* distance_symbols) noexcept {
    for (;;) {
        u32 symbol = 0;
        if (!decode_symbol(state, literal_table, literal_symbols, &symbol)) return false;
        if (symbol < 256) {
            if (!emit_byte(state, static_cast<u8>(symbol))) return false;
            continue;
        }
        if (symbol == 256) return true;
        if (symbol > 285) {
            state->error = ZlibInflateError::invalid_symbol;
            return false;
        }
        const u32 length_index = symbol - 257;
        u32 extra = 0;
        if (!read_bits(&state->reader, kLengthExtraBits[length_index], &extra)) {
            state->error = ZlibInflateError::truncated;
            return false;
        }
        const u32 length = kLengthBases[length_index] + extra;

        u32 distance_symbol = 0;
        if (!decode_symbol(state, distance_table, distance_symbols, &distance_symbol)) {
            if (state->error == ZlibInflateError::none) state->error = ZlibInflateError::invalid_distance;
            return false;
        }
        if (distance_symbol >= 30) {
            state->error = ZlibInflateError::invalid_distance;
            return false;
        }
        if (!read_bits(&state->reader, kDistanceExtraBits[distance_symbol], &extra)) {
            state->error = ZlibInflateError::truncated;
            return false;
        }
        const u32 distance = kDistanceBases[distance_symbol] + extra;
        const bool unavailable_distance = distance > state->output_bytes;
        if (distance == 0 || unavailable_distance || distance > state->window_size) {
            state->error = unavailable_distance || distance > state->window_size
                               ? ZlibInflateError::invalid_distance
                               : ZlibInflateError::output_capacity;
            return false;
        }
        if (!ensure_output(state, length)) return false;
        u8* destination = state->output.data + state->output_bytes;
        if (distance == 1) {
            memset(destination, destination[-1], length);
        } else {
            // Seed from initialized history, then double the initialized
            // prefix. Each copy is non-overlapping. A single memmove of an
            // overlapping LZ match would read bytes not produced yet.
            u32 copied = minimum(distance, length);
            copy_bytes(destination, destination - distance, copied);
            while (copied < length) {
                const u32 count = minimum(copied, length - copied);
                copy_bytes(destination + copied, destination, count);
                copied += count;
            }
        }
        state->output_bytes += length;
    }
}

bool decode_stored_block(InflateState* state) noexcept {
    align_reader(&state->reader);
    u8 len_low = 0;
    u8 len_high = 0;
    u8 nlen_low = 0;
    u8 nlen_high = 0;
    if (!read_byte(&state->reader, &len_low) || !read_byte(&state->reader, &len_high) ||
        !read_byte(&state->reader, &nlen_low) || !read_byte(&state->reader, &nlen_high)) {
        state->error = ZlibInflateError::truncated;
        return false;
    }
    const u16 length = static_cast<u16>(len_low | len_high << 8);
    const u16 inverse = static_cast<u16>(nlen_low | nlen_high << 8);
    if (static_cast<u16>(length ^ 0xFFFFu) != inverse) {
        state->error = ZlibInflateError::invalid_block;
        return false;
    }
    if (!ensure_output(state, length)) return false;
    for (u32 index = 0; index < length; ++index) {
        u8 value = 0;
        if (!read_byte(&state->reader, &value)) {
            state->error = ZlibInflateError::truncated;
            return false;
        }
        state->output[state->output_bytes++] = value;
    }
    return true;
}

u32 adler32(ConstSlice<u8> bytes) noexcept {
    u64 first = 1;
    u64 second = 0;
    u32 cursor = 0;
    while (cursor < bytes.count) {
        const u32 batch = minimum<u32>(5'552, bytes.count - cursor);
        for (u32 index = 0; index < batch; ++index) {
            first += bytes[cursor++];
            second += first;
        }
        first %= 65'521;
        second %= 65'521;
    }
    return static_cast<u32>((second << 16) | first);
}

bool decode_final_blocks(InflateState* state) noexcept {
    bool final_block = false;
    while (!final_block) {
        u32 final = 0, type = 0;
        if (!read_bits(&state->reader, 1, &final) || !read_bits(&state->reader, 2, &type)) {
            state->error = ZlibInflateError::truncated;
            return false;
        }
        final_block = final != 0;
        bool decoded = false;
        switch (type) {
        case 0:
            decoded = decode_stored_block(state);
            break;
        case 1:
            decoded = decode_compressed_block(
                state, kFixedTables.literal_table, kFixedTables.literal_symbols,
                kFixedTables.distance_table, kFixedTables.distance_symbols);
            break;
        case 2:
            if (build_dynamic_tables(state))
                decoded = decode_compressed_block(
                    state, state->workspace->literal_table, state->workspace->literal_symbols,
                    state->workspace->distance_table, state->workspace->distance_symbols);
            break;
        default:
            state->error = ZlibInflateError::invalid_block;
            break;
        }
        if (!decoded) {
            if (state->error == ZlibInflateError::none) state->error = ZlibInflateError::invalid_block;
            return false;
        }
    }
    align_reader(&state->reader);
    return true;
}

ZlibInflateResult zlib_inflate_impl(ConstSlice<DeflateInputSpan> input, Slice<u8> output,
                               u32 expected_output_bytes, DeflateWorkspace* workspace) noexcept {
    InflateState state{};
    state.output = output;
    state.workspace = workspace;
    if (!workspace || (!output.data && output.count != 0) || !reader_initialize(&state.reader, input))
        return failure(state, ZlibInflateError::invalid_input);
    if (expected_output_bytes != ~0u && expected_output_bytes > output.count)
        return failure(state, ZlibInflateError::output_capacity);
    *workspace = DeflateWorkspace{};

    u8 cmf = 0;
    u8 flags = 0;
    if (!read_byte(&state.reader, &cmf) || !read_byte(&state.reader, &flags))
        return failure(state, ZlibInflateError::truncated);
    if ((cmf & 0x0Fu) != 8 || (cmf >> 4) > 7) return failure(state, ZlibInflateError::unsupported_method);
    if ((static_cast<u32>(cmf) * 256u + flags) % 31u != 0)
        return failure(state, ZlibInflateError::invalid_header);
    if ((flags & 0x20u) != 0) return failure(state, ZlibInflateError::unsupported_dictionary);
    state.window_size = 1u << ((cmf >> 4) + 8u);

    if (!decode_final_blocks(&state)) return failure(state, state.error);

    align_reader(&state.reader);
    u8 checksum_bytes[4]{};
    for (u32 index = 0; index < 4; ++index) {
        if (!read_byte(&state.reader, &checksum_bytes[index]))
            return failure(state, ZlibInflateError::truncated);
    }
    if (state.reader.consumed_bytes != state.reader.input_bytes)
        return failure(state, ZlibInflateError::trailing_data);
    if (expected_output_bytes != ~0u && state.output_bytes != expected_output_bytes)
        return failure(state, ZlibInflateError::output_size);
    const u32 expected_checksum = static_cast<u32>(checksum_bytes[0]) << 24 |
                                  static_cast<u32>(checksum_bytes[1]) << 16 |
                                  static_cast<u32>(checksum_bytes[2]) << 8 | checksum_bytes[3];
    if (adler32(ConstSlice<u8>{output.data, state.output_bytes}) != expected_checksum)
        return failure(state, ZlibInflateError::checksum);
    return failure(state, ZlibInflateError::none);
}

DeflateWorkspace g_workspace;

} // namespace

ZlibInflateResult zlib_inflate(ConstSlice<DeflateInputSpan> input, Slice<u8> output,
                               u32 expected_output_bytes) noexcept {
    return zlib_inflate_impl(input, output, expected_output_bytes, &g_workspace);
}

} // namespace maicord::deflate_reference

namespace maicord {
namespace {

constexpr u32 kMaximumRaw = 140 * 1024;
constexpr u32 kMaximumEncoded = 200 * 1024;
u8 g_raw[kMaximumRaw];
u8 g_encoded[kMaximumEncoded];
u8 g_mutated[kMaximumEncoded];
u8 g_actual[kMaximumRaw + 512];
u8 g_reference[kMaximumRaw + 512];
DeflateWorkspace g_workspace;

constexpr u16 kLengthBase[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23,  27,
                                 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
constexpr u8 kLengthExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
constexpr u16 kDistanceBase[30] = {1,    2,    3,    4,    5,    7,     9,     13,    17,  25,
                                   33,   49,   65,   97,   129,  193,   257,   385,   513, 769,
                                   1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
constexpr u8 kDistanceExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6,
                                   6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
constexpr u8 kPrecodeOrder[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};

struct Random {
    u64 state;
    u32 next() noexcept {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return static_cast<u32>(state >> 16);
    }
    u32 below(u32 limit) noexcept { return limit ? next() % limit : 0; }
    bool chance(u32 percent) noexcept { return below(100) < percent; }
};

struct BitWriter {
    u8* data;
    u32 capacity;
    u32 bytes;
    u64 buffer;
    u32 count;
    bool overflow;
    void put(u32 value, u32 bits) noexcept {
        buffer |= static_cast<u64>(value) << count;
        count += bits;
        while (count >= 8) {
            if (bytes < capacity) data[bytes++] = static_cast<u8>(buffer);
            else overflow = true;
            buffer >>= 8;
            count -= 8;
        }
    }
    void code(u32 value, u32 length) noexcept {
        u32 reversed = 0;
        for (u32 bit = 0; bit < length; ++bit) reversed |= ((value >> bit) & 1u) << (length - 1 - bit);
        put(reversed, length);
    }
    void align() noexcept {
        if (count) put(0, 8 - count);
    }
};

void canonical_codes(const u8* lengths, u32 count, u16* codes) noexcept {
    u16 per_length[16]{}, next[16]{};
    for (u32 i = 0; i < count; ++i) ++per_length[lengths[i]];
    per_length[0] = 0;
    u32 code = 0;
    for (u32 bits = 1; bits < 16; ++bits) {
        code = (code + per_length[bits - 1]) << 1;
        next[bits] = static_cast<u16>(code);
    }
    for (u32 i = 0; i < count; ++i) codes[i] = lengths[i] ? next[lengths[i]]++ : 0;
}

// Random complete prefix code: split leaves until `leaves` exist. Biased
// splitting of the newest leaf produces deep codes that need subtables.
void random_code(Random& random, const bool* used, u32 symbols, u32 maximum_length, u8* lengths) noexcept {
    u32 required = 0;
    for (u32 i = 0; i < symbols; ++i) required += used[i];
    const u32 lower = maximum<u32>(required, 2);
    const u32 leaves = lower + random.below(symbols - lower + 1);
    u8 depth[288]{};
    u32 count = 1;
    depth[0] = 0;
    const bool deep = random.chance(40);
    while (count < leaves) {
        u32 pick = deep && random.chance(70) ? count - 1 : random.below(count);
        if (depth[pick] >= maximum_length) {
            pick = ~0u;
            for (u32 i = 0; i < count && pick == ~0u; ++i)
                if (depth[i] < maximum_length) pick = i;
            if (pick == ~0u) break;
        }
        ++depth[pick];
        depth[count++] = depth[pick];
    }
    // Assign leaves to all used symbols first, then to random unused ones.
    u16 order[288];
    u32 order_count = 0;
    for (u32 i = 0; i < symbols; ++i)
        if (used[i]) order[order_count++] = static_cast<u16>(i);
    u32 unused_start = order_count;
    for (u32 i = 0; i < symbols; ++i)
        if (!used[i]) order[order_count++] = static_cast<u16>(i);
    for (u32 i = order_count; i > unused_start + 1; --i) {
        const u32 j = unused_start + random.below(i - unused_start);
        const u16 t = order[i - 1];
        order[i - 1] = order[j];
        order[j] = t;
    }
    for (u32 i = 0; i < symbols; ++i) lengths[i] = 0;
    for (u32 i = 0; i < count; ++i) lengths[order[i]] = depth[i];
}

struct Token {
    u16 length; // 0 = literal
    u16 distance;
    u8 literal;
    bool long_258; // encode 258 as symbol 284 + 31
};

struct Encoder {
    Random* random;
    BitWriter writer;
    u8* raw;
    u32 raw_bytes;
    u32 raw_capacity;
    u32 window;
    bool corrupt;
    Token tokens[4096];
};

u32 length_symbol(u32 length) noexcept {
    u32 index = 28;
    while (kLengthBase[index] > length) --index;
    return index;
}
u32 distance_symbol(u32 distance) noexcept {
    u32 index = 29;
    while (kDistanceBase[index] > distance) --index;
    return index;
}

u32 make_tokens(Encoder& encoder, u32 limit, bool literals_only = false) noexcept {
    Random& random = *encoder.random;
    const u32 alphabet = random.chance(50) ? 4 : 256;
    u32 count = 0;
    while (count < limit && encoder.raw_bytes + 258 < encoder.raw_capacity) {
        Token token{};
        const u32 history = minimum(encoder.raw_bytes, encoder.window);
        if (history != 0 && !literals_only && random.chance(45)) {
            const u32 pick = random.below(8);
            token.distance = static_cast<u16>(pick == 0 ? history
                                              : pick < 4 ? 1 + random.below(minimum<u32>(history, 16))
                                                         : 1 + random.below(history));
            const u32 shape = random.below(6);
            token.length = static_cast<u16>(shape == 0 ? 258 : shape == 1 ? 3 + random.below(14)
                                                                         : 3 + random.below(256));
            token.long_258 = token.length == 258 && random.chance(20);
            for (u32 i = 0; i < token.length; ++i, ++encoder.raw_bytes)
                encoder.raw[encoder.raw_bytes] = encoder.raw[encoder.raw_bytes - token.distance];
        } else {
            token.literal = static_cast<u8>(alphabet == 4 ? 'a' + random.below(4) : random.below(256));
            encoder.raw[encoder.raw_bytes++] = token.literal;
        }
        encoder.tokens[count++] = token;
    }
    return count;
}

// Deliberate stream damage at one token position.
enum Corruption : u32 {
    kIntact,
    kBadLitlenSymbol, // fixed code 286/287
    kBadDistanceSymbol, // fixed distance code 30/31
    kFarDistance, // fixed code, distance beyond history or window
    kSingleDistanceMiss, // unused codeword of a one-codeword distance code
    kEmptyDistanceLength, // length symbol with an empty distance code
    kSingleLitlenMiss, // unused codeword of a one-codeword literal/length code
};

void write_tokens(Encoder& encoder, u32 count, const u8* litlen, const u16* litlen_codes, const u8* distance,
                  const u16* distance_codes, u32 corruption = kIntact, u32 corrupt_index = 0) noexcept {
    BitWriter& w = encoder.writer;
    for (u32 i = 0; i <= count; ++i) {
        if (corruption != kIntact && i == corrupt_index) {
            if (corruption == kBadLitlenSymbol) {
                w.code(litlen_codes[286 + encoder.random->below(2)], 8);
            } else if (corruption == kSingleLitlenMiss) {
                w.put(1, 1);
            } else {
                w.code(litlen_codes[257], litlen[257]);
                if (corruption == kBadDistanceSymbol) {
                    w.code(distance_codes[30 + encoder.random->below(2)], 5);
                } else if (corruption == kFarDistance) {
                    w.code(distance_codes[29], 5);
                    w.put(32768 - kDistanceBase[29], 13);
                } else if (corruption == kSingleDistanceMiss) {
                    w.put(1, 1);
                }
            }
        }
        if (i == count) break;
        const Token& token = encoder.tokens[i];
        if (!token.length) {
            w.code(litlen_codes[token.literal], litlen[token.literal]);
            continue;
        }
        const u32 ls = token.long_258 ? 27 : length_symbol(token.length);
        w.code(litlen_codes[257 + ls], litlen[257 + ls]);
        w.put(token.length - kLengthBase[ls], kLengthExtra[ls]);
        const u32 ds = distance_symbol(token.distance);
        w.code(distance_codes[ds], distance[ds]);
        w.put(token.distance - kDistanceBase[ds], kDistanceExtra[ds]);
    }
    w.code(litlen_codes[256], litlen[256]);
}

void stored_block(Encoder& encoder, bool final, u32 length) noexcept {
    length = minimum(length, encoder.raw_capacity - encoder.raw_bytes);
    BitWriter& w = encoder.writer;
    w.put(final ? 1 : 0, 1);
    w.put(0, 2);
    w.align();
    w.put(length & 0xFFFF, 16);
    w.put(~length & 0xFFFF, 16);
    for (u32 i = 0; i < length; ++i) {
        const u8 value = static_cast<u8>(encoder.random->below(256));
        encoder.raw[encoder.raw_bytes++] = value;
        w.put(value, 8);
    }
}

void fixed_block(Encoder& encoder, bool final, u32 limit) noexcept {
    u8 lengths[320];
    for (u32 s = 0; s < 288; ++s) lengths[s] = s <= 143 ? 8 : s <= 255 ? 9 : s <= 279 ? 7 : 8;
    for (u32 s = 0; s < 32; ++s) lengths[288 + s] = 5;
    u16 codes[320];
    canonical_codes(lengths, 288, codes);
    canonical_codes(lengths + 288, 32, codes + 288);
    encoder.writer.put(final ? 1 : 0, 1);
    encoder.writer.put(1, 2);
    const u32 count = make_tokens(encoder, limit);
    const u32 corruption = encoder.corrupt && encoder.random->chance(35) ? 1 + encoder.random->below(3) : kIntact;
    write_tokens(encoder, count, lengths, codes, lengths + 288, codes + 288, corruption,
                 encoder.random->below(count + 1));
}

void dynamic_block(Encoder& encoder, bool final, u32 limit) noexcept {
    Random& random = *encoder.random;
    const u32 corruption = encoder.corrupt && random.chance(35) ? kSingleDistanceMiss + random.below(3) : kIntact;
    const u32 count = make_tokens(encoder, corruption == kSingleLitlenMiss ? 0 : limit, corruption != kIntact);
    bool litlen_used[286]{}, distance_used[30]{};
    litlen_used[256] = true;
    if (corruption == kSingleDistanceMiss || corruption == kEmptyDistanceLength) litlen_used[257] = true;
    if (corruption == kSingleDistanceMiss) distance_used[0] = true;
    for (u32 i = 0; i < count; ++i) {
        const Token& token = encoder.tokens[i];
        if (!token.length) {
            litlen_used[token.literal] = true;
            continue;
        }
        litlen_used[257 + (token.long_258 ? 27 : length_symbol(token.length))] = true;
        distance_used[distance_symbol(token.distance)] = true;
    }
    u8 lengths[320]{};
    u32 distance_symbols_used = 0;
    for (bool used : distance_used) distance_symbols_used += used;
    if (corruption == kSingleLitlenMiss || (count == 0 && random.chance(30))) {
        lengths[256] = 1; // single-codeword literal/length code
    } else {
        random_code(random, litlen_used, 286, 15, lengths);
    }
    u32 hlit = 257;
    for (u32 s = 0; s < 286; ++s)
        if (lengths[s]) hlit = maximum(hlit, s + 1);
    u8 distance_lengths[30]{};
    if (corruption == kEmptyDistanceLength || (distance_symbols_used == 0 && random.chance(50))) {
        // Empty distance code.
    } else if (corruption == kSingleDistanceMiss || (distance_symbols_used == 1 && random.chance(50))) {
        for (u32 s = 0; s < 30; ++s)
            if (distance_used[s]) distance_lengths[s] = 1;
    } else {
        random_code(random, distance_used, 30, 15, distance_lengths);
    }
    u32 hdist = 1;
    for (u32 s = 0; s < 30; ++s)
        if (distance_lengths[s]) hdist = maximum(hdist, s + 1);
    for (u32 s = 0; s < hdist; ++s) lengths[hlit + s] = distance_lengths[s];

    // Code-length sequence with random use of run-length symbols.
    u8 symbols[320];
    u8 extras[320];
    u32 symbol_count = 0;
    const u32 total = hlit + hdist;
    const bool rle = random.chance(75);
    for (u32 i = 0; i < total;) {
        const u8 value = lengths[i];
        u32 run = 1;
        while (i + run < total && lengths[i + run] == value) ++run;
        if (rle && value == 0 && run >= 11) {
            const u32 take = minimum<u32>(run, 11 + random.below(128));
            symbols[symbol_count] = 18;
            extras[symbol_count++] = static_cast<u8>(minimum<u32>(take, 138) - 11);
            i += minimum<u32>(take, 138);
        } else if (rle && value == 0 && run >= 3) {
            const u32 take = minimum<u32>(run, 10);
            symbols[symbol_count] = 17;
            extras[symbol_count++] = static_cast<u8>(take - 3);
            i += take;
        } else if (rle && i > 0 && lengths[i - 1] == value && run >= 3) {
            const u32 take = minimum<u32>(run, 6);
            symbols[symbol_count] = 16;
            extras[symbol_count++] = static_cast<u8>(take - 3);
            i += take;
        } else {
            symbols[symbol_count] = value;
            extras[symbol_count++] = 0;
            ++i;
        }
    }
    bool precode_used[19]{};
    for (u32 i = 0; i < symbol_count; ++i) precode_used[symbols[i]] = true;
    u8 precode[19];
    random_code(random, precode_used, 19, 7, precode);
    u32 hclen = 4;
    for (u32 i = 0; i < 19; ++i)
        if (precode[kPrecodeOrder[i]]) hclen = maximum(hclen, i + 1);
    u16 precode_codes[19], codes[320];
    canonical_codes(precode, 19, precode_codes);
    canonical_codes(lengths, hlit, codes);
    canonical_codes(lengths + hlit, hdist, codes + hlit);

    BitWriter& w = encoder.writer;
    w.put(final ? 1 : 0, 1);
    w.put(2, 2);
    w.put(hlit - 257, 5);
    w.put(hdist - 1, 5);
    w.put(hclen - 4, 4);
    for (u32 i = 0; i < hclen; ++i) w.put(precode[kPrecodeOrder[i]], 3);
    for (u32 i = 0; i < symbol_count; ++i) {
        w.code(precode_codes[symbols[i]], precode[symbols[i]]);
        if (symbols[i] == 16) w.put(extras[i], 2);
        else if (symbols[i] == 17) w.put(extras[i], 3);
        else if (symbols[i] == 18) w.put(extras[i], 7);
    }
    write_tokens(encoder, count, lengths, codes, lengths + hlit, codes + hlit, corruption,
                 random.below(count + 1));
}

void random_block(Encoder& encoder, bool final) noexcept {
    Random& random = *encoder.random;
    const u32 kind = random.below(10);
    const u32 limit = random.chance(15) ? 4096 : random.below(400);
    if (kind == 0)
        stored_block(encoder, final, random.chance(20) ? 0 : random.below(random.chance(10) ? 65535 : 600));
    else if (kind < 4) fixed_block(encoder, final, limit);
    else dynamic_block(encoder, final, limit);
}

u32 adler(const u8* bytes, u32 count) noexcept {
    u32 a = 1, b = 0;
    for (u32 i = 0; i < count; ++i) {
        a = (a + bytes[i]) % 65521;
        b = (b + a) % 65521;
    }
    return b << 16 | a;
}

void zlib_header(BitWriter& w, u32 cinfo) noexcept {
    const u32 cmf = cinfo << 4 | 8;
    u32 flags = 0;
    while ((cmf * 256 + flags) % 31) ++flags;
    w.put(cmf, 8);
    w.put(flags, 8);
}

// Splits input into up to four spans, including empty ones.
u32 split(Random& random, const u8* data, u32 bytes, DeflateInputSpan* spans) noexcept {
    const u32 count = 1 + random.below(4);
    u32 offset = 0;
    for (u32 i = 0; i + 1 < count; ++i) {
        const u32 take = random.chance(30) ? 0 : random.below(bytes - offset + 1);
        spans[i] = {take ? data + offset : nullptr, take};
        offset += take;
    }
    spans[count - 1] = {data + offset, bytes - offset};
    return count;
}

bool same(const ZlibInflateResult& left, const ZlibInflateResult& right, const u8* left_bytes,
          const u8* right_bytes) noexcept {
    if (left.error != right.error) return false;
    if (!left.ok()) return true;
    return left.input_bytes == right.input_bytes && left.output_bytes == right.output_bytes &&
           bytes_equal(left_bytes, right_bytes, left.output_bytes);
}

void mutate(Random& random, const u8* source, u32 bytes, u8* target, u32* target_bytes) noexcept {
    copy_bytes(target, source, bytes);
    *target_bytes = bytes;
    const u32 mode = random.below(4);
    if (mode == 0 && bytes > 1) {
        *target_bytes = random.below(bytes);
    } else if (mode == 1 || mode == 2) {
        for (u32 flips = 1 + random.below(3); flips; --flips) {
            const u32 bit = random.below(bytes * 8);
            target[bit / 8] ^= static_cast<u8>(1u << (bit & 7));
        }
    } else if (bytes + 4 < kMaximumEncoded) {
        for (u32 i = 0, extra = 1 + random.below(4); i < extra; ++i)
            target[(*target_bytes)++] = static_cast<u8>(random.below(256));
    }
}

void zlib_cases(void (*check)(bool, const char*) noexcept) noexcept {
    Random random{0x9E3779B97F4A7C15ull};
    bool encoder_valid = true, identical = true;
    u32 seen = 0;
    for (u32 iteration = 0; iteration < 160; ++iteration) {
        Encoder encoder{};
        encoder.random = &random;
        encoder.corrupt = random.chance(25);
        encoder.raw = g_raw;
        encoder.raw_capacity = random.chance(10) ? kMaximumRaw : 24 * 1024;
        const u32 cinfo = random.chance(80) ? 7 : random.below(8);
        encoder.window = 1u << (cinfo + 8);
        encoder.writer = {g_encoded, kMaximumEncoded, 0, 0, 0, false};
        zlib_header(encoder.writer, cinfo);
        const u32 blocks = 1 + random.below(random.chance(20) ? 12 : 3);
        for (u32 block = 0; block < blocks; ++block) random_block(encoder, block + 1 == blocks);
        encoder.writer.align();
        const u32 checksum = adler(g_raw, encoder.raw_bytes);
        for (u32 shift = 24;; shift -= 8) {
            encoder.writer.put((checksum >> shift) & 0xFF, 8);
            if (!shift) break;
        }
        if (encoder.writer.overflow) continue;
        const u32 encoded_bytes = encoder.writer.bytes;
        for (u32 variant = 0; variant < 6; ++variant) {
            const u8* input = g_encoded;
            u32 input_bytes = encoded_bytes;
            if (variant >= 2) {
                mutate(random, g_encoded, encoded_bytes, g_mutated, &input_bytes);
                input = g_mutated;
            }
            u32 capacity = encoder.raw_bytes + random.below(64);
            u32 expected = random.chance(50) ? ~0u : encoder.raw_bytes;
            if (variant == 1 && encoder.raw_bytes) {
                const bool undersized = random.chance(50);
                capacity = undersized ? random.below(encoder.raw_bytes) : encoder.raw_bytes + 16;
                expected = undersized ? ~0u : encoder.raw_bytes - 1;
            }
            DeflateInputSpan spans[4];
            const u32 span_count = split(random, input, input_bytes, spans);
            const auto reference = deflate_reference::zlib_inflate({spans, span_count}, {g_reference, capacity},
                                                                   expected);
            const auto actual = zlib_inflate({spans, span_count}, {g_actual, capacity}, expected, &g_workspace);
            seen |= 1u << static_cast<u32>(reference.error);
            if (variant == 0 && !encoder.corrupt)
                encoder_valid = encoder_valid && reference.ok() && reference.output_bytes == encoder.raw_bytes &&
                                bytes_equal(g_reference, g_raw, encoder.raw_bytes);
            identical = identical && same(actual, reference, g_actual, g_reference);
        }
    }
    check(encoder_valid, "DEFLATE differential encoder emits streams the reference accepts");
    constexpr ZlibInflateError classes[] = {
        ZlibInflateError::none,           ZlibInflateError::truncated,        ZlibInflateError::invalid_block,
        ZlibInflateError::invalid_huffman, ZlibInflateError::invalid_symbol,  ZlibInflateError::invalid_distance,
        ZlibInflateError::output_capacity, ZlibInflateError::output_size,     ZlibInflateError::checksum,
        ZlibInflateError::trailing_data};
    u32 required = 0;
    for (ZlibInflateError error : classes) required |= 1u << static_cast<u32>(error);
    check((seen & required) == required, "DEFLATE differential cases reach every decoder error class");
    check(identical, "DEFLATE table decoder matches the reference on valid, mutated and bounded streams");
}

// Complete trees with every maximum depth, including both root-only and
// subtable decoding. Each populated length contributes a literal.
void depth_cases(void (*check)(bool, const char*) noexcept) noexcept {
    bool exact = true;
    for(u32 depth=1;depth<=15;++depth){
        u8 lengths[257]{};u16 codes[257]{};
        for(u32 symbol=0;symbol<depth;++symbol){lengths[symbol]=static_cast<u8>(symbol+1);g_raw[symbol]=static_cast<u8>(symbol);}
        lengths[256]=static_cast<u8>(depth);
        canonical_codes(lengths,257,codes);
        BitWriter w{g_encoded,kMaximumEncoded};
        zlib_header(w,7);w.put(1,1);w.put(2,2);
        w.put(0,5);w.put(0,5);w.put(15,4);
        for(u8 symbol:kPrecodeOrder)w.put(symbol<16?4:0,3);
        for(u8 length:lengths)w.code(length,4);
        w.code(1,4); // Single one-bit distance code, unused by these literals.
        for(u32 symbol=0;symbol<depth;++symbol)w.code(codes[symbol],lengths[symbol]);
        w.code(codes[256],lengths[256]);w.align();
        const u32 checksum=adler(g_raw,depth);
        for(u32 byte=0;byte<4;++byte)w.put((checksum>>(24-byte*8))&255,8);
        const DeflateInputSpan span{g_encoded,w.bytes};
        const auto reference=deflate_reference::zlib_inflate({&span,1},{g_reference,depth},depth);
        const auto actual=zlib_inflate({&span,1},{g_actual,depth},depth,&g_workspace);
        exact=exact&&!w.overflow&&actual.ok()&&bytes_equal(g_actual,g_raw,depth)&&same(actual,reference,g_actual,g_reference);
    }
    check(exact,"DEFLATE complete trees at every depth match the independent decoder");
}

// Every possible sole distance symbol, accepted one-bit codes, rejected
// longer incomplete codes, and the unused branch of the literal/length tree.
void single_code_cases(void (*check)(bool, const char*) noexcept) noexcept {
    bool exact = true;
    constexpr u8 lengths[]{1, 2, 15};
    for (u8 length : lengths) for (u32 symbol = 0; symbol < 32; ++symbol)
        for (u32 miss = 0; miss < 2; ++miss) {
            BitWriter w{g_encoded, kMaximumEncoded};
            zlib_header(w, 7);
            w.put(1, 1); w.put(2, 2); // Final dynamic block.
            w.put(0, 5); w.put(31, 5); w.put(15, 4);
            for (u8 value : kPrecodeOrder) w.put(value == 0 || value == length ? 1 : 0, 3);
            for (u32 i = 0; i < 257; ++i) w.put(i == 256 ? 1 : 0, 1);
            for (u32 i = 0; i < 32; ++i) w.put(i == symbol ? 1 : 0, 1);
            w.put(miss, length);
            w.align();
            w.put(0, 8); w.put(0, 8); w.put(0, 8); w.put(1, 8);
            const DeflateInputSpan span{g_encoded, w.bytes};
            const auto reference = deflate_reference::zlib_inflate({&span, 1}, {g_reference, 0}, 0);
            const auto actual = zlib_inflate({&span, 1}, {g_actual, 0}, 0, &g_workspace);
            const auto expected = length == 1 && !miss ? ZlibInflateError::none
                                                     : ZlibInflateError::invalid_huffman;
            exact = exact && actual.error == expected && same(actual, reference, g_actual, g_reference);
        }
    check(exact, "DEFLATE sole codewords and invalid branches match the independent decoder");
}

void differential_cases(void (*check)(bool, const char*) noexcept) noexcept {
    depth_cases(check);
    single_code_cases(check);
    zlib_cases(check);
}

u8 output[65538];
u8 expected(u32 pattern, u32 i) noexcept {
    return static_cast<u8>(pattern == 0   ? 65
                           : pattern == 1 ? 65 + i % 3
                           : pattern == 2 ? (i % 257) * 17
                                          : (i % 1021) * 31 + ((i % 1021) >> 3));
}
} // namespace

void test_deflate_matches(void (*check)(bool, const char*) noexcept) noexcept {
    DeflateWorkspace workspace{};
    for (const auto& fixture : kDeflateMatchFixtures) {
        const u32 first = fixture.bytes / 3, second = fixture.bytes / 2;
        const DeflateInputSpan spans[]{{fixture.data, first},
                                       {nullptr, 0},
                                       {fixture.data + first, second - first},
                                       {fixture.data + second, fixture.bytes - second}};
        output[0] = 0xA5;
        output[fixture.size + 1] = 0x5A;
        const auto result = zlib_inflate({spans, 4}, {output + 1, fixture.size}, fixture.size, &workspace);
        bool exact = result.ok() && result.output_bytes == fixture.size;
        for (u32 i = 0; exact && i < fixture.size; ++i)
            exact = output[i + 1] == expected(fixture.pattern, i);
        check(exact && output[0] == 0xA5 && output[fixture.size + 1] == 0x5A,
              "DEFLATE stored/fixed/dynamic match expansion is exact across fragmented input");
        const DeflateInputSpan truncated{fixture.data, fixture.bytes - 1};
        check(!zlib_inflate({&truncated, 1}, {output + 1, fixture.size}, fixture.size, &workspace).ok(),
              "DEFLATE truncated stream is rejected");
        if (fixture.size) {
            output[fixture.size] = 0x5A;
            check(
                !zlib_inflate({spans, 4}, {output + 1, fixture.size - 1}, fixture.size, &workspace).ok() &&
                    output[fixture.size] == 0x5A,
                "DEFLATE output capacity remains guarded");
        }
    }
    differential_cases(check);
}
} // namespace maicord
