#pragma once

#include "maicord/core/scratch_pages.hpp"

namespace maicord {

// Makes the page buffer *data (of *capacity bytes) hold at least `bytes`: a larger one, rounded up to 64 KiB, replaces
// it. The old contents are not copied. False, with the buffer kept, when no memory is left.
inline bool page_buffer_reserve(u8** data, u32* capacity, u32 bytes) noexcept {
    if (*capacity >= bytes) return true;
    const u32 grown = align_up(bytes, 0x10000u);
    auto* pages = commit_pages<u8>(grown);
    if (!pages) return false;
    if (*data) pages_release(*data, *capacity);
    *data = pages;
    *capacity = grown;
    return true;
}

} // namespace maicord
