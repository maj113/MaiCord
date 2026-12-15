// The process entry of an Android test executable (rules/android.txt). Bionic's dynamic linker has run
// libc's constructors and the executable's own (the process record of src/core/android/process.cpp) before
// it jumps to _start, so libc is ready without __libc_init. The files and cache directories of data_path
// are below /data/local/tmp/maicord-tests, where tools\build.cmd -Android -Test runs the tests.
#include "maicord/core/data_path.hpp"
#include "maicord/core/shared_library.hpp"

extern "C" [[noreturn]] void maicord_test_start() noexcept;

// Bionic refuses an AArch64 executable whose TLS segment is aligned to less than 64 bytes (its own slots sit below the
// thread pointer); an NDK executable gets that alignment from crtbegin.
[[gnu::used, gnu::retain]] alignas(64) static thread_local char g_tls_alignment;

extern "C" [[noreturn, gnu::used]] void maicord_test_android_start() noexcept {
    maicord::data_path_set_roots("/data/local/tmp/maicord-tests/files", "/data/local/tmp/maicord-tests/cache");
    // An app's process has binder threads from zygote; an executable starts them, or the media codecs, which answer
    // through binder callbacks, never return a buffer. The call is the platform's (libbinder_ndk's
    // ABinderProcess_startThreadPool), not the NDK's: it is looked up, and a test without it is a test without codecs.
    maicord::SharedLibrary binder{};
    struct {
        void (*start_thread_pool)() noexcept;
    } api{};
    if (maicord::shared_library_open(&binder, "libbinder_ndk.so") &&
        !maicord::shared_library_resolve(binder, &api, sizeof(api), "ABinderProcess_startThreadPool\0"))
        api.start_thread_pool();
    maicord_test_start();
}

// No frame above this one: the dynamic linker enters with `br x0`.
__asm__(".text\n"
        ".globl _start\n"
        ".type _start, %function\n"
        "_start:\n"
        "    mov x29, xzr\n"
        "    mov x30, xzr\n"
        "    b maicord_test_android_start\n");
