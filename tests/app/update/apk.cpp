// Android's update package and install (src/app/update/android/package.cpp, install.hpp), on every host: the APK's
// name in the feed, the zstd frame of a signed APK verified and unpacked into the stage (and refused when it is not
// the release's), and the steps of the install through the package installer.
#include "../../../src/app/update/android/install.hpp"
#include "../../support/test_check.hpp"
#include "maicord/app/update/package.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/win32_kernel.hpp"
#include "maicord/os/file.hpp"
#include "maicord/platform/crypto/hash_stream.hpp"

namespace {
using namespace maicord;

// The fixture APK: a local file header, a body, the APK signing block's magic, a central directory and its end record
// (no comment), as apksigner lays out an APK.
constexpr u32 kApkBytes = 408, kCentral = 340, kCentralBytes = 46;
void fixture_apk(u8* apk) noexcept {
    constexpr char kBody[] = "MaiCord APK fixture: lib/arm64-v8a/libmaicord.so stored; ";
    clear_bytes(apk, kApkBytes);
    copy_bytes(apk, "PK\x03\x04", 4);
    for (u32 i = 0; i < 320; ++i) apk[4 + i] = static_cast<u8>(kBody[i % (sizeof(kBody) - 1)]);
    copy_bytes(apk + 324, "APK Sig Block 42", 16);
    copy_bytes(apk + kCentral, "PK\x01\x02", 4);
    u8* end = apk + kCentral + kCentralBytes;
    copy_bytes(end, "PK\x05\x06", 4);
    end[12] = kCentralBytes;
    end[16] = kCentral & 0xff;
    end[17] = kCentral >> 8;
}
// The fixture APK as the release packs it: Python's compression.zstd at level 19 with the checksum on, one frame of a
// single segment that declares its content size.
constexpr u8 kFrame[]{
    0x28, 0xb5, 0x2f, 0xfd, 0x64, 0x98, 0x00, 0x2d, 0x03, 0x00, 0x92, 0xc5, 0x14, 0x18, 0x60, 0x79, 0x03, 0xfc, 0xa8, 0x7a,
    0xa0, 0x42, 0x19, 0xf1, 0xae, 0x17, 0xfa, 0x33, 0xfd, 0xff, 0x41, 0x58, 0x08, 0x00, 0xc9, 0xac, 0xed, 0x14, 0xbb, 0xbb,
    0x70, 0x32, 0x88, 0x21, 0xca, 0x05, 0x60, 0x94, 0x48, 0xc2, 0x59, 0xe5, 0xf5, 0x61, 0xac, 0x25, 0x6e, 0xa8, 0xf5, 0xce,
    0x6d, 0xec, 0x9b, 0x41, 0xdf, 0xab, 0x9e, 0x1a, 0xd5, 0xf5, 0x98, 0x8b, 0x57, 0x24, 0x8a, 0xf6, 0xf3, 0xa0, 0xba, 0x32,
    0x63, 0x7d, 0xc7, 0x7d, 0x7d, 0x71, 0x94, 0x0e, 0xd3, 0x77, 0xa8, 0x67, 0x24, 0x04, 0x51, 0x06, 0x05, 0x00, 0x00, 0x08,
    0x97, 0x20, 0xbd, 0xb0, 0x3e, 0x2d, 0xd0, 0x04, 0x5c, 0x55, 0x50, 0x2f, 0x38, 0x3f, 0x0c};

// A frame of one raw block of `content` (256 to 1023 bytes, no checksum): with its content size, or without it (a
// 1 KiB window instead).
u32 raw_frame(const u8* content, u32 bytes, bool sized, u8* out) noexcept {
    u32 at = 0;
    copy_bytes(out, "\x28\xb5\x2f\xfd", 4);
    at = 4;
    if (sized) {
        out[at++] = 0x60; // a 2-byte content size, single segment
        out[at++] = static_cast<u8>((bytes - 256) & 0xff);
        out[at++] = static_cast<u8>((bytes - 256) >> 8);
    } else {
        out[at++] = 0x00;
        out[at++] = 0x00; // window 1 KiB
    }
    const u32 block = bytes << 3 | 1; // the last block, raw
    out[at++] = static_cast<u8>(block);
    out[at++] = static_cast<u8>(block >> 8);
    out[at++] = static_cast<u8>(block >> 16);
    copy_bytes(out + at, content, bytes);
    return at + bytes;
}

bool sha256(const u8* data, u32 bytes, u8* digest) noexcept {
    HashStream hash = nullptr;
    bool ok = hash_stream_begin(&hash, HashAlgorithm::sha256) >= 0 && hash_stream_update(hash, data, bytes) >= 0 &&
              hash_stream_finish(hash, digest, 32) >= 0;
    if (hash) hash_stream_destroy(hash);
    return ok;
}

struct Paths {
    wchar_t base[600], frame[620], stage[620];
    u32 frame_count, stage_count;
};
u32 with_suffix(wchar_t* out, const wchar_t* base, const wchar_t* suffix) noexcept {
    u32 n = 0;
    for (; base[n]; ++n) out[n] = base[n];
    for (u32 i = 0;; ++i) {
        out[n] = suffix[i];
        if (!suffix[i]) return n;
        ++n;
    }
}
bool make_paths(Paths* paths) noexcept {
    wchar_t directory[512]{};
    const DWORD count = GetTempPathW(512, directory);
    if (!count || count >= 512 || !GetTempFileNameW(directory, L"MUK", 0, paths->base)) return false;
    paths->frame_count = with_suffix(paths->frame, paths->base, L".zst");
    paths->stage_count = with_suffix(paths->stage, paths->base, L".apk");
    return true;
}
bool write_file(const wchar_t* path, const u8* data, u32 bytes) noexcept {
    const HANDLE file = file_open(path, {FileAccess::write, FileCreate::create_always, 0, 0});
    if (file == INVALID_HANDLE_VALUE) return false;
    u32 wrote = 0;
    const bool ok = file_write(file, data, bytes, &wrote) && wrote == bytes;
    return file_close(file) && ok;
}

// The frame through the updater's path: written as the download, verified against a manifest of its size and SHA-256,
// then unpacked into the stage. tamper changes the verified digest the package reader receives.
UpdatePackageResult unpack(const Paths& paths, const u8* frame, u32 bytes, UpdatePackage* package, bool tamper = false) noexcept {
    UpdateManifest manifest{};
    manifest.version = update_version_number(0, 9, 1, 0);
    manifest.artifact_bytes = bytes;
    UpdateArtifact artifact{};
    UpdatePackageResult result{};
    result.error = UpdatePackageError::invalid_input;
    if (!write_file(paths.frame, frame, bytes) || !sha256(frame, bytes, manifest.artifact_sha256) ||
        !update_artifact_verify({paths.frame, paths.frame_count}, manifest, &artifact).ok())
        return result;
    if (tamper) artifact.sha256[0] ^= 1;
    result = update_package_extract(artifact, {paths.stage, paths.stage_count}, package);
    update_artifact_release(&artifact);
    return result;
}
bool staged(const Paths& paths) noexcept { return file_path_kind(paths.stage, nullptr); }

void name_cases() noexcept {
    char name[kUpdateArtifactNameCapacity];
    const auto is = [&](u32 bytes, const char* expected) noexcept {
        return bytes == c_string_length(expected) && bytes_equal(name, expected, bytes);
    };
    check(is(update_artifact_name(update_version_number(0, 9, 0, 3), {name, sizeof(name)}),
             "MaiCord-0.9.0-dev.3-android-arm64.apk.zst"),
          "a development build's package is MaiCord-X.Y.Z-dev.N-android-arm64.apk.zst");
    check(is(update_artifact_name(update_version_number(1, 2, 13, 0), {name, sizeof(name)}),
             "MaiCord-1.2.13-android-arm64.apk.zst"),
          "a release's package is MaiCord-X.Y.Z-android-arm64.apk.zst");
    check(!update_artifact_name(9000000, {name, sizeof(name)}), "a version without a sequence number has no package");
    check(!update_artifact_name(update_version_number(0, 9, 0, 3), {name, 20}), "a name that does not fit is not written");
}

void package_cases() noexcept {
    Paths paths{};
    const bool located = make_paths(&paths);
    check(located, "the fixture paths are made");
    if (!located) return;
    u8 apk[kApkBytes], apk_digest[32], frame[2 * sizeof(kFrame) + 1100];
    fixture_apk(apk);
    sha256(apk, kApkBytes, apk_digest);

    UpdatePackage package{};
    auto result = unpack(paths, kFrame, sizeof(kFrame), &package);
    u8 held[kApkBytes + 1]{};
    u32 read = 0;
    check(result.ok() && package.file && package.bytes == kApkBytes && package.version == update_version_number(0, 9, 1, 0) &&
              bytes_equal(package.sha256, apk_digest, 32),
          "the release's frame is unpacked into the stage, with the APK's size and SHA-256");
    check(result.ok() && file_read_at(package.file, 0, held, sizeof(held), &read) && read == kApkBytes &&
              bytes_equal(held, apk, kApkBytes),
          "the stage holds exactly the APK, read through the held descriptor");
    check(update_package_release(&package, true).ok() && !package.file && !staged(paths), "a discarded stage is deleted");

    u32 bytes = raw_frame(apk, kApkBytes, true, frame);
    check(unpack(paths, frame, bytes, &package).ok() && update_package_release(&package, true).ok(),
          "a frame of raw blocks without a checksum is unpacked too");

    result = unpack(paths, kFrame, sizeof(kFrame), &package, true);
    check(result.error == UpdatePackageError::digest && !staged(paths), "bytes other than the verified ones are refused");

    bytes = raw_frame(apk, kApkBytes, false, frame);
    result = unpack(paths, frame, bytes, &package);
    check(result.error == UpdatePackageError::archive && !staged(paths), "a frame that does not declare its size is refused");

    copy_bytes(frame, kFrame, sizeof(kFrame));
    frame[60] ^= 0x10;
    result = unpack(paths, frame, sizeof(kFrame), &package);
    check(result.error == UpdatePackageError::archive && !staged(paths), "a damaged frame is refused");

    copy_bytes(frame + sizeof(kFrame), kFrame, sizeof(kFrame));
    copy_bytes(frame, kFrame, sizeof(kFrame));
    result = unpack(paths, frame, 2 * sizeof(kFrame), &package);
    check(result.error == UpdatePackageError::archive && !staged(paths), "a second frame after the APK is refused");

    result = unpack(paths, kFrame, sizeof(kFrame) - 1, &package);
    check(result.error == UpdatePackageError::archive && !staged(paths), "a cut frame is refused");

    u8 other[kApkBytes];
    copy_bytes(other, apk, kApkBytes);
    other[kCentral - 1] = 'x';
    bytes = raw_frame(other, kApkBytes, true, frame);
    result = unpack(paths, frame, bytes, &package);
    check(result.error == UpdatePackageError::archive && !staged(paths), "a zip without the APK signing block is refused");

    check(write_file(paths.stage, apk, 1), "a stale file is put where the stage goes");
    result = unpack(paths, kFrame, sizeof(kFrame), &package);
    check(result.error == UpdatePackageError::create && !package.file, "an existing file is never adopted as the stage");

    file_remove(paths.stage);
    file_remove(paths.frame);
    file_remove(paths.base);
}

void install_cases() noexcept {
    using P = UpdateInstallPhase;
    using E = UpdateInstallEvent;
    using A = UpdateInstallAction;
    using S = UpdateServiceError;
    const auto is = [](UpdateInstallStep step, P phase, A action, S error) noexcept {
        return step.phase == phase && step.action == action && step.error == error;
    };
    check(is(update_install_step(P::none, E::install, true, 0), P::session, A::write, S::none),
          "with the permission, Install update writes the session");
    check(is(update_install_step(P::none, E::install, false, 0), P::permission, A::ask_permission, S::none),
          "without it, the permission page opens first");
    check(is(update_install_step(P::permission, E::permission, true, 0), P::session, A::write, S::none),
          "a permission given on that page writes the session");
    check(is(update_install_step(P::permission, E::permission, false, 0), P::none, A::none, S::permission),
          "a permission not given ends the install and says so");
    check(is(update_install_step(P::session, E::install, true, 0), P::session, A::none, S::none),
          "a second Install update during an install does nothing");
    check(is(update_install_step(P::session, E::write_failed, true, 0), P::none, A::none, S::install),
          "a session that could not be written ends the install");
    check(is(update_install_step(P::session, E::written, false, 0), P::confirm, A::none, S::none),
          "a committed session waits for the system's answer");
    check(is(update_install_step(P::confirm, E::status, false, kInstallStatusPendingUserAction), P::confirm, A::confirm, S::none),
          "the system's request for the user's confirmation starts it");
    check(is(update_install_step(P::session, E::status, false, kInstallStatusPendingUserAction), P::confirm, A::confirm, S::none),
          "a status that comes before the worker reports the commit is taken");
    check(is(update_install_step(P::confirm, E::written, false, 0), P::confirm, A::none, S::none),
          "the commit's report after the status changes nothing");
    check(is(update_install_step(P::confirm, E::status, false, kInstallStatusSuccess), P::confirm, A::none, S::none),
          "a success waits for the system to replace the app");
    check(is(update_install_step(P::confirm, E::status, false, kInstallStatusAborted), P::none, A::none, S::none),
          "a cancelled confirmation ends the install with no error");
    check(is(update_install_step(P::confirm, E::status, false, kInstallStatusIncompatible), P::none, A::none, S::signer) &&
              is(update_install_step(P::confirm, E::status, false, kInstallStatusConflict), P::none, A::none, S::signer),
          "an APK of another signer is refused as such");
    check(is(update_install_step(P::confirm, E::status, false, 1), P::none, A::none, S::install),
          "any other failure ends the install");
    check(is(update_install_step(P::none, E::status, false, kInstallStatusPendingUserAction), P::none, A::none, S::none),
          "a status with no install going is ignored");
}

} // namespace

MAICORD_TEST_ENTRY(maicord_update_apk_entry) {
    name_cases();
    package_cases();
    install_cases();
    test_exit(g_failures, "update_apk");
}
