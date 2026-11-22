// The entry of every test executable (maicord_test in cmake/test_support.cmake). It fills the main thread's stack
// below its frame for the stack budget of test_process_exit (test_output.hpp), then runs the test's own ENTRY, which
// the link names maicord_test_main.
#include "test_output.hpp"

extern "C" [[noreturn]] void maicord_test_main() noexcept;

extern "C" [[noreturn]] __declspec(noinline) void maicord_test_start() noexcept {
    using namespace maicord;
    // The fill starts 1 KB below this frame, past the System V red zone, and writes one word after the other
    // downwards: Windows commits the stack page by page through its guard page.
    const usize top = (reinterpret_cast<usize>(__builtin_frame_address(0)) - 1024) & ~usize{7};
    volatile u64* word = reinterpret_cast<volatile u64*>(top);
    volatile u64* const end = reinterpret_cast<volatile u64*>(top - kTestStackFillBytes);
    while (word != end)
        *--word = kTestStackFill;
    g_test_stack_top = top;
    maicord_test_main();
}
