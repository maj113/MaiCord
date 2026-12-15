// The system calls of the Android install (install.hpp) through JNI: the signer of the installed app, the permission to
// install apps, the PackageInstaller session that takes the staged APK and the notification of a ready update. Nothing
// of it is in the Java adapter: the APK goes into the session through the descriptor that holds the verified file, and
// the status intents come to MainActivity, whose onOpen hands them to the route (share.cpp).
#include "install.hpp"
#include "maicord/app/update/log.hpp"
#include "maicord/core/android/jni_scope.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/os/file.hpp"
#include "maicord/platform/crypto/hash_stream.hpp"

namespace maicord {
namespace {

constexpr const char *kContext = "android/content/Context", *kIntent = "android/content/Intent";
constexpr char kManager[] = "android/content/pm/PackageManager",
               kInstaller[] = "android/content/pm/PackageInstaller",
               kParams[] = "android/content/pm/PackageInstaller$SessionParams",
               kSession[] = "android/content/pm/PackageInstaller$Session", kDescriptor[] = "android/os/ParcelFileDescriptor",
               kSigning[] = "android/content/pm/SigningInfo";
constexpr char kPackage[] = "io.github.maj113.MaiCord", kActivity[] = "io.github.maj113.MaiCord.MainActivity";
// PackageManager.GET_SIGNING_CERTIFICATES; SessionParams.MODE_FULL_INSTALL and USER_ACTION_NOT_REQUIRED (the user chose
// Install update; the system still asks when its rules say so); PendingIntent.FLAG_MUTABLE | FLAG_UPDATE_CURRENT (the
// installer adds the status to the intent).
constexpr jint kSigningCertificates = 0x08000000, kFullInstall = 1, kUserActionNotRequired = 2,
               kMutableIntent = 0x02000000 | 0x08000000;

jobject package_manager(JniScope& jni) noexcept {
    return jni.call<jobject>(jni_activity(), kContext, "getPackageManager", "()Landroid/content/pm/PackageManager;");
}

}

bool update_android_signed_by(const u8 (&certificate_sha256)[32]) noexcept {
    JniScope jni;
    jobject info = jni.call<jobject>(package_manager(jni), kManager, "getPackageInfo",
                                     "(Ljava/lang/String;I)Landroid/content/pm/PackageInfo;", jni.text(kPackage),
                                     kSigningCertificates);
    const jfieldID field = info ? jni.env->GetFieldID(jni.env->GetObjectClass(info), "signingInfo",
                                                      "Landroid/content/pm/SigningInfo;")
                                : nullptr;
    jobject signing = field && jni.ok() ? jni.env->GetObjectField(info, field) : nullptr;
    // One signer (a rotated key's lineage is still one), whose certificate is the release's.
    auto* signers = signing && !jni.call<jboolean>(signing, kSigning, "hasMultipleSigners", "()Z")
                        ? static_cast<jobjectArray>(jni.call<jobject>(signing, kSigning, "getApkContentsSigners",
                                                                      "()[Landroid/content/pm/Signature;"))
                        : nullptr;
    jobject signer = signers && jni.ok() && jni.env->GetArrayLength(signers) == 1 ? jni.env->GetObjectArrayElement(signers, 0)
                                                                                 : nullptr;
    auto* certificate = static_cast<jbyteArray>(jni.call<jobject>(signer, "android/content/pm/Signature", "toByteArray", "()[B"));
    const jsize bytes = certificate && jni.ok() ? jni.env->GetArrayLength(certificate) : 0;
    jbyte* data = bytes > 0 ? jni.env->GetByteArrayElements(certificate, nullptr) : nullptr;
    if (!data) return false;
    u8 digest[32]{};
    HashStream hash = nullptr;
    i32 native = hash_stream_begin(&hash, HashAlgorithm::sha256);
    if (native >= 0 && (native = hash_stream_update(hash, data, static_cast<u32>(bytes))) >= 0)
        native = hash_stream_finish(hash, digest, 32);
    if (hash) hash_stream_destroy(hash);
    jni.env->ReleaseByteArrayElements(certificate, data, kJniAbort);
    return native >= 0 && bytes_equal(digest, certificate_sha256, 32);
}

bool update_android_can_install() noexcept {
    JniScope jni;
    return jni.call<jboolean>(package_manager(jni), kManager, "canRequestPackageInstalls", "()Z") && jni.ok();
}

bool update_android_ask_permission() noexcept {
    JniScope jni;
    jobject uri = jni.call_static("android/net/Uri", "parse", "(Ljava/lang/String;)Landroid/net/Uri;",
                                  jni.text("package:io.github.maj113.MaiCord"));
    jobject intent = jni.make(kIntent, "(Ljava/lang/String;Landroid/net/Uri;)V",
                              jni.text("android.settings.MANAGE_UNKNOWN_APP_SOURCES"), uri);
    const bool asked = jni_start_activity(jni, intent, kUpdateInstallPermissionRequest);
    UpdateLog("install_permission").field("asked", asked).write(asked ? LogLevel::info : LogLevel::warning);
    return asked;
}

bool update_android_write(const UpdatePackage& staged) noexcept {
    JniScope jni;
    jobject installer = jni.call<jobject>(package_manager(jni), kManager, "getPackageInstaller",
                                          "()Landroid/content/pm/PackageInstaller;");
    jobject params = installer ? jni.make(kParams, "(I)V", kFullInstall) : nullptr;
    jni.call<void>(params, kParams, "setAppPackageName", "(Ljava/lang/String;)V", jni.text(kPackage));
    jni.call<void>(params, kParams, "setSize", "(J)V", static_cast<jlong>(staged.bytes));
    jni.call<void>(params, kParams, "setRequireUserAction", "(I)V", kUserActionNotRequired);
    const jint id = params ? jni.call<jint>(installer, kInstaller, "createSession",
                                            "(Landroid/content/pm/PackageInstaller$SessionParams;)I", params)
                           : 0;
    jobject session = jni.ok() ? jni.call<jobject>(installer, kInstaller, "openSession",
                                                   "(I)Landroid/content/pm/PackageInstaller$Session;", id)
                               : nullptr;
    // The APK from its start, read through the descriptor that holds the file update_package_extract verified (a
    // FileHandle is its descriptor + 1, src/os/linux/file.cpp), into the session's stream (Session.write with a
    // descriptor is the shell's and the system's alone). The input stream closes its duplicate of the descriptor.
    const bool rewound = session && file_seek(staged.file, 0);
    jobject descriptor = rewound ? jni.call_static(kDescriptor, "fromFd", "(I)Landroid/os/ParcelFileDescriptor;",
                                                   static_cast<jint>(reinterpret_cast<u64>(staged.file) - 1))
                                 : nullptr;
    jobject input = descriptor ? jni.make("android/os/ParcelFileDescriptor$AutoCloseInputStream",
                                          "(Landroid/os/ParcelFileDescriptor;)V", descriptor)
                               : nullptr;
    jobject output = input ? jni.call<jobject>(session, kSession, "openWrite", "(Ljava/lang/String;JJ)Ljava/io/OutputStream;",
                                               jni.text("base.apk"), static_cast<jlong>(0), static_cast<jlong>(staged.bytes))
                           : nullptr;
    jclass utils = nullptr;
    const jmethodID copy = output ? jni.method("android/os/FileUtils", "copy", "(Ljava/io/InputStream;Ljava/io/OutputStream;)J",
                                               &utils, true)
                                  : nullptr;
    const jlong copied = copy ? jni.env->CallStaticLongMethod(utils, copy, input, output) : 0;
    jni.call<void>(copied == static_cast<jlong>(staged.bytes) ? session : nullptr, kSession, "fsync",
                   "(Ljava/io/OutputStream;)V", output);
    jni.call<void>(output, "java/io/OutputStream", "close", "()V");
    jni.call<void>(input, "java/io/InputStream", "close", "()V");
    // MainActivity receives the status intents (onNewIntent, onOpen).
    jobject receiver = copied == static_cast<jlong>(staged.bytes) && jni.ok() ? jni_own_intent(jni, kActivity) : nullptr;
    jni.call<jobject>(receiver, kIntent, "setAction", "(Ljava/lang/String;)Landroid/content/Intent;",
                      jni.text(kUpdateInstallStatusAction));
    jobject pending = jni_pending_intent(jni, "getActivity", receiver, kMutableIntent);
    jobject sender = jni.call<jobject>(pending, "android/app/PendingIntent", "getIntentSender", "()Landroid/content/IntentSender;");
    jni.call<void>(sender ? session : nullptr, kSession, "commit", "(Landroid/content/IntentSender;)V", sender);
    const bool committed = sender && jni.ok();
    if (committed) {
        jni.call<void>(session, kSession, "close", "()V");
    } else if (jni.env) {
        // A failed step left its exception: it goes to the log (System.err), then the session goes.
        if (jni.env->ExceptionCheck()) jni.env->ExceptionDescribe();
        jni_exception_clear(jni.env);
        if (id) jni.call<void>(installer, kInstaller, "abandonSession", "(I)V", id);
    }
    UpdateLog("install_session").field("version", staged.version).field("bytes", staged.bytes).field("committed", committed)
        .write(committed ? LogLevel::info : LogLevel::warning);
    return committed;
}

i32 update_android_status(jobject intent) noexcept {
    JniScope jni;
    // PackageInstaller.EXTRA_STATUS (STATUS_FAILURE when it is missing) and the package manager's own code.
    const jint status = jni.call<jint>(intent, kIntent, "getIntExtra", "(Ljava/lang/String;I)I",
                                       jni.text("android.content.pm.extra.STATUS"), static_cast<jint>(1));
    const jint legacy = jni.call<jint>(intent, kIntent, "getIntExtra", "(Ljava/lang/String;I)I",
                                       jni.text("android.content.pm.extra.LEGACY_STATUS"), static_cast<jint>(0));
    const i32 result = jni.ok() ? status : 1;
    // The package manager's INSTALL_FAILED_* code (negative) names the reason of a failure.
    UpdateLog("install_status").field("pending", result == kInstallStatusPendingUserAction)
        .field("status", result < 0 ? 0u : static_cast<u32>(result)).field("failed_code", legacy < 0 ? static_cast<u32>(-legacy) : 0u)
        .write(result > kInstallStatusSuccess ? LogLevel::warning : LogLevel::info);
    return result;
}

bool update_android_confirm(jobject intent) noexcept {
    JniScope jni;
    jobject confirm = jni.call<jobject>(intent, kIntent, "getParcelableExtra",
                                        "(Ljava/lang/String;)Landroid/os/Parcelable;", jni.text("android.intent.extra.INTENT"));
    return jni_start_activity(jni, confirm);
}

void update_android_notify(Utf8View text) noexcept {
    constexpr char kNotifications[] = "android/app/NotificationManager";
    constexpr const char* kBuilder = "android/app/Notification$Builder";
    JniScope jni;
    jobject manager = jni_system_service(jni, "notification");
    if (!text.bytes) {
        jni.call<void>(manager, kNotifications, "cancel", "(Ljava/lang/String;I)V", jni.text("update"), 1);
        return;
    }
    char body[128];
    if (text.bytes >= sizeof(body)) return;
    copy_bytes(body, text.data, text.bytes);
    body[text.bytes] = 0;
    // A quiet channel of its own (IMPORTANCE_LOW), so that the user can turn it off alone.
    jni_create_channel(jni, manager, "updates", "Updates", 2);
    // The mark as the small icon; the tap is Install update (FLAG_IMMUTABLE | FLAG_UPDATE_CURRENT).
    const jint icon = jni_notification_icon(jni);
    jobject intent = icon && jni.ok() ? jni_own_intent(jni, kActivity) : nullptr;
    jni.call<jobject>(intent, kIntent, "setAction", "(Ljava/lang/String;)Landroid/content/Intent;", jni.text(kUpdateInstallAction));
    jobject tap = jni_pending_intent(jni, "getActivity", intent, 0x04000000 | 0x08000000);
    jobject builder = tap ? jni_notification_builder(jni, "updates", icon) : nullptr;
    jni.call<jobject>(builder, kBuilder, "setContentTitle", "(Ljava/lang/CharSequence;)Landroid/app/Notification$Builder;",
                      jni.text("Update ready to install"));
    jni.call<jobject>(builder, kBuilder, "setContentText", "(Ljava/lang/CharSequence;)Landroid/app/Notification$Builder;",
                      jni.text(body));
    jni.call<jobject>(builder, kBuilder, "setContentIntent", "(Landroid/app/PendingIntent;)Landroid/app/Notification$Builder;", tap);
    jni.call<jobject>(builder, kBuilder, "setAutoCancel", "(Z)Landroid/app/Notification$Builder;", static_cast<jboolean>(1));
    jobject notification = jni.call<jobject>(builder, kBuilder, "build", "()Landroid/app/Notification;");
    jni.call<void>(notification ? manager : nullptr, kNotifications, "notify", "(Ljava/lang/String;ILandroid/app/Notification;)V",
                   jni.text("update"), static_cast<jint>(1), notification);
}

}
