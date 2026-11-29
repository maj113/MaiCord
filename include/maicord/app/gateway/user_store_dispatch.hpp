#pragma once
#include "maicord/app/gateway/client_event.hpp"
#include "maicord/model/user/store.hpp"

namespace maicord {
// Validate the complete packet before changing any user cache entry.
bool user_store_apply_gateway_snapshots(UserStore* store, ConstSlice<u8> payload, u32 count) noexcept;
}
