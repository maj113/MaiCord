#pragma once

#include "call_state.hpp"
#include "maicord/core/android/jni_scope.hpp"
#include "maicord/ui/core/geometry.hpp"

namespace maicord::app_detail {

// Voice calls as a calling app has them on Android (call.cpp): Telecom's call, or else the communication audio mode
// and focus; the audio route and its sheet; the proximity sensor; the foreground service with the CallStyle
// notification; the incoming call's ring; picture-in-picture.

// Each loop turn (application_voice_pump): follows the voice session and the call that rings this user.
void application_android_call_pump() noexcept;
// MainActivity's natives, registered with the adapter's (read_activity in entry.cpp).
void application_android_call_natives(JNIEnv* env, jclass activity) noexcept;
// StayService.onForeground: the service is in the foreground with these ServiceInfo types (stay_connected.cpp
// registers it).
void application_android_call_foreground(JNIEnv*, jclass, jint types);
// Broadcasts.onBroadcast of an action of the call's notifications or of a plugged headset.
void application_android_call_broadcast(JniScope& jni, jobject intent, const char* action) noexcept;
// The answer to a permission request (the microphone's at a call's start).
void application_android_call_permissions() noexcept;
// A call holds the foreground service and its notification (Stay connected leaves both alone meanwhile).
bool application_android_call_active() noexcept;
// Screen share's part of the call's foreground service: on adds the media projection type and the service starts again
// with it; `ready` runs on the main thread once the service is in the foreground with it. Off drops the type. False
// without a call (Go Live needs one).
bool application_android_call_share(bool on, void (*ready)()) noexcept;
// The call page (src/app/voice/call.cpp on touch): where the audio goes now, the route sheet over `anchor`, and a pick
// on it (the sheet's row).
CallRoute application_android_call_route() noexcept;
bool application_android_call_routes_open(UiRect anchor) noexcept;
bool application_android_call_route_pick(u32 row) noexcept;
bool application_android_call_picture_in_picture() noexcept;

}
