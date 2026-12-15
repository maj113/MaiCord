#pragma once

#include "maicord/core/virtual_memory.hpp"

namespace maicord {

// Private zeroed pages, committed: one out-of-line call instead of VirtualAlloc's four arguments at every site. Null
// when the system refuses. Free with pages_release(pointer, bytes) (on Windows pages_release(pointer)).
__declspec(noinline) inline void* commit_pages(usize bytes) noexcept { return pages_allocate(bytes); }
// A T's worth of them by default, or `bytes` for a block of Ts; the T is only the pointer type.
template <typename T> __forceinline T* commit_pages(usize bytes = sizeof(T)) noexcept {
    return static_cast<T*>(commit_pages(bytes));
}

// Zeroed pages for the large scratch of one cold call. Unlike a static buffer
// it costs no image commit, keeps nothing resident between calls and gives
// each caller its own storage. `data` is null when the commit failed.
template <typename T> struct ScratchPages {
    T* data = static_cast<T*>(commit_pages(sizeof(T)));

    ScratchPages() noexcept = default;
    ScratchPages(const ScratchPages&) = delete;
    ScratchPages& operator=(const ScratchPages&) = delete;
    ~ScratchPages() {
        if (data) pages_release(data, sizeof(T));
    }
};

// Zeroed pages of a size known only at run time, released with the holder unless taken. allocate replaces what
// the holder had; it gives null for zero bytes, past 2 GiB or when the commit fails.
struct PageBlock {
    u8* data = nullptr;

    PageBlock() noexcept = default;
    PageBlock(const PageBlock&) = delete;
    PageBlock& operator=(const PageBlock&) = delete;
    ~PageBlock() { reset(); }
    u8* allocate(u64 bytes) noexcept {
        reset();
        if (bytes && bytes <= 0x7FFF'FFFFull)
            data = static_cast<u8*>(commit_pages(static_cast<usize>(bytes)));
        return data;
    }
    void reset() noexcept {
        if (data) pages_release(data);
        data = nullptr;
    }
    u8* take() noexcept {
        u8* taken = data;
        data = nullptr;
        return taken;
    }
};

} // namespace maicord
