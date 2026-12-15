#include "maicord/app/media/embed_resolver.hpp"

namespace maicord {

UpdateTransportError embed_exchange(UpdateHttpsTransport* transport, const UpdateHttpRequest& request,
                                    const HttpsExchangeOptions& options, UpdateHttpResponse* response) noexcept {
    return https_exchange(transport, request, options, response);
}

}
