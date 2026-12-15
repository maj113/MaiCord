#pragma once

#include "maicord/core/base.hpp"

namespace maicord {

// A file committed at `path` (NUL-terminated): one in shared storage becomes a completed download (download.cpp); any
// other path is left alone. Any thread.
void android_download_saved(const wchar_t* path, u64 bytes) noexcept;

} // namespace maicord
