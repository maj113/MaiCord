#pragma once
#include "maicord/app/net/rest_client.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/scratch_pages.hpp"

namespace maicord::app_detail {
// Frees a committed block; null is ignored.
inline void dispose(void* data) noexcept {
    if (data) pages_release(data);
}
}
