#pragma once
#include "maicord/core/base.hpp"
#include "maicord/core/slice.hpp"
namespace maicord {
struct RestClient;
struct RestClientSubmitResult;

enum class AccountGifFavoritesOperation : u8 {
    fetch,
    update,
    cancel
};
// GET or PATCH /users/@me/settings-proto/2 (GIF favorites, emoji preferences and command frecency) on the primary
// REST owner, or cancel a request. The application brokers own the request ids and drain or cancel them.
RestClientSubmitResult account_frecency_settings(RestClient*, AccountGifFavoritesOperation, ConstSlice<u8> patch_json,
                                                 u64 request_id) noexcept;
} // namespace maicord
