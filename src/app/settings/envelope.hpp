#pragma once
#include "maicord/app/net/rest_client.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/scratch_pages.hpp"

namespace maicord::app_detail {
// Zeroes and frees a committed block; null is ignored.
inline void dispose(void* data, u32 bytes) noexcept {
    if (data) {
        secure_clear_bytes(data, bytes);
        pages_release(data);
    }
}
} // namespace maicord::app_detail
