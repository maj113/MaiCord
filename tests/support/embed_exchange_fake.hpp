#pragma once

#include "maicord/app/media/embed_resolver.hpp"

namespace maicord {

// The network of the embed resolver tests: they link embed_exchange_fake.cpp in place of
// src/app/media/embed_exchange.cpp, and every exchange of a resolver goes to the function a test sets here, with the
// context beside it. A test sets it before the resolve it scripts and may leave it set (null: the exchange fails).
struct EmbedExchangeFake {
    void* context;
    UpdateTransportError (*exchange)(void*, const UpdateHttpRequest&, const HttpsExchangeOptions&,
                                     UpdateHttpResponse*) noexcept;
};
inline EmbedExchangeFake g_embed_exchange_fake;

} // namespace maicord
