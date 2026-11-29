#include "account_permission_storage.hpp"
#include "../account/account_ui_runtime.hpp"

namespace maicord::app_detail {
// application_initialize_account_ui calls this once for each fresh owner, after it initialized the chat state.
bool account_permission_storage_initialize(AccountUiRuntime& runtime) noexcept {
    if (!stable_storage_initialize(&runtime.role_storage, kChatStateRoleCapacity,
            0, sizeof(RoleRecord), alignof(RoleRecord), true) ||
        !stable_storage_initialize(&runtime.overwrite_storage, kChatStateOverwriteCapacity,
            0, sizeof(PermissionOverwriteRecord), alignof(PermissionOverwriteRecord), true)) {
        account_permission_storage_release(runtime);
        return false;
    }
    chat_state_store_bind_permissions_reserved(&runtime.chat_state,
        {stable_storage_data<RoleRecord>(runtime.role_storage), kChatStateRoleCapacity},
        {stable_storage_data<PermissionOverwriteRecord>(runtime.overwrite_storage), kChatStateOverwriteCapacity},
        &runtime.role_storage, &runtime.overwrite_storage);
    return true;
}

void account_permission_storage_release(AccountUiRuntime& runtime) noexcept {
    stable_storage_release(&runtime.role_storage);
    stable_storage_release(&runtime.overwrite_storage);
}
}
