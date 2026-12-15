#include "embed_exchange_fake.hpp"

namespace maicord {

UpdateTransportError embed_exchange(UpdateHttpsTransport*, const UpdateHttpRequest& request,
                                    const HttpsExchangeOptions& options, UpdateHttpResponse* response) noexcept {
    const EmbedExchangeFake fake = g_embed_exchange_fake;
    return fake.exchange ? fake.exchange(fake.context, request, options, response) : UpdateTransportError::connect;
}

} // namespace maicord
