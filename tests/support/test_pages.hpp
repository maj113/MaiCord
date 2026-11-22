#pragma once

#include "maicord/core/memory.hpp"
#include "maicord/core/virtual_memory.hpp"
#include "test_output.hpp"

namespace maicord {

// A local object (or array) of a test too large for its stack (test_output.hpp: 256 KB for the whole test): zeroed
// pages that hold the object, value-initialized from the arguments, released when the holder leaves its scope. A test
// whose pages cannot be committed fails at once.
template <typename T>
struct TestPages {
    T* object;

    template <typename... Arguments>
    explicit TestPages(Arguments&&... arguments) noexcept {
        void* pages = pages_allocate(sizeof(T));
        if (!pages) {
            test_write_line("FAIL test pages: no memory");
            test_process_exit(1);
        }
        ::new (pages) T{static_cast<Arguments&&>(arguments)...};
        object = static_cast<T*>(pages);
    }
    ~TestPages() noexcept {
        if constexpr (!__is_trivially_destructible(T))
            object->~T();
        pages_release(object);
    }
    TestPages(const TestPages&) = delete;
    TestPages& operator=(const TestPages&) = delete;
};

} // namespace maicord
