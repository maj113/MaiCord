#include "maicord/core/byte_range.hpp"

namespace maicord {

bool byte_ranges_overlap(const void* first, usize first_bytes, const void* second, usize second_bytes) noexcept {
    if (!first_bytes || !second_bytes)
        return false;
    const usize a = reinterpret_cast<usize>(first), b = reinterpret_cast<usize>(second);
    return a <= b ? b - a < first_bytes : a - b < second_bytes;
}

} // namespace maicord
