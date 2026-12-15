// The device's settings the client follows (system_settings.hpp). The font size comes from the activity's resources
// (the NDK has no getter for it): what TypedValue makes of 16 sp, read before the client starts and again at each
// configuration change (the manifest keeps the activity through fontScale); a new size publishes the theme once the
// renderer is ready, in the loop's turn before it draws. Removed animations come from Settings.Global's scales, read at
// the start and at each onStart, and when ValueAnimator tells the activity of a new animator scale (Remove animations
// sets it last of the three). That listener runs on a binder thread, so it only marks the change and the loop's next
// turn reads the scales.
#include "system_settings.hpp"
#include "../settings/custom_theme.hpp"
#include "../shell/state.hpp"
#include "android.hpp"
#include "maicord/core/android/jni_scope.hpp"
#include "maicord/core/log_event.hpp"
#include "maicord/platform/window/android.hpp"

namespace maicord::app_detail {
namespace {

float g_text_scale = 1;
// The theme has yet to take g_text_scale: the first publication follows the preferences alone (state.cpp), so a
// non-default font size publishes the theme at the start once the renderer is ready, before the session's text is laid
// out (shell/main.cpp), and again at each change.
bool g_text_pending;
u32 g_motion_changed; // atomic: a binder thread told of a new animator scale

void publish_text_scale() noexcept {
    g_text_pending = false;
    application_theme_accessibility_refresh();
    application_request_frame();
}

float global_scale(JniScope& jni, jobject resolver, const char* key) noexcept {
    jclass type = nullptr;
    const jmethodID get = jni.method("android/provider/Settings$Global", "getFloat",
                                     "(Landroid/content/ContentResolver;Ljava/lang/String;F)F", &type, true);
    return get && resolver ? jni.env->CallStaticFloatMethod(type, get, resolver, jni.text(key), 1.0) : 1;
}

float read_text_scale() noexcept {
    JniScope jni;
    const jobject resources =
        jni.call<jobject>(jni_activity(), "android/content/Context", "getResources", "()Landroid/content/res/Resources;");
    const jobject metrics = jni.call<jobject>(resources, "android/content/res/Resources", "getDisplayMetrics",
                                              "()Landroid/util/DisplayMetrics;");
    jclass typed_value = nullptr;
    const jmethodID apply = jni.method("android/util/TypedValue", "applyDimension", "(IFLandroid/util/DisplayMetrics;)F",
                                       &typed_value, true);
    const jclass metrics_type = jni.type("android/util/DisplayMetrics");
    const jfieldID density = metrics_type && jni.ok() ? jni.env->GetFieldID(metrics_type, "density", "F") : nullptr;
    if (!metrics || !apply || !density || !jni.ok()) return 1;
    constexpr jint kComplexUnitSp = 2; // TypedValue.COMPLEX_UNIT_SP
    const float pixels = jni.env->CallStaticFloatMethod(typed_value, apply, kComplexUnitSp, 16.0, metrics);
    const float dp = jni.env->GetFloatField(metrics, density);
    return jni.ok() && dp > 0 && pixels > 0 ? pixels / dp / 16 : 1;
}

void on_animator_scale(JNIEnv*, jclass) { __atomic_store_n(&g_motion_changed, 1u, __ATOMIC_RELEASE); }

}

float application_android_text_scale() noexcept { return g_text_scale; }

void application_android_system_settings_start(JNIEnv* env, jclass activity) noexcept {
    const JNINativeMethod natives[] = {{"onAnimatorScale", "()V", jni_native<on_animator_scale>()}};
    if (env->RegisterNatives(activity, natives, 1) != kJniOk) jni_exception_clear(env);
    {
        // ValueAnimator keeps its listeners weakly: an activity that goes leaves no reference behind.
        JniScope jni;
        jclass type = nullptr;
        const jmethodID listen =
            jni.method("android/animation/ValueAnimator", "registerDurationScaleChangeListener",
                       "(Landroid/animation/ValueAnimator$DurationScaleChangeListener;)Z", &type, true);
        if (listen) jni.env->CallStaticBooleanMethod(type, listen, jni_activity());
    }
    application_android_system_settings_configuration();
    application_android_system_settings_motion();
}

void application_android_system_settings_configuration() noexcept {
    const float scale = read_text_scale();
    if (scale == g_text_scale) return;
    g_text_scale = scale;
    LogEvent("font_scale").field("percent", static_cast<u64>(scale * 100 + .5f)).write(LogLevel::info, "android");
    g_text_pending = true;
    if (g_app.renderer_ready) publish_text_scale();
}

void application_android_system_settings_motion() noexcept {
    JniScope jni;
    const jobject resolver = jni.call<jobject>(jni_activity(), "android/content/Context", "getContentResolver",
                                               "()Landroid/content/ContentResolver;");
    const float transition = global_scale(jni, resolver, "transition_animation_scale");
    const float animator = global_scale(jni, resolver, "animator_duration_scale");
    // Reduced motion follows the device as in Discord's app: Remove animations (and the developer options' scales) set
    // the scales to 0, and either at 0 turns the window's animations off, which "Sync with device setting" follows.
    if (jni.ok()) window_android_set_animations(transition != 0 && animator != 0);
}

void application_android_system_settings_turn() noexcept {
    if (g_text_pending && g_app.renderer_ready) publish_text_scale();
    if (__atomic_load_n(&g_motion_changed, __ATOMIC_ACQUIRE) && __atomic_exchange_n(&g_motion_changed, 0u, __ATOMIC_ACQUIRE))
        application_android_system_settings_motion();
}

}
