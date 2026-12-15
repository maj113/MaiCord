#pragma once
#include "maicord/core/byte_order.hpp"
#include "maicord/core/hash.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/slice.hpp"

namespace maicord {
// Writes into a fixed buffer: put refuses a write past its end, and once one is refused every later put is refused
// too (ok stays false). finish appends the little-endian hash32 of everything written so far and returns the record's
// length (0 when it did not fit).
struct RecordWriter {
    Slice<u8> output;
    u32 used = 0;
    bool ok = true;
    bool put(const void* data, u32 bytes) noexcept {
        if (!ok || bytes > output.count - used) return ok = false;
        copy_bytes(output.data + used, data, bytes);
        used += bytes;
        return true;
    }
    bool put(Utf8View text) noexcept { return put(text.data, text.bytes); }
    template <typename T> bool scalar(const T& value) noexcept { return put(&value, sizeof(value)); }
    u32 finish() noexcept {
        u8 tail[4];
        byte_store_le32(tail, hash32_bytes(output.data, used));
        return put(tail, 4) ? used : 0;
    }
};
inline RecordWriter text_writer(Slice<char> output) noexcept {
    return {{reinterpret_cast<u8*>(output.data), output.count}};
}
// Reads what a RecordWriter wrote: get refuses a read past the input's end, and every later get after it too.
struct RecordReader {
    ConstSlice<u8> input;
    u32 used = 0;
    bool ok = true;
    bool get(void* data, u32 bytes) noexcept {
        if (!ok || bytes > input.count - used) return ok = false;
        copy_bytes(data, input.data + used, bytes);
        used += bytes;
        return true;
    }
    template <typename T> bool scalar(T& value) noexcept { return get(&value, sizeof(value)); }
};
} // namespace maicord
