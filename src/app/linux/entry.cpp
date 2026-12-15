#include "../notifications/desktop.hpp"
#include "../shell/run.hpp"
#include "../update/updates.hpp"
#include "shutdown_signal.hpp"
#include "maicord/app/shell/processor_check.hpp"
#include "maicord/core/log.hpp"
#include "maicord/platform/net/network.hpp"
#include "maicord/sys/linux/calls.hpp"
#include "maicord/sys/linux/process.hpp"

namespace {

// Writes the reason the client cannot run to standard error. The processor check calls it, so it runs on a processor
// without AVX too.
MAICORD_ANY_PROCESSOR void print_refusal(const char* reason) noexcept {
    using namespace maicord;
    constexpr char kPrefix[] = "MaiCord cannot start: ";
    usize length = 0;
    while (reason[length]) ++length;
    sys_write(2, kPrefix, sizeof(kPrefix) - 1);
    sys_write(2, reason, length);
    sys_write(2, "\n", 1);
}

[[noreturn]] void refuse_to_start(const char* reason) noexcept {
    using namespace maicord;
    print_refusal(reason);
    if (log_open()) {
        log_write(LogLevel::error, "startup", reason);
        log_close();
    }
    sys_exit_group(1);
}

// `MaiCord --version`: the build's number and a line break on standard output, exit status 0. Nothing else is looked at,
// so it works where the client cannot run (no io_uring, no display).
bool version_requested(const maicord::ProcessStartup& startup) noexcept {
    return startup.argc == 2 && maicord::c_string_equal(startup.argv[1], "--version");
}

[[noreturn]] void print_version() noexcept {
    using namespace maicord;
    constexpr char kName[] = "MaiCord ";
    char text[64];
    for (usize i = 0; i < sizeof(kName) - 1; ++i) text[i] = kName[i];
    const u32 length = app_detail::application_update_build_version_text({text + sizeof(kName) - 1, 48});
    text[sizeof(kName) - 1 + length] = '\n';
    sys_write(1, text, sizeof(kName) + length);
    sys_exit_group(0);
}

}

extern "C" [[noreturn, gnu::used]] MAICORD_ANY_PROCESSOR void maicord_entry() noexcept {
    using namespace maicord;
    if (processor_too_old()) {
        // The log code uses the instructions that the check requires. So on a refused processor only standard error
        // gives the reason.
        print_refusal(MAICORD_PROCESSOR_TOO_OLD);
        sys_exit_group(1);
    }
    if (version_requested(process_startup())) print_version();
    if (const char* reason = network_unavailable_reason()) refuse_to_start(reason);
    const ProcessStartup& startup = process_startup();
    if (!app_detail::application_desktop_forward_existing(startup.argc, startup.argv)) {
        // Before any thread exists: the signals' default action (end the process, save nothing) must not stay anywhere.
        app_detail::application_shutdown_signals_install();
        app_detail::application_desktop_prepare();
        sys_exit_group(application_run());
    }
    sys_exit_group(0);
}
