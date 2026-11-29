#pragma once

#include "maicord/core/base.hpp"
#include "maicord/core/memory.hpp"

namespace maicord {

// First position in [first, end) whose element does not order before the key;
// before(position) reports whether the element there orders before it. The
// elements must be sorted by the same order.
template <typename Before>
constexpr u32 sorted_lower_bound(u32 end, Before before, u32 first = 0) noexcept {
    while (first < end) {
        const u32 middle = first + (end - first) / 2;
        if (before(middle))
            first = middle + 1;
        else
            end = middle;
    }
    return first;
}

// Opens a gap at `at` of a sorted order array of `count` elements (room for one more) by moving
// [at, count) one place up: one move instead of an element loop.
template <typename T> inline void sorted_insert_gap(T* elements, u32 count, u32 at) noexcept {
    if (count > at)
        copy_bytes(elements + at + 1, elements + at, (count - at) * static_cast<u32>(sizeof(T)));
}

// Closes the gap at `at` of an array of `count` elements by moving (at, count) one place down: one move
// instead of an element loop.
template <typename T> inline void sorted_erase_gap(T* elements, u32 count, u32 at) noexcept {
    copy_bytes(elements + at, elements + at + 1, (count - at - 1) * static_cast<u32>(sizeof(T)));
}
} // namespace maicord
