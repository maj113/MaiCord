// Only the touch shell shows conversation previews; the Linux application library compiles every unit of src/app, so
// without the switch this unit is empty.
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/app/chat/account_preload_messages.hpp"

namespace maicord {
RestClientSubmitResult account_preload_messages_submit(RestClient* rest, const PreloadMessagesRequest* request,
                                                       u64 request_id) noexcept {
    u8 target[kPreloadMessagesTargetBytes], body[kPreloadMessagesBodyBytes];
    const auto written = preload_messages_write(*request, {target, sizeof(target)}, {body, sizeof(body)});
    if (!written.ok) return {RestClientSubmitError::invalid_input};
    return rest_client_submit(rest, {target, written.target_bytes}, {body, written.body_bytes},
                              preload_messages_route(), request_id, true);
}
}
#endif
