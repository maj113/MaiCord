#include "account_module_internal.hpp"
#include "maicord/protocol/messages/edit.hpp"

namespace maicord {
namespace account_module_detail {

// Request body of the submit entries that build one. They run one at a time on the UI thread and
// the REST queue copies the body before they return.
u8 g_request_body[kMessageCreateMaximumBodyBytes];

} // namespace account_module_detail
namespace {

static_assert(kMessageEditMaximumBodyBytes <= sizeof(g_request_body) && kCdnMaximumTargetBytes * 2 <= sizeof(g_request_body));

} // namespace
namespace account_module_detail {

RestClient* module_rest(void* instance, bool details) noexcept {
    return user_account_coordinator_rest(&static_cast<AccountModuleRuntime*>(instance)->coordinator, details);
}

GatewayClient* module_gateway(void* instance) noexcept {
    return user_account_coordinator_gateway(&static_cast<AccountModuleRuntime*>(instance)->coordinator);
}

// The DETAILS lane for a request id; null with no id.
RestClient* request_lane(void* instance, u64 request_id) noexcept {
    return request_id ? module_rest(instance, true) : nullptr;
}

} // namespace account_module_detail

GatewayClientSelfStatusSnapshot account_module_self_status_snapshot(void* instance) noexcept {
    auto* runtime = static_cast<AccountModuleRuntime*>(instance);
    return gateway_client_self_status_snapshot(&runtime->coordinator.gateway);
}

bool account_module_self_status_observe(void* instance, u64 profile_id, u64 self_user_id,
                                        ConstSlice<u8> group) noexcept {
    return gateway_client_self_status_observe(&static_cast<AccountModuleRuntime*>(instance)->coordinator.gateway,
                                              profile_id, self_user_id, group);
}

namespace account_module_detail {

AccountModuleStatus module_failure(AccountModuleError error) noexcept {
    AccountModuleStatus status{};
    status.error = error;
    status.failed = true;
    return status;
}

} // namespace account_module_detail
} // namespace maicord
