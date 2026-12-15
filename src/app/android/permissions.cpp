#include "permissions.hpp"
#include "call.hpp"
#include "../chat/composer/text_form.hpp"
#include "../voice/settings.hpp"
#include "../voice/voice.hpp"
#include "../shell/state.hpp"
#include "maicord/app/account/account_module_api.hpp"
#include "maicord/core/android/permission.hpp"
#include "maicord/core/log_event.hpp"

namespace maicord::app_detail {
namespace {
// The request codes (MainActivity.onRequestPermissionsResult): 4 is the call's microphone from before; 1 the
// notifications, 3 the camera's own (platform/capture/android/camera.cpp), 5 the media sheet.
constexpr i32 kCodes[]{4, 6, 7};
constexpr const char* kMicrophone = "android.permission.RECORD_AUDIO";
constexpr const char* kCamera = "android.permission.CAMERA";
bool g_settings_asked;

inline const char* permission_of(AndroidPermissionUse use) noexcept {
    return use == AndroidPermissionUse::call_camera ? kCamera : kMicrophone;
}

// Discord's "Enable Permissions" alert (PermissionsAlertModal): "Take me there" opens the app's details in the system
// settings (ACTION_APPLICATION_DETAILS_SETTINGS), where the permission can be granted.
bool open_app_settings(TextFormOwnerKey, Utf8View) noexcept {
    JniScope jni;
    const jobject intent =
        jni.make("android/content/Intent", "(Ljava/lang/String;Landroid/net/Uri;)V",
                 jni.text("android.settings.APPLICATION_DETAILS_SETTINGS"),
                 jni.call_static("android/net/Uri", "parse", "(Ljava/lang/String;)Landroid/net/Uri;",
                                 jni.text("package:io.github.maj113.MaiCord")));
    jni.call<jobject>(intent, "android/content/Intent", "addFlags", "(I)Landroid/content/Intent;",
                      static_cast<jint>(0x10000000)); // FLAG_ACTIVITY_NEW_TASK
    log_write(LogLevel::info, "permission", jni_start_activity(jni, intent) ? "settings_opened" : "settings_unavailable");
    return true;
}
void alert(AndroidPermissionUse use) noexcept {
    ApplicationTextFormRequest request{};
    request.title = utf8_literal("Enable Permissions");
    request.context = use == AndroidPermissionUse::call_camera
                          ? utf8_literal("MaiCord does not have access to your camera. You can enable access in "
                                         "privacy settings.")
                          : utf8_literal("MaiCord does not have access to your microphone. You can enable access in "
                                         "privacy settings.");
    request.accept = utf8_literal("Open settings");
    request.cancel = utf8_literal("Close");
    request.owner = {0, 0, static_cast<u64>(use) + 1};
    request.valid = [](TextFormOwnerKey) noexcept { return true; };
    request.save = open_app_settings;
    request.confirmation_only = true;
    request.accept_focused = true;
    application_text_form_open(request);
}
}

bool application_android_permission(AndroidPermissionUse use) noexcept {
    JniScope jni;
    const char* permission = permission_of(use);
    if (android_permission_granted(jni, permission)) return true;
    if (use == AndroidPermissionUse::settings_microphone) {
        if (g_settings_asked) return false;
        g_settings_asked = true;
    }
    const bool asked = android_permission_request(jni, &permission, 1, kCodes[static_cast<u32>(use)]);
    LogEvent("asked").field("use", static_cast<u64>(use)).field("ok", asked).write(LogLevel::info, "permission");
    return false;
}

bool application_android_permission_answered(i32 code) noexcept {
    u32 index = 0;
    while (index < 3 && kCodes[index] != code) ++index;
    if (index == 3) return false;
    const auto use = static_cast<AndroidPermissionUse>(index);
    JniScope jni;
    const bool granted = android_permission_granted(jni, permission_of(use));
    LogEvent("answered").field("use", static_cast<u64>(use)).field("granted", granted).write(LogLevel::info,
                                                                                            "permission");
    if (!granted) {
        alert(use);
        return true;
    }
    switch (use) {
    case AndroidPermissionUse::call_microphone:
        application_android_call_permissions();
        break;
    case AndroidPermissionUse::call_camera:
        // The camera turns on once it may, while the call goes on (Discord's setVideoEnabled after the grant).
        if (g_app.account.instance && application_voice_call())
            account_module_camera(g_app.account.instance, AccountCamera::front);
        break;
    case AndroidPermissionUse::settings_microphone:
        application_voice_settings_microphone_granted();
        break;
    }
    return true;
}

}
