#pragma once

#include "maicord/core/android/jni_scope.hpp"

namespace maicord {
struct GatewayClientEvent;
}

namespace maicord::app_detail {

// Stay connected (stay_connected.cpp): the active account's gateway session stays open while the activity is stopped.
// Each gateway event the UI thread takes (application_pop_account_gateway) drives it.
void application_android_stay_gateway(const GatewayClientEvent& event) noexcept;
// Each loop turn: tells the gateway whether the activity is away (account_module_gateway_background: away, it drops
// the guild subscriptions the background shows nothing of); and the default network became active
// (Broadcasts.onNetworkActive, on a binder thread) while the service runs and the activity is stopped, so the gateway's
// heartbeat goes with that radio wake-up when it is due within half an interval (account_module_gateway_wake).
void application_android_stay_turn() noexcept;
// The activity stops (onStop): the heartbeat alarm is armed now, as no loop turn may come before it is due.
void application_android_stay_hidden() noexcept;
// Settings, Notifications, "Stay connected" (on unless the user turned it off).
bool application_android_stay_connected() noexcept;
// Turns it on or off at once; false when the choice could not be saved.
bool application_android_stay_connected_set(bool on) noexcept;
// The natives of Broadcasts and StayService, registered once (before the first start of the service).
void application_android_stay_register() noexcept;
// A call (call.cpp) gave the service back: Stay connected's notification returns, or the service stops.
void application_android_stay_after_call() noexcept;
// StayService started again without the client's notification (by the system after the process ended, at boot or
// after an update; StayService.wanted found the service's marker): true when the client is to start without an
// activity. Counts the start, and gives up after two that did not reach a connected gateway.
bool application_android_stay_restart_begin() noexcept;
// The notification the service goes into the foreground with, a local reference of `env`: "MaiCord is connected"
// while the client keeps the account's session; with nothing to keep the same, and the service stops once it is in
// the foreground. Null when it could not be made.
jobject application_android_stay_restart(JNIEnv* env) noexcept;

}
