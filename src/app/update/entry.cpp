#include "updates.hpp"
#include "maicord/app/update/log.hpp"
#if !defined(_WIN32) && !defined(__ANDROID__)
#include "maicord/app/update/portable.hpp"
#include "maicord/core/data_path.hpp"
#include "maicord/platform/desktop/integration.hpp"
#include "maicord/sys/linux/process.hpp"
#endif
#if defined(__ANDROID__)
#include "android/install.hpp"
#endif

// Build inputs (rules/client.txt: MAICORD_UPDATE_REPOSITORY, MAICORD_UPDATE_PUBLIC_KEY). Only this unit sees
// them, so changing them rebuilds one file. The installed version and the commit change with every commit: they are
// not compiled in but written into the linked image (kBuildIdentity), so a new commit relinks nothing.

namespace maicord::app_detail {
namespace {
constexpr char repository[] = MAICORD_UPDATE_REPOSITORY;
constexpr char public_key[] = MAICORD_UPDATE_PUBLIC_KEY;
static_assert((sizeof(repository) == 1) == (sizeof(public_key) == 1),
    "Set both MAICORD_UPDATE_REPOSITORY and MAICORD_UPDATE_PUBLIC_KEY, or neither.");
static_assert(sizeof(public_key) == 1 || sizeof(public_key) == 131, "MAICORD_UPDATE_PUBLIC_KEY is 130 hex digits.");
// The installed version (update_version_number) and the source commit (40 hex digits, zero bytes without one), written
// after the marker by the build's =stamp_identity step once the image is linked. The code reads them through an opaque pointer,
// so no use of them is folded at compile or link time. An image the stamp has not reached has version 0: its updater
// is off (update_service_config refuses version 0).
// The stamp writes the whole commit (rules/client.txt identity_commit, 40 digits): a shorter field let it overwrite the
// constant the linker placed next. The Updates page shows the commit's first kApplicationUpdatesCommitChars digits.
constexpr u32 kBuildIdentityCommitBytes = 40;
struct BuildIdentity {
    char marker[24];
    u64 version;
    char commit[kBuildIdentityCommitBytes];
};
static_assert(sizeof(BuildIdentity) == 24 + sizeof(u64) + kBuildIdentityCommitBytes,
              "=stamp_identity writes the version and 40 commit bytes after the 24-byte marker");
static_assert(kApplicationUpdatesCommitChars <= kBuildIdentityCommitBytes);
constexpr BuildIdentity kBuildIdentity{"MaiCord build identity:", 0, {}};
const BuildIdentity& build_identity() noexcept {
    const BuildIdentity* identity = &kBuildIdentity;
    __asm__("" : "+r"(identity));
    return *identity;
}
#if !defined(_WIN32) && !defined(__ANDROID__)
// Whether the release channels carry the Linux packages (the Linux manifests of maicord_release.py linux): the build
// option MAICORD_LINUX_UPDATES_PUBLISHED, which the release workflow sets from its MAICORD_LINUX_RELEASES variable. A
// build that is not told so never stages anything, so no Linux install replaces itself with a package nobody signed
// for it; update_portable_gate then enables the tarball install (its marker) and the AppImage ($APPIMAGE), no other.
constexpr bool kLinuxUpdatesPublished = MAICORD_LINUX_UPDATES_PUBLISHED != 0;
#endif
#if defined(__ANDROID__)
// The SHA-256 of the release key's certificate (MAICORD_UPDATE_ANDROID_CERTIFICATE), empty when the build has none.
constexpr char release_certificate[] = MAICORD_UPDATE_ANDROID_CERTIFICATE;
static_assert(sizeof(release_certificate) == 1 || sizeof(release_certificate) == 65,
    "MAICORD_UPDATE_ANDROID_CERTIFICATE is 64 hex digits.");
struct Certificate {
    u8 sha256[32];
};
constexpr Certificate release_certificate_digest() noexcept {
    Certificate digest{};
    const auto nibble = [](char c) { return static_cast<u8>(c <= '9' ? c - '0' : c - 'a' + 10); };
    for (u32 i = 0; sizeof(release_certificate) == 65 && i < 32; ++i)
        digest.sha256[i] = static_cast<u8>(nibble(release_certificate[2 * i]) << 4 | nibble(release_certificate[2 * i + 1]));
    return digest;
}
constexpr Certificate kReleaseCertificate = release_certificate_digest();
#endif
}

UpdateServiceConfig application_update_build_config() noexcept {
    g_update_log_sink = log_write;
    UpdateServiceConfig config{};
    const u64 installed_version = build_identity().version;
    if (!update_service_config({repository, sizeof(repository) - 1}, {public_key, sizeof(public_key) - 1}, installed_version, &config))
        update_service_config({}, {}, installed_version, &config);
#if defined(__ANDROID__)
    // Only an APK that the release key signed installs the releases: Android refuses an update from another signer,
    // so a debug build (or one signed by any other key) does not check, and its Updates page says why.
    config.configured = config.configured && sizeof(release_certificate) == 65 &&
                        update_android_signed_by(kReleaseCertificate.sha256);
#elif !defined(_WIN32)
    // Only the tarball install (the .maicord-portable marker beside the real executable, in a directory this user can
    // write) and an AppImage ($APPIMAGE, the file the runtime started, in such a directory) may replace their own files; a
    // package manager owns every other install (packaging/README.md). The feeds carry the glibc packages only: a musl image
    // would be replaced by a program its loader cannot start.
    if (config.configured) {
        wchar_t executable[4096], image[4096];
        const u32 count = executable_path(executable, 4096);
        update_portable_gate(&config, kLinuxUpdatesPublished && !process_libc_is_musl() && count && count < 4096,
                             {executable, count}, {image, desktop_appimage_path(image, 4096)});
    }
#endif
    return config;
}

Utf8View application_update_build_commit() noexcept {
    const BuildIdentity& identity = build_identity();
    return {identity.commit, identity.commit[0] ? kApplicationUpdatesCommitChars : 0u};
}
u32 application_update_build_version_text(Slice<char> output) noexcept {
    return update_build_version_text(build_identity().version, application_update_build_commit(), output);
}

const char* application_update_install_kind() noexcept {
#if defined(_WIN32)
    return "portable";
#elif defined(__ANDROID__)
    return "package";
#else
    wchar_t path[4096];
    if (desktop_appimage_path(path, 4096)) return "appimage";
    const u32 count = executable_path(path, 4096);
    return count && count < 4096 && update_portable_install({path, count}) ? "portable" : "package";
#endif
}

}
