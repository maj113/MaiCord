// The process record of maicord/sys/linux/process.hpp on Android. The image is a shared library that the app process
// (a child of zygote) loads, with no _start and no initial stack of its own: Bionic's environ and getauxval give the
// environment and the auxiliary vector instead, and there are no arguments. The dynamic linker runs record_startup
// (DT_INIT_ARRAY) when it loads the image, before anything else of it runs.
#include "maicord/sys/android/bionic.hpp"
#include "maicord/sys/linux/process.hpp"

namespace maicord {
namespace {

ProcessStartup g_startup{0, nullptr, nullptr, nullptr, 4096};

// The page size is 4 KiB or 16 KiB (Android 15 and later devices may run 16 KiB kernels). The image's one initializer:
// the loader runs it, which no other target's start-up does, so the compile contract's -Wglobal-constructors is lifted
// here and tools/check_android_apk.py counts exactly one DT_INIT_ARRAY entry.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wglobal-constructors"
[[gnu::constructor]] void record_startup() noexcept {
    g_startup.environment = environ;
    g_startup.page_size = getauxval(kAuxPageSize);
}
#pragma clang diagnostic pop

} // namespace

const ProcessStartup& process_startup() noexcept { return g_startup; }

const char* environment_get(const char* name) noexcept { return getenv(name); }

u64 auxiliary_value(u64 type) noexcept { return getauxval(type); }

bool process_libc_is_musl() noexcept { return false; }

} // namespace maicord
