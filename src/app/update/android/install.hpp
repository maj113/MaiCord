#pragma once

// The install of a staged update on Android. The package installer replaces the app: MaiCord asks for the user's
// permission to install apps when it does not have it (the system's "Install unknown apps" page), writes the staged
// APK into a PackageInstaller session and commits it; the system answers with a status, and asks the user to confirm
// first when its rules say so. The steps below are pure, so every host tests them (tests/app/update/apk.cpp);
// install.cpp makes the system calls.

#include "maicord/app/update/service.hpp"
#if defined(__ANDROID__)
#include "maicord/sys/android/jni.hpp"
#endif

namespace maicord {

enum class UpdateInstallPhase : u8 {
    none,
    permission, // the system's "Install unknown apps" page is open
    session,
    confirm,    // committed: the system's answer is due (its prompt may be open)
};
enum class UpdateInstallEvent : u8 {
    install,
    permission,   // the user is back from the permission page
    written,      // the session holds the APK and is committed
    write_failed, // the session could not be made, written or committed
    status,       // the session's status (PackageInstaller.EXTRA_STATUS)
};
// PackageInstaller.STATUS_*: the answers the steps tell apart.
inline constexpr i32 kInstallStatusPendingUserAction = -1, kInstallStatusSuccess = 0, kInstallStatusAborted = 3,
                     kInstallStatusConflict = 5, kInstallStatusIncompatible = 7;
enum class UpdateInstallAction : u8 {
    none,
    ask_permission,
    write,
    confirm,        // start the confirmation the status carries
};
struct UpdateInstallStep {
    UpdateInstallPhase phase;
    UpdateInstallAction action;
    // What the update's card says after an install that ended (phase none): nothing after a success or a cancel.
    UpdateServiceError error;
};

// One install at a time. allowed: the app may install apps now (PackageManager.canRequestPackageInstalls). A status may
// come before the worker reports the commit. The system's own refusal of another signer (a debug build and a release
// APK, or the reverse) is `signer`; every other failure is `install`.
constexpr UpdateInstallStep update_install_step(UpdateInstallPhase phase, UpdateInstallEvent event, bool allowed,
                                                i32 status) noexcept {
    using P = UpdateInstallPhase;
    using A = UpdateInstallAction;
    using E = UpdateServiceError;
    const UpdateInstallStep unchanged{phase, A::none, E::none};
    switch (event) {
    case UpdateInstallEvent::install:
        if (phase != P::none) return unchanged;
        return allowed ? UpdateInstallStep{P::session, A::write, E::none} : UpdateInstallStep{P::permission, A::ask_permission, E::none};
    case UpdateInstallEvent::permission:
        if (phase != P::permission) return unchanged;
        return allowed ? UpdateInstallStep{P::session, A::write, E::none} : UpdateInstallStep{P::none, A::none, E::permission};
    case UpdateInstallEvent::written:
        return phase == P::session ? UpdateInstallStep{P::confirm, A::none, E::none} : unchanged;
    case UpdateInstallEvent::write_failed:
        return phase == P::session ? UpdateInstallStep{P::none, A::none, E::install} : unchanged;
    case UpdateInstallEvent::status:
        if (phase != P::session && phase != P::confirm) return unchanged;
        switch (status) {
        case kInstallStatusPendingUserAction: return {P::confirm, A::confirm, E::none};
        // The system replaces the app now and ends this process.
        case kInstallStatusSuccess: return {P::confirm, A::none, E::none};
        case kInstallStatusAborted: return {P::none, A::none, E::none};
        case kInstallStatusConflict:
        case kInstallStatusIncompatible: return {P::none, A::none, E::signer};
        default: return {P::none, A::none, E::install};
        }
    }
    return unchanged;
}

#if defined(__ANDROID__)
// The system calls (install.cpp), on the main thread unless named.
// The installed app is signed by exactly one certificate, and its SHA-256 is `certificate_sha256`.
bool update_android_signed_by(const u8 (&certificate_sha256)[32]) noexcept;
// PackageManager.canRequestPackageInstalls.
bool update_android_can_install() noexcept;
// Opens the system's "Install unknown apps" page for MaiCord, for a result of this request code (entry.cpp). False
// when it could not be opened.
inline constexpr i32 kUpdateInstallPermissionRequest = 6;
bool update_android_ask_permission() noexcept;
// Worker thread: a new session that holds the staged APK, committed with MainActivity as the receiver of its status
// intents. False when a step fails; the session is then abandoned.
bool update_android_write(const UpdatePackage& staged) noexcept;
// The action of the status intents, which MainActivity.onOpen gives to share.cpp's route.
inline constexpr char kUpdateInstallStatusAction[] = "io.github.maj113.MaiCord.INSTALL_STATUS";
// A status intent's status, and the start of the confirmation that a STATUS_PENDING_USER_ACTION intent carries (false
// when it could not be started).
i32 update_android_status(jobject intent) noexcept;
bool update_android_confirm(jobject intent) noexcept;
// The notification of a ready update (`text` under its title), whose tap installs it: an intent of this action to
// MainActivity, which share.cpp's route takes as Install update. Empty text removes the notification.
inline constexpr char kUpdateInstallAction[] = "io.github.maj113.MaiCord.INSTALL_UPDATE";
void update_android_notify(Utf8View text) noexcept;
#endif

}
