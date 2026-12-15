// log.hpp on Android: every line goes to logcat (liblog's __android_log_write) under the tag "MaiCord" as
// "[component] message"; logcat records the time, the process, the thread and the level itself. Nothing is buffered
// and there is no file, so log_open, log_flush and log_close have nothing to do.
#include "maicord/core/log.hpp"
#include "maicord/core/decimal.hpp"
#include "maicord/sys/android/log.hpp"

namespace maicord {
namespace {

constexpr u32 kLineCapacity = 1024;

void write_line(LogLevel level, const char* component, const char* first, const char* second) noexcept {
    constexpr int kPriorities[] = {kAndroidLogDebug, kAndroidLogInfo, kAndroidLogWarn, kAndroidLogError};
    char line[kLineCapacity];
    u32 length = 0;
    const char* const parts[] = {"[", component, "] ", first, second};
    for (const char* part : parts)
        for (; *part && length + 1 < kLineCapacity; ++part)
            line[length++] = *part;
    line[length] = 0;
    __android_log_write(kPriorities[static_cast<u8>(level)], "MaiCord", line);
}

} // namespace

bool log_open() noexcept { return true; }

void log_flush() noexcept {}

void log_close() noexcept {}

void log_write(LogLevel level, const char* component, const char* message) noexcept {
    write_line(level, component, message ? message : "", "");
}

void log_u64(LogLevel level, const char* component, const char* key, u64 value) noexcept {
    char text[22];
    text[0] = '=';
    text[1 + decimal_write(text + 1, value)] = 0;
    write_line(level, component, key, text);
}

} // namespace maicord
