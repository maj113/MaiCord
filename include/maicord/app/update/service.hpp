#pragma once

#include "maicord/app/update/acceptance.hpp"
#include "maicord/app/update/changelog.hpp"
#include "maicord/app/update/fetch.hpp"
#include "maicord/app/update/package.hpp"

namespace maicord {

// Application updater: GitHub fetch -> signed manifest -> durable admission
// -> package download -> verified executable staged beside the running one,
// swapped in when the user chooses to install it. Trust comes only from the
// compiled publisher key.
inline constexpr u32 kUpdatePathCapacity = 512;

struct UpdateServiceConfig {
    char repository[kUpdateRepositoryMaximumBytes + 1];
    u32 repository_bytes;
    u8 public_key[65];
    u64 own_version;
    u64 maximum_artifact_bytes;
    UpdateChannel default_channel;
    bool configured; // false: compiled in but disabled (no repository or key)
};
// Empty repository and key give a valid unconfigured config; a partial or
// malformed pair, or an invalid version, is refused.
bool update_service_config(Utf8View repository, Utf8View public_key_hex, u64 own_version, UpdateServiceConfig*) noexcept;

// <base>\channel, interval and work\ (acceptance record, package download),
// and beside the executable its stage <executable>.update and the executable a
// swap replaced, <executable>.old. The stage shares the executable's
// directory, so the swap's renames stay on one volume.
struct UpdatePaths {
    wchar_t base[kUpdatePathCapacity], work[kUpdatePathCapacity];
    wchar_t channel[kUpdatePathCapacity], interval[kUpdatePathCapacity];
    wchar_t acceptance[kUpdatePathCapacity], download[kUpdatePathCapacity];
    wchar_t executable[kUpdatePathCapacity], staged[kUpdatePathCapacity], replaced[kUpdatePathCapacity];
    u32 work_count, acceptance_count, download_count, executable_count, staged_count;
};
// base and executable are absolute drive paths without a trailing separator.
bool update_paths_build(ConstSlice<wchar_t> base, ConstSlice<wchar_t> executable, UpdatePaths*) noexcept;
// %LOCALAPPDATA%\MaiCord\updates and this process's executable. On Android the
// stage, <cache>/maicord/updates/MaiCord.apk.update (the APK the package installer
// reads), and the package download beside it are the cache's: the system may
// clear them, and the next check downloads again. A file or a link where a
// directory of that path belongs is removed first.
bool update_paths_default(UpdatePaths*) noexcept;
// Startup: deletes <executable>.old and a stage an earlier session left
// behind (on Linux and Android whatever is at their names, a directory included). A stage is only ever swapped in by
// the process that verified it; a package that session kept is verified and staged again by the next check. On Android
// a download that this user cannot open for writing goes too.
void update_paths_cleanup(const UpdatePaths&) noexcept;

// permission and signer: Android's package installer refused the staged APK, for want of the user's permission to
// install apps, or because another key signed this build (src/app/update/android/install.hpp).
enum class UpdateServiceError : u8 {
    none, configuration, storage, transport, rate_limited, not_found, redirect, oversize,
    size, signature, expired, manifest, acceptance, stage, install, state, unavailable, permission, signer,
};
Utf8View update_service_error_text(UpdateServiceError) noexcept;

enum class UpdateCheckOutcome : u8 { failed, up_to_date, ready };
struct UpdateCheckResult {
    UpdateServiceError error;
    UpdateCheckOutcome outcome;
    UpdateManifestError manifest_error;
    UpdateFetchError fetch_error;
    u64 version;
    u64 retry_at_unix;
    u32 native_error;
};
// Worker-thread buffers for the channel changelog: the cache file (the 64-byte
// signature, then the document) and the verified, decoded changelog it holds.
struct UpdateChangelogDownload {
    u32 document_bytes;
    u8 file[64 + kUpdateChangelogMaximumBytes];
    u32 scratch[kUpdateChangelogStructurals];
    UpdateChangelog changelog;
};
// Called on the worker once the channel's signed manifest is verified, before
// any durable admission or download; newer says it offers a version above the
// installed one. changelog is the verified changelog the service holds for the
// channel, or null: the cached file or a fresh fetch, for the manifest's
// version when one was published, otherwise an older cached document. It and
// the manifest are borrowed for the call. downloaded (optional) follows each
// chunk of the package download: the bytes received so far of the signed size.
struct UpdateCheckObserver {
    void* context;
    void (*verified)(void* context, const UpdateManifest&, const UpdateChangelog* changelog, bool newer) noexcept;
    void (*downloaded)(void* context, u64 received, u64 total) noexcept;
};

// Zero-initialize; noncopyable; large, so allocate it. One worker thread.
struct UpdateService {
    UpdateServiceConfig config;
    UpdatePaths paths;
    P256Key key;
    KdfSha256Workspace workspace;
    UpdateAcceptanceTransaction acceptance;
    UpdateArtifact artifact;
    // The executable this service verified and staged at paths.staged; held
    // until the swap so nothing can write or delete it meanwhile.
    UpdatePackage staged;
    u64 received, total;
    // Optional: a changelog buffer (null skips the changelog) and an observer.
    UpdateChangelogDownload* changelog;
    // Optional: the owner's copy of the last changelog `verified` gave, which only this worker writes. A held
    // changelog of the channel is taken from it before the buffer or the cache file.
    const UpdateChangelog* published;
    UpdateCheckObserver observer;
    HANDLE download;
    char document[kUpdateManifestMaximumBytes];
    u8 signature[64];
    u32 scratch[256];
    bool initialized;
};
UpdateServiceError update_service_initialize(UpdateService*, const UpdateServiceConfig&, const UpdatePaths&) noexcept;
// Discards a stage that was not swapped in and keeps the verified package it
// came from for the next session's check.
void update_service_release(UpdateService*) noexcept;
// A newer signed offer is admitted, downloaded, verified and staged; ready
// reports the staged version. A stage from an earlier check that is at least
// the offered version stays and is ready without downloading again, and a
// package an earlier session kept is staged again, without downloading, while
// it still matches the signed offer. An offer no newer than the installed
// version deletes a kept package.
UpdateCheckResult update_service_check(UpdateService*, const UpdateTransport&, UpdateChannel, u64 now_unix) noexcept;
// The changelog cached for the channel, verified again against the publisher
// key and held in the service's buffer; null when there is none, it doesn't
// verify, or the service has no changelog buffer. A check fetches a newer one
// whenever the manifest's version differs from the held one, and caches it.
const UpdateChangelog* update_service_cached_changelog(UpdateService*, UpdateChannel) noexcept;

#if !defined(__ANDROID__)
// Android has no swap: the package installer takes the stage (src/app/update/android/install.hpp).
enum class UpdateSwapError : u8 { none, nothing_staged, release, replace, install };
struct UpdateSwapResult {
    UpdateSwapError error;
    DWORD native_error;
    // install only: the error restoring the executable when that failed too.
    DWORD restore_error;
    constexpr bool ok() const noexcept { return error == UpdateSwapError::none; }
};
// The swap: <executable> -> <executable>.old (replacing a leftover one), then
// <staged> -> <executable>, both MOVEFILE_WRITE_THROUGH. When the second move
// fails, the first is undone (or, failing that, <executable>.old is copied
// back), so the executable path names a MaiCord.exe on every path. Windows
// allows renaming the running image; its file is deleted at the next start.
UpdateSwapResult update_swap(const UpdatePaths&) noexcept;
#if !defined(_WIN32)
// On Linux the stage and <executable>.old are directories of the install's own layout (MaiCord, fonts/, licenses/):
// the swap moves the live fonts/, licenses/ and executable into <executable>.old (a leftover one is deleted first) and
// the staged ones in, the program first, with the same undo on a failed move, so the install keeps one whole version.
// Only the entries the stage holds move. Renaming a running image is allowed; the process relaunches through exec.
// An AppImage (g_update_flavor) is the executable alone, one file: UpdatePaths::executable is $APPIMAGE (the file the
// runtime started, not the program in its mount), the stage <APPIMAGE>.update and the replaced file <APPIMAGE>.old, which
// are files, not directories; the moves and the undo are the same.
#endif
// Exit after the user chose to install: swaps in the executable this service
// staged, then deletes its package. Never moves a stage it did not verify
// (nothing_staged); the stage handle is closed just before the moves.
UpdateSwapResult update_service_swap(UpdateService*) noexcept;
#endif

UpdateChannel update_channel_load(const UpdatePaths&, UpdateChannel fallback) noexcept;
bool update_channel_save(const UpdatePaths&, UpdateChannel) noexcept;
// One byte beside the channel; a missing, old or invalid file gives the fallback.
UpdateCheckInterval update_interval_load(const UpdatePaths&, UpdateCheckInterval fallback) noexcept;
bool update_interval_save(const UpdatePaths&, UpdateCheckInterval) noexcept;

}
