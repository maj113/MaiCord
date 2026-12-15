// maicord/platform/desktop/shell_open.hpp on Android: a link opens through an ACTION_VIEW intent, which the system
// gives to the browser or the app the user chose for it. A web link asks for a Custom Tab while Settings > Web Browser
// is the In-App Browser (link_open.hpp): the browser's own page over MaiCord's task, with its cookies and sign-ins,
// back returning to MaiCord. A file path cannot be handed to another app (Android refuses file: URIs between apps; a
// content URI needs the adapter's FileProvider), so files are neither opened nor revealed.
#include "maicord/platform/desktop/shell_open.hpp"
#include "maicord/core/data_path.hpp"

#include "framework.hpp"
#include "link_open.hpp"

namespace maicord {
namespace {

constexpr jint kFlagActivityNewTask = 0x10000000;
constexpr const char* kIntent = "android/content/Intent";
// Web Browser's External Browser (desktop_open_android_preferences), read on the main thread.
const bool* g_external_browser;

jobject intent(JniScope& jni, const char* action, jobject uri, jint flags) noexcept {
    jobject made = jni.make(kIntent, "(Ljava/lang/String;Landroid/net/Uri;)V", jni.text(action), uri);
    jni.call<jobject>(made, kIntent, "addFlags", "(I)Landroid/content/Intent;", flags);
    return made;
}

} // namespace

void desktop_open_android_preferences(const bool* external_browser) noexcept {
    g_external_browser = external_browser;
}

bool desktop_open_target(Window, const wchar_t* target) noexcept {
    if (!target || target[0] == L'/' || target[0] == L'\\') return false;
    JniScope jni;
    jstring text = jni.ok() ? android_desktop::string_utf16(jni.env, target, wide_length(target, 4096)) : nullptr;
    jobject uri = text ? jni.call_static("android/net/Uri", "parse", "(Ljava/lang/String;)Landroid/net/Uri;", text)
                       : nullptr;
    // Custom Tabs without the AndroidX library: the session extra (a null binder) is what asks for one; a browser
    // without Custom Tabs ignores it and opens the page as an ordinary VIEW. The tab stays in MaiCord's task.
    const bool tab = android_link_tab(target, g_external_browser && *g_external_browser);
    jobject view = uri ? intent(jni, "android.intent.action.VIEW", uri, tab ? 0 : kFlagActivityNewTask) : nullptr;
    if (view && tab) {
        jobject extras = jni.make("android/os/Bundle", "()V");
        jni.call<void>(extras, "android/os/Bundle", "putBinder", "(Ljava/lang/String;Landroid/os/IBinder;)V",
                       jni.text("android.support.customtabs.extra.SESSION"), static_cast<jobject>(nullptr));
        jni.call<jobject>(extras ? view : nullptr, kIntent, "putExtras", "(Landroid/os/Bundle;)Landroid/content/Intent;",
                          extras);
    }
    return jni_start_activity(jni, view);
}

bool desktop_reveal_file(const wchar_t*) noexcept { return false; }

// The app's page of the system's notification settings.
bool desktop_open_notification_settings(Window) noexcept {
    JniScope jni;
    jobject settings = intent(jni, "android.settings.APP_NOTIFICATION_SETTINGS", nullptr, kFlagActivityNewTask);
    // The package is the manifest's, fixed (the build does not rename it).
    jni.call<jobject>(settings, kIntent, "putExtra", "(Ljava/lang/String;Ljava/lang/String;)Landroid/content/Intent;",
                      jni.text("android.provider.extra.APP_PACKAGE"), jni.text("io.github.maj113.MaiCord"));
    return jni_start_activity(jni, settings);
}

// No sound: a touch keyboard at a field's limit simply stops taking letters, as Android's own fields do.
void desktop_alert_beep() noexcept {}

} // namespace maicord
