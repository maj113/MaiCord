// Text-to-speech through speech-dispatcher (src/platform/audio/speechd), through the real functions:
//
//   (default)      MAICORD_SPEECHD_LIBRARY names a library that does not exist (a machine without speech-dispatcher)
//   --no-daemon    libspeechd loads, but no daemon is reachable or startable (skipped without libspeechd)
//   --live         a speech-dispatcher with the dummy output module listens at $SPEECHD_ADDRESS (tools/test_speechd.sh
//                  starts it and reads its log afterwards; skipped without libspeechd)
//
// The cases set the variables themselves (rules/linux_tests.txt, tools/test_speechd.sh).
#include "../../../src/platform/audio/speechd/speechd.hpp"
#include "../../support/test_arguments.hpp"
#include "../../support/test_check.hpp"
#include "maicord/sys/linux/process.hpp"

namespace maicord {
namespace {

Utf8View view(const char* text, u32 bytes) noexcept { return Utf8View{text, bytes}; }

void test_no_library() noexcept {
    check(speechd::library() == nullptr, "a missing libspeechd is not loaded");
    Speech speech{};
    check(!speech_speak(&speech, view("hello", 5), 0) && !speech.voice, "no libspeechd: speech reports unavailable");
    check(!speech_speak(&speech, view("hello", 5), 0), "and keeps reporting it");
    speech_release(&speech);
    check(!speech.attempted && !speech.voice, "releasing it resets it");
}

[[noreturn]] void skip(const char* reason) noexcept {
    test_write_text("SKIP ");
    test_write_line(reason);
    test_process_exit(77);
}

void test_no_daemon() noexcept {
    if (!speechd::library()) skip("libspeechd.so.2 is not installed");
    Speech speech{};
    check(!speech_speak(&speech, view("hello", 5), 0) && !speech.voice && speech.attempted,
          "libspeechd without a daemon: speech reports unavailable");
    speech_release(&speech);
    check(!speech.attempted, "and releasing it resets it");
}

void test_live() noexcept {
    if (!speechd::library()) skip("libspeechd.so.2 is not installed");
    const char* address = environment_get("SPEECHD_ADDRESS");
    if (!address || !*address)
        skip("SPEECHD_ADDRESS is not set: this test is run by tools/test_speechd.sh");
    Speech speech{};
    check(speech_speak(&speech, view("Alice said first message", 24), 0) && speech.voice, "a speech-dispatcher takes the first text");
    check(speech_speak(&speech, view("Bob said second message", 23), 3), "and the second, faster, which interrupts it");
    check(!speech_speak(&speech, view("\xFF", 1), 3), "a text that is not UTF-8 is refused");
    check(speech_speak(&speech, view("caf\xC3\xA9 \xE2\x82\xAC", 9), 0), "multi-byte text is taken");
    speech_release(&speech);
    check(!speech.voice && !speech.attempted, "release closes the connection");
}

} // namespace
} // namespace maicord

MAICORD_TEST_ENTRY(maicord_speechd_entry) {
    using namespace maicord;
    const bool no_daemon = test_has_argument("--no-daemon"), live = test_has_argument("--live");
    if (no_daemon) {
        test_no_daemon();
        test_exit(g_failures, "speechd_no_daemon");
    }
    if (live) {
        test_live();
        test_exit(g_failures, "speechd_live");
    }
    test_no_library();
    test_exit(g_failures, "speechd_no_library");
}
