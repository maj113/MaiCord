#include "log_capture.hpp"
#include "maicord/core/decimal.hpp"
#include "maicord/core/log.hpp"

#include "../../src/core/log_shared.inc"

namespace maicord {
namespace {

char g_line[1024];

LineWriter begin_line(LogLevel, const char* component) noexcept {
    LineWriter writer{g_line, g_line + sizeof(g_line) - 1};
    writer.put("[");
    writer.put(component ? component : "unknown");
    writer.put("] ");
    return writer;
}

void commit_line(LineWriter writer, LogLevel) noexcept {
    *writer.at++ = '\n';
    for (const char* at = g_line; at != writer.at && g_log_capture.bytes < sizeof(g_log_capture.text); ++at)
        g_log_capture.text[g_log_capture.bytes++] = *at;
}

} // namespace

bool log_open() noexcept {
    return true;
}

void log_close() noexcept {}

} // namespace maicord
