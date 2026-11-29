#include "maicord/app/account/account_logout_stop.hpp"
#include "maicord/core/memory.hpp"

#include "maicord/os/thread.hpp"

namespace maicord {
namespace {
u32 stop_account(void* context) noexcept {
    auto* owner = static_cast<AccountLogoutStopOwner*>(context);
    owner->result = owner->stop(owner->host, owner->timeout_ms);
    return 0;
}

bool joined_result(AccountLogoutStopOwner* owner, AccountHostStopResult* result) noexcept {
    // The signaled thread handle is the publication barrier for result and all host writes.
    thread_close(owner->thread);
    if (result)
        *result = owner->result;
    reset_value(owner);
    return true;
}
} // namespace

AccountLogoutStopStartResult account_logout_stop_start(AccountLogoutStopOwner* owner, AccountHost* host,
                                                       u32 timeout_ms, AccountLogoutStopFunction stop) noexcept {
    if (owner->thread || owner->host)
        return {AccountLogoutStopStartError::active};
    *owner = {nullptr, host, stop, timeout_ms, {}};
    // An ephemeral kernel thread needs no network worker, sockets or event bank.
    Thread* const thread = thread_start(stop_account, owner, 256u * 1024u, nullptr);
    if (!thread) {
        reset_value(owner);
        return {AccountLogoutStopStartError::thread_create};
    }
    owner->thread = thread;
    return {AccountLogoutStopStartError::none};
}

bool account_logout_stop_owned(const AccountLogoutStopOwner& owner) noexcept {
    return owner.thread != nullptr;
}
Waitable account_logout_stop_notification(const AccountLogoutStopOwner& owner) noexcept {
    return owner.thread ? thread_waitable(owner.thread) : nullptr;
}
bool account_logout_stop_take(AccountLogoutStopOwner* owner, AccountHostStopResult* result) noexcept {
    if (!owner->thread || !thread_wait(owner->thread, 0))
        return false;
    return joined_result(owner, result);
}
bool account_logout_stop_join_for_shutdown(AccountLogoutStopOwner* owner, u32 timeout_ms,
                                           AccountHostStopResult* result) noexcept {
    if (!owner->thread)
        return owner->host == nullptr;
    if (!thread_wait(owner->thread, timeout_ms))
        return false;
    return joined_result(owner, result);
}
} // namespace maicord
