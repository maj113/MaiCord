#include "../../support/test_check.hpp"

// The HTTPS file download owner's offline fixtures (tests/app/net/https_file_download.cpp, which the Windows suite runs
// inside its core test bundle): the staged-file rules and the destination checks that fail before any name lookup.

namespace maicord {
void test_https_file_download(void (*check)(bool, const char*) noexcept) noexcept;

} // namespace maicord

MAICORD_TEST_ENTRY(maicord_https_file_download_entry) {
    using namespace maicord;
    test_https_file_download(check);
    test_exit(g_failures, "https_file_download");
}
