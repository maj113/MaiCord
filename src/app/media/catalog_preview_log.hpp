#pragma once

#include "maicord/core/log_event.hpp"
#include "maicord/protocol/media/cdn_url.hpp"

namespace maicord::app_detail {

// Writes `event` (a "catalog_preview_fallback" line for a GIF picker tile that shows its placeholder instead of its
// preview) as a warning, with the host and extension of `source`. Its path and query (signed tokens) are never logged.
inline void catalog_preview_log(LogEvent& event, const Utf8View& source) noexcept {
    event.used += media_url_log_fields(
        source, {event.text + event.used, static_cast<u32>(sizeof(event.text) - 1 - event.used)});
    event.text[event.used] = 0;
    event.write(LogLevel::warning, "media");
}

}
