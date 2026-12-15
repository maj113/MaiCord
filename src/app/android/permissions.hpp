#pragma once

#include "maicord/core/base.hpp"

namespace maicord::app_detail {

// The runtime permissions of a call and of the Voice & Video page, as Discord's Android app asks for them:
//   call_microphone     once your own voice state is in the channel (the join goes ahead), and again at an unmute
//   call_camera         when you turn your camera on; it turns on only once the permission is granted
//   settings_microphone the Voice & Video page's input meter, asked once a process
// The system's dialog asks; with "don't ask again" Android answers at once without it. Any answer but a grant shows
// Discord's "Enable Permissions" alert, whose "Take me there" opens the app's details in the system settings. The
// call goes on without the microphone or the camera meanwhile.
enum class AndroidPermissionUse : u8 { call_microphone, call_camera, settings_microphone };
// True when the permission is granted. Otherwise the system's dialog asks for it, while the activity shows, and the
// answer comes to application_android_permission_answered. The settings meter asks only the first time.
bool application_android_permission(AndroidPermissionUse use) noexcept;
// MainActivity.onRequestPermissionsResult with a code of these uses (adapter.cpp): false for another code.
bool application_android_permission_answered(i32 code) noexcept;

}
