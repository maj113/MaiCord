// Session lifetime of a signed-in account: running only after READY, credential rejection (4004, REST) invalidates
// and latches, a resumable timeout (4009) keeps the session, recoverable Gateway failures restart with backoff, and
// terminal closes (4010-4014) fail without rejecting the credential.
#include "maicord/app/account/user_account_coordinator.hpp"
#include "maicord/core/memory.hpp"

namespace maicord {
void test_account_auth_transition(void (*check)(bool, const char*) noexcept) noexcept {
    UserAccountCoordinator account{};
    account.state.phase = UserAccountCoordinatorPhase::gateway_connecting;
    u8 rest_runtime = 0;
    account.rest.runtime = &rest_runtime;
    check(!user_account_coordinator_rest(&account) && !user_account_coordinator_rest(&account, true) &&
              user_account_coordinator_startup_rest(&account) == &account.rest,
          "before READY only startup history reaches the PRIMARY lane");
    account.state.phase = UserAccountCoordinatorPhase::failed;
    check(!user_account_coordinator_startup_rest(&account), "a failed account has no startup lane");
    account.rest.runtime = nullptr;
    account.state.phase = UserAccountCoordinatorPhase::gateway_connecting;
    account.gateway.phase = static_cast<LONG>(GatewayClientPhase::ready);
    check(user_account_coordinator_pump(&account).phase == UserAccountCoordinatorPhase::running,
          "saved session becomes running only after gateway ready");
    account.gateway.close_code = 4004;
    account.gateway.error = static_cast<LONG>(GatewayClientError::session);
    account.gateway.phase = static_cast<LONG>(GatewayClientPhase::failed);
    check(user_account_coordinator_pump(&account).error ==
                  UserAccountCoordinatorError::authentication_rejected &&
              account.state.phase == UserAccountCoordinatorPhase::failed,
          "gateway authentication failure invalidates an already running session");
    account.gateway.close_code = 0;
    check(user_account_coordinator_pump(&account).error ==
              UserAccountCoordinatorError::authentication_rejected,
          "session rejection remains latched until owner teardown");
    // Failed client stop results can retain the old transport error. Fully
    // released owners must still complete coordinator cleanup.
    check(user_account_coordinator_stop(&account, 1, nullptr).phase == UserAccountCoordinatorPhase::stopped,
          "prior gateway failure does not turn completed cleanup into another stop failure");
    secure_clear_bytes(&account, sizeof(account));
    account.state.phase = UserAccountCoordinatorPhase::gateway_connecting;
    account.gateway.phase = static_cast<LONG>(GatewayClientPhase::ready);
    account.rest.authentication_rejected = 1;
    check(rest_client_status(&account.rest).authentication_rejected &&
              user_account_coordinator_pump(&account).error ==
                  UserAccountCoordinatorError::authentication_rejected,
          "REST session rejection wins over concurrently ready gateway");
    secure_clear_bytes(&account, sizeof(account));
    account.state.phase = UserAccountCoordinatorPhase::running;
    account.gateway.phase = static_cast<LONG>(GatewayClientPhase::reconnect_wait);
    account.gateway.close_code = 4009;
    check(user_account_coordinator_pump(&account).ok(),
          "resumable session timeout does not log the user out");
    account.gateway.phase = static_cast<LONG>(GatewayClientPhase::failed);
    account.gateway.close_code = 0;
    // A READY that cannot be decoded (the 18M-member guild failure) and any
    // other recoverable worker failure keep the session and UI and
    // schedule a worker restart instead of returning to the login screen.
    const GatewayClientError recoverable[] = {GatewayClientError::session, GatewayClientError::connect,
                                              GatewayClientError::timeout, GatewayClientError::memory};
    bool restarts = true;
    for (const auto error : recoverable) {
        account.state.gateway_restart_at_ms = 0;
        account.state.gateway_restart_attempt = 0;
        account.gateway.error = static_cast<LONG>(error);
        const auto pumped = user_account_coordinator_pump(&account, 1'000);
        restarts = restarts && pumped.ok() && pumped.phase == UserAccountCoordinatorPhase::running &&
                   pumped.gateway_error == error && pumped.gateway_restart_at_ms == 3'000 &&
                   !user_account_coordinator_gateway_restart_due(&account, 2'999) &&
                   user_account_coordinator_gateway_restart_due(&account, 3'000) &&
                   user_account_coordinator_pump(&account, 5'000).gateway_restart_at_ms == 3'000;
    }
    check(restarts, "recoverable Gateway failures keep the session; one restart is scheduled");
    check(user_account_coordinator_restart_delay(0) == 2'000 && user_account_coordinator_restart_delay(1) == 4'000 &&
              user_account_coordinator_restart_delay(7) == 256'000 && user_account_coordinator_restart_delay(30) == 300'000,
          "Gateway worker restarts back off from 2 s to a 5 minute cap");
    account.gateway.close_code = 4004;
    check(user_account_coordinator_pump(&account, 6'000).error == UserAccountCoordinatorError::authentication_rejected &&
              !account.state.gateway_restart_at_ms && !user_account_coordinator_gateway_restart_due(&account, 10'000),
          "rejected credentials (4004) invalidate the session and clear a pending restart");

    bool terminal_stops = true;
    constexpr UserAccountCoordinatorPhase active_phases[]{UserAccountCoordinatorPhase::gateway_connecting,
                                                          UserAccountCoordinatorPhase::running};
    for (const auto phase : active_phases) {
        for (u16 close_code = 4010; close_code <= 4014; ++close_code) {
            secure_clear_bytes(&account, sizeof(account));
            account.metadata.profile_id = 17;
            account.state.profile_id = 17;
            account.state.phase = phase;
            account.state.gateway_restart_at_ms = 3'000;
            account.state.gateway_restart_attempt = 2;
            account.gateway.phase = static_cast<LONG>(GatewayClientPhase::failed);
            account.gateway.error = static_cast<LONG>(GatewayClientError::session);
            account.gateway.close_code = close_code;
            account.gateway.native_error = 123;
            const auto stopped = user_account_coordinator_pump(&account, 2'000);
            terminal_stops =
                terminal_stops && stopped.error == UserAccountCoordinatorError::gateway &&
                stopped.phase == UserAccountCoordinatorPhase::failed && !stopped.gateway_restart_at_ms &&
                stopped.gateway_error == GatewayClientError::session && stopped.native_error == 123 &&
                account.metadata.profile_id == 17 && stopped.profile_id == 17 &&
                !rest_client_status(&account.rest).authentication_rejected &&
                !rest_client_status(&account.details).authentication_rejected &&
                !user_account_coordinator_gateway_restart_due(&account, 100'000) &&
                user_account_coordinator_pump(&account, 100'000).error ==
                    UserAccountCoordinatorError::gateway;
        }
    }
    check(terminal_stops,
          "terminal Gateway configuration closes latch failure without credential rejection or restart");
}
} // namespace maicord
