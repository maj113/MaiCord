// Only the touch shell shows For Later; the Linux application library compiles every unit of src/app, so without the
// switch this unit is empty.
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/app/chat/account_saved_messages.hpp"

namespace maicord {
RestClientSubmitResult account_saved_messages_submit(RestClient* rest, const SavedMessagesRequest* request,
                                                     u64 request_id) noexcept {
    u8 target[kSavedMessagesTargetBytes], body[kSavedMessagesBodyBytes];
    const auto written = saved_messages_write(*request, {target, sizeof(target)}, {body, sizeof(body)});
    if (!written.ok) return {RestClientSubmitError::invalid_input};
    return rest_client_submit(rest, {target, written.target_bytes}, {body, written.body_bytes},
                              saved_messages_route(request->operation), request_id, written.body_bytes != 0);
}
}
#endif
