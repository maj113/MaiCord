// maicord/core/android/jni.hpp: the activity's VM, per-thread JNIEnvs and class and method lookup.
#include "maicord/core/android/jni.hpp"
#include "maicord/core/android/jni_scope.hpp"
#include "maicord/core/log.hpp"
#include "maicord/sys/android/bionic.hpp"

namespace maicord {
namespace {

JavaVM* g_vm;
jobject g_activity, g_context;
pthread_key_t g_detach_key;

// A thread jni_env attached leaves the VM when it ends: ART aborts the process when an attached thread exits.
void detach_thread(void*) { g_vm->DetachCurrentThread(); }

// The first context of the process (an activity or a service): the VM and the application context, once.
void start(JNIEnv* env, jobject context) noexcept {
    if (g_vm) return;
    env->GetJavaVM(&g_vm);
    pthread_key_create(&g_detach_key, detach_thread);
    jclass type = env->GetObjectClass(context);
    jobject application = env->CallObjectMethod(
        context, env->GetMethodID(type, "getApplicationContext", "()Landroid/content/Context;"));
    g_context = application ? env->NewGlobalRef(application) : nullptr;
    env->DeleteLocalRef(application);
    env->DeleteLocalRef(type);
}

} // namespace

// The activity is our own global reference: NativeActivity deletes its reference when the activity is destroyed, and
// the client outlives it (the last activity stays the activity until the next one replaces it).
void jni_initialize(ANativeActivity* activity) noexcept {
    JNIEnv* env = activity->env;
    const jobject previous = g_activity;
    __atomic_store_n(&g_activity, env->NewGlobalRef(activity->clazz), __ATOMIC_RELEASE);
    if (previous) env->DeleteGlobalRef(previous);
    start(env, activity->clazz);
}

void jni_initialize_context(JNIEnv* env, jobject context) noexcept { start(env, context); }

jobject jni_activity() noexcept { return __atomic_load_n(&g_activity, __ATOMIC_ACQUIRE); }

jobject jni_context() noexcept { return g_context; }

JNIEnv* jni_env() noexcept {
    if (!g_vm) return nullptr;
    JNIEnv* env = nullptr;
    if (g_vm->GetEnv(reinterpret_cast<void**>(&env), kJniVersion16) == kJniOk) return env;
    if (g_vm->AttachCurrentThread(&env, nullptr) != kJniOk) return nullptr;
    // Any non-null value makes the key's destructor run when the thread ends.
    pthread_setspecific(g_detach_key, env);
    return env;
}

bool jni_exception_clear(JNIEnv* env) noexcept {
    if (!env->ExceptionCheck()) return false;
    env->ExceptionClear();
    return true;
}

jclass jni_class(JNIEnv* env, const char* name) noexcept {
    jclass local = env->FindClass(name);
    if (!local) {
        env->ExceptionClear();
        log_write(LogLevel::warning, "jni", name);
        return nullptr;
    }
    jclass global = static_cast<jclass>(env->NewGlobalRef(local));
    env->DeleteLocalRef(local);
    return global;
}

bool jni_methods(JNIEnv* env, jclass type, const JniMethod* methods, u32 count, jmethodID* out) noexcept {
    for (u32 index = 0; index < count; ++index) {
        const JniMethod& method = methods[index];
        out[index] = method.is_static ? env->GetStaticMethodID(type, method.name, method.signature)
                                      : env->GetMethodID(type, method.name, method.signature);
        if (!out[index]) {
            env->ExceptionClear();
            log_write(LogLevel::warning, "jni", method.name);
            return false;
        }
    }
    return true;
}

jobject jni_system_service(JniScope& jni, const char* name) noexcept {
    return jni.call<jobject>(jni_context(), "android/content/Context", "getSystemService",
                             "(Ljava/lang/String;)Ljava/lang/Object;", jni.text(name));
}

jclass jni_app_class(JniScope& jni, const char* name) noexcept {
    jobject loader = jni.call<jobject>(jni_context(), "android/content/Context", "getClassLoader",
                                       "()Ljava/lang/ClassLoader;");
    return jni.call<jclass>(loader, "java/lang/ClassLoader", "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;",
                            jni.text(name));
}

jobject jni_own_intent(JniScope& jni, const char* component) noexcept {
    constexpr const char* kIntent = "android/content/Intent";
    jobject intent = jni.make(kIntent, "()V");
    jni.call<jobject>(intent, kIntent, "setClassName", "(Landroid/content/Context;Ljava/lang/String;)Landroid/content/Intent;",
                      jni_context(), jni.text(component));
    return intent;
}

jobject jni_pending_intent(JniScope& jni, const char* kind, jobject intent, jint flags) noexcept {
    return intent ? jni.call_static("android/app/PendingIntent", kind,
                                    "(Landroid/content/Context;ILandroid/content/Intent;I)Landroid/app/PendingIntent;",
                                    jni_context(), 0, intent, flags)
                  : nullptr;
}

bool jni_start_activity(JniScope& jni, jobject intent, jint request) noexcept {
    const jobject activity = intent ? jni_activity() : nullptr;
    if (request < 0)
        jni.call<void>(activity, "android/app/Activity", "startActivity", "(Landroid/content/Intent;)V", intent);
    else
        jni.call<void>(activity, "android/app/Activity", "startActivityForResult", "(Landroid/content/Intent;I)V", intent,
                       request);
    return activity && jni.ok();
}

jobject jni_notification_builder(JniScope& jni, const char* channel, jint icon) noexcept {
    constexpr const char* kBuilder = "android/app/Notification$Builder";
    jobject builder = jni.make(kBuilder, "(Landroid/content/Context;Ljava/lang/String;)V", jni_context(), jni.text(channel));
    jni.call<jobject>(builder, kBuilder, "setSmallIcon", "(I)Landroid/app/Notification$Builder;", icon);
    return builder;
}

jint jni_notification_icon(JniScope& jni) noexcept {
    jobject resources = jni.call<jobject>(jni_context(), "android/content/Context", "getResources",
                                          "()Landroid/content/res/Resources;");
    return jni.call<jint>(resources, "android/content/res/Resources", "getIdentifier",
                          "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)I", jni.text("notification"),
                          jni.text("drawable"), jni.text("io.github.maj113.MaiCord"));
}

void jni_create_channel(JniScope& jni, jobject manager, const char* id, const char* name, jint importance,
                        bool ringing) noexcept {
    constexpr char kChannel[] = "android/app/NotificationChannel";
    jobject channel = jni.make(kChannel, "(Ljava/lang/String;Ljava/lang/CharSequence;I)V", jni.text(id), jni.text(name),
                               importance);
    if (ringing) {
        constexpr char kAttributes[] = "android/media/AudioAttributes$Builder";
        // AudioAttributes.USAGE_NOTIFICATION_RINGTONE and RingtoneManager.TYPE_RINGTONE.
        constexpr jint kUsageRingtone = 6, kRingtoneType = 1;
        jobject attributes = jni.make(kAttributes, "()V");
        jni.call<jobject>(attributes, kAttributes, "setUsage", "(I)Landroid/media/AudioAttributes$Builder;",
                          kUsageRingtone);
        jni.call<void>(channel, kChannel, "setSound", "(Landroid/net/Uri;Landroid/media/AudioAttributes;)V",
                       jni.call_static("android/media/RingtoneManager", "getDefaultUri", "(I)Landroid/net/Uri;",
                                       kRingtoneType),
                       jni.call<jobject>(attributes, kAttributes, "build", "()Landroid/media/AudioAttributes;"));
    }
    jni.call<void>(manager, "android/app/NotificationManager", "createNotificationChannel",
                   "(Landroid/app/NotificationChannel;)V", channel);
}

jobject jni_file_bitmap(JniScope& jni, jstring uri) noexcept {
    jobject parsed = jni.call_static("android/net/Uri", "parse", "(Ljava/lang/String;)Landroid/net/Uri;", uri);
    jobject path = jni.call<jobject>(parsed, "android/net/Uri", "getPath", "()Ljava/lang/String;");
    return path ? jni.call_static("android/graphics/BitmapFactory", "decodeFile",
                                  "(Ljava/lang/String;)Landroid/graphics/Bitmap;", path)
                : nullptr;
}

jobject jni_argb_bitmap(JniScope& jni, i32 width, i32 height, const u32* pixels) noexcept {
    constexpr char kConfig[] = "android/graphics/Bitmap$Config";
    const jclass config_type = jni.type(kConfig);
    const jfieldID field =
        config_type ? jni.env->GetStaticFieldID(config_type, "ARGB_8888", "Landroid/graphics/Bitmap$Config;") : nullptr;
    const jobject config = field ? jni.env->GetStaticObjectField(config_type, field) : nullptr;
    if (!config) return nullptr;
    if (!pixels)
        return jni.call_static("android/graphics/Bitmap", "createBitmap",
                               "(IILandroid/graphics/Bitmap$Config;)Landroid/graphics/Bitmap;", width, height, config);
    const jintArray colors = jni.env->NewIntArray(width * height);
    if (!colors) return nullptr;
    jni.env->SetIntArrayRegion(colors, 0, width * height, reinterpret_cast<const jint*>(pixels));
    return jni.call_static("android/graphics/Bitmap", "createBitmap",
                           "([IIILandroid/graphics/Bitmap$Config;)Landroid/graphics/Bitmap;", colors, width, height,
                           config);
}

jobject jni_initials_bitmap(JniScope& jni, jstring text, u32 characters) noexcept {
    constexpr i32 kExtent = 128;
    jobject bitmap = text ? jni_argb_bitmap(jni, kExtent, kExtent, nullptr) : nullptr;
    jobject canvas = bitmap ? jni.make("android/graphics/Canvas", "(Landroid/graphics/Bitmap;)V", bitmap) : nullptr;
    if (!canvas) return nullptr;
    constexpr jint kBlurple = static_cast<jint>(0xFF5865F2u), kWhite = static_cast<jint>(0xFFFFFFFFu);
    constexpr jint kAntiAlias = 1; // Paint.ANTI_ALIAS_FLAG
    constexpr char kPaint[] = "android/graphics/Paint";
    jni.call<void>(canvas, "android/graphics/Canvas", "drawColor", "(I)V", kBlurple);
    jobject paint = jni.make(kPaint, "(I)V", kAntiAlias);
    jni.call<void>(paint, kPaint, "setColor", "(I)V", kWhite);
    // Floats travel as doubles through JNI's variable arguments.
    jni.call<void>(paint, kPaint, "setTextSize", "(F)V", characters > 2 ? 40.0 : 48.0);
    jni.call<void>(paint, kPaint, "setFakeBoldText", "(Z)V", static_cast<jboolean>(1));
    const jfloat width = jni.call<jfloat>(paint, kPaint, "measureText", "(Ljava/lang/String;)F", text);
    const jfloat ascent = jni.call<jfloat>(paint, kPaint, "ascent", "()F"),
                 descent = jni.call<jfloat>(paint, kPaint, "descent", "()F");
    jni.call<void>(canvas, "android/graphics/Canvas", "drawText", "(Ljava/lang/String;FFLandroid/graphics/Paint;)V",
                   text, static_cast<jdouble>(kExtent * .5f - width * .5f),
                   static_cast<jdouble>(kExtent * .5f - (ascent + descent) * .5f), paint);
    return jni.ok() ? bitmap : nullptr;
}

jobject jni_person(JniScope& jni, jobject name, jobject bitmap, bool important) noexcept {
    constexpr char kBuilder[] = "android/app/Person$Builder";
    jobject builder = jni.make(kBuilder, "()V");
    jni.call<jobject>(builder, kBuilder, "setName", "(Ljava/lang/CharSequence;)Landroid/app/Person$Builder;", name);
    if (important)
        jni.call<jobject>(builder, kBuilder, "setImportant", "(Z)Landroid/app/Person$Builder;",
                          static_cast<jboolean>(1));
    jobject icon = bitmap ? jni.call_static("android/graphics/drawable/Icon", "createWithBitmap",
                                            "(Landroid/graphics/Bitmap;)Landroid/graphics/drawable/Icon;", bitmap)
                          : nullptr;
    if (icon)
        jni.call<jobject>(builder, kBuilder, "setIcon", "(Landroid/graphics/drawable/Icon;)Landroid/app/Person$Builder;",
                          icon);
    return jni.call<jobject>(builder, kBuilder, "build", "()Landroid/app/Person;");
}

} // namespace maicord
