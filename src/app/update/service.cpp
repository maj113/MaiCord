#include "maicord/app/update/service.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/app/update/log.hpp"
#include "maicord/app/net/file_persistence.hpp"
#include "maicord/core/os_text.hpp"
#include "maicord/core/data_path.hpp"

#include "maicord/core/win32_kernel.hpp"
#include "maicord/os/path.hpp"
#include "maicord/os/file.hpp"
#if !defined(_WIN32)
#include "linux/tree.hpp"
#endif

namespace maicord {
namespace {
using SE = UpdateServiceError;

#if defined(_WIN32)
constexpr u32 kRootCharacters = 3; // "X:\"
#else
constexpr u32 kRootCharacters = 1; // "/"
#endif

bool join(wchar_t* out, const wchar_t* base, u32 base_count, const wchar_t* leaf, u32* count = nullptr) noexcept {
    const u32 leaf_count = wide_length(leaf, kUpdatePathCapacity);
    if (base_count + 1 + leaf_count >= kUpdatePathCapacity) return false;
    copy_bytes(out, base, base_count * sizeof(wchar_t)); out[base_count] = kPathSeparator;
    copy_bytes(out + base_count + 1, leaf, (leaf_count + 1) * sizeof(wchar_t));
    if (count) *count = base_count + 1 + leaf_count;
    return true;
}
// <path><suffix>, NUL-terminated.
bool suffixed(wchar_t* out, const ConstSlice<wchar_t>& path, const wchar_t* suffix,
              u32* count = nullptr) noexcept {
    const u32 suffix_count = wide_length(suffix, kUpdatePathCapacity);
    if (path.count + suffix_count >= kUpdatePathCapacity) return false;
    copy_bytes(out, path.data, path.count * sizeof(wchar_t));
    copy_bytes(out + path.count, suffix, (suffix_count + 1) * sizeof(wchar_t));
    if (count) *count = path.count + suffix_count;
    return true;
}
// An absolute path with no trailing separator, control character or alien separator: "X:\..." with no forward
// slash or later colon on Windows, "/..." with no backslash elsewhere.
bool drive_path(ConstSlice<wchar_t> path) noexcept {
#if defined(_WIN32)
    if (!path.data || path.count < 4 || path.count >= kUpdatePathCapacity || path_root(path) != PathRoot::drive ||
        path[path.count - 1] == L'\\')
        return false;
    for (u32 i = 0; i < path.count; ++i) if (!path[i] || path[i] == L'/' || path[i] < 32 || (i > 1 && path[i] == L':')) return false;
    return true;
#else
    return path.data && path.count >= 2 && path.count < kUpdatePathCapacity && path_root(path) == PathRoot::rooted &&
           path[path.count - 1] != L'/' && path_plain(path);
#endif
}
bool write_exact(HANDLE h, const void* data, u32 bytes) noexcept {
    u32 done = 0;
    while (done < bytes) {
        u32 put = 0;
        if (!file_write(h, static_cast<const u8*>(data) + done, bytes - done, &put) || !put || put > bytes - done) return false;
        done += put;
    }
    return true;
}
HANDLE open_read(const wchar_t* path) noexcept {
    const HANDLE h = file_open(path, {FileAccess::read, FileCreate::existing, kFileShareRead, kFileNoFollow});
    return h == INVALID_HANDLE_VALUE ? nullptr : h;
}
bool regular_size(HANDLE h, u64* bytes) noexcept {
    FileStat info{};
    if (!h || !file_stat(h, &info) || info.kind != FileKind::regular || info.links != 1) return false;
    *bytes = info.bytes; return true;
}
void close(HANDLE* h) noexcept { if (*h) { file_close(*h); *h = nullptr; } }
// Creates base and work (work is base\work).
bool ensure_storage(const UpdatePaths& paths) noexcept {
    wchar_t partial[kUpdatePathCapacity]{};
    copy_bytes(partial, paths.work, (paths.work_count + 1) * sizeof(wchar_t));
    for (u32 i = kRootCharacters; i <= paths.work_count; ++i) if (i == paths.work_count || partial[i] == kPathSeparator) {
        const wchar_t saved = partial[i]; partial[i] = 0;
        if (!dir_create(partial) && thread_last_error() != ERROR_ALREADY_EXISTS) return false;
        partial[i] = saved;
    }
    return true;
}
bool file_sink(void* context, ConstSlice<u8> bytes) noexcept {
    auto* s = static_cast<UpdateService*>(context);
    if (!write_exact(s->download, bytes.data, bytes.count)) return false;
    s->received += bytes.count;
    if (s->observer.downloaded) s->observer.downloaded(s->observer.context, s->received, s->total);
    return true;
}
SE fetch_error(UpdateFetchError e) noexcept {
    switch (e) {
    case UpdateFetchError::rate_limited: return SE::rate_limited;
    case UpdateFetchError::not_found: return SE::not_found;
    case UpdateFetchError::redirect: return SE::redirect;
    case UpdateFetchError::oversize: return SE::oversize;
    case UpdateFetchError::size: return SE::size;
    default: return SE::transport;
    }
}
SE manifest_error(UpdateManifestError e) noexcept {
    return e == UpdateManifestError::signature ? SE::signature : e == UpdateManifestError::time ? SE::expired : SE::manifest;
}
UpdateCheckResult failed(SE error) noexcept { UpdateCheckResult r{}; r.error = error; r.outcome = UpdateCheckOutcome::failed; return r; }
UpdateCheckResult outcome(UpdateCheckOutcome o, u64 version) noexcept { UpdateCheckResult r{}; r.outcome = o; r.version = version; return r; }
UpdateCheckResult manifest_failed(SE error, UpdateManifestError manifest) noexcept { auto r = failed(error); r.manifest_error = manifest; return r; }
UpdateCheckResult fetch_failed(const UpdateFetchResult& fetched) noexcept {
    auto r = failed(fetch_error(fetched.error));
    r.fetch_error = fetched.error; r.retry_at_unix = fetched.retry_at_unix; r.native_error = fetched.native_error;
    return r;
}
UpdateCheckResult report(UpdateCheckResult r, const char* phase) noexcept {
    UpdateLog line("check_failed");
    line.add(" phase=").add(phase);
    line.field("error", static_cast<u8>(r.error)).field("fetch", static_cast<u8>(r.fetch_error))
        .field("manifest", static_cast<u8>(r.manifest_error)).field("native", r.native_error);
    if (r.retry_at_unix) line.field("retry_at", r.retry_at_unix);
    line.write(LogLevel::warning);
    return r;
}
UpdateCheckResult up_to_date(const UpdateService* s, u64 floor, u64 offered) noexcept {
    UpdateLog line("up_to_date");
    line.field("floor", floor).field("offered", offered);
    if (file_remove(s->paths.download)) line.field("dropped_package", 1);
    line.write();
    return outcome(UpdateCheckOutcome::up_to_date, floor);
}
// Keeps the package file: a failed check deletes it, a staged one keeps it
// until the update is installed or superseded.
void release_work(UpdateService* s) noexcept {
    update_artifact_release(&s->artifact);
    update_acceptance_release(&s->acceptance);
    close(&s->download);
}
void discard_work(UpdateService* s) noexcept {
    release_work(s);
    file_remove(s->paths.download);
}
// Begins the acceptance transaction (a missing record is first use: there is no other install record) and commits the
// manifest under its lock.
UpdateAcceptanceResult admit(UpdateService* s, const UpdateManifest& manifest, UpdateManifestPolicy* policy) noexcept {
    const auto begun = update_acceptance_begin({s->paths.acceptance, s->paths.acceptance_count}, &s->acceptance, true);
    return begun.ok() ? update_acceptance_commit(&s->acceptance, manifest, policy) : begun;
}
// <base>\changelog-<channel>: the cache file, signature then document.
bool changelog_path(const UpdatePaths& paths, UpdateChannel channel, wchar_t (&out)[kUpdatePathCapacity], u32* count) noexcept {
    return join(out, paths.base, wide_length(paths.base, kUpdatePathCapacity),
        channel == UpdateChannel::preview ? L"changelog-preview" : L"changelog-stable", count);
}
// Verifies the document in the buffer's file image; nothing is held on failure.
UpdateChangelogError changelog_verify(UpdateService* s, UpdateChannel channel) noexcept {
    auto* d = s->changelog;
    auto error = update_changelog_verify({reinterpret_cast<const char*>(d->file) + 64, d->document_bytes}, {d->file, 64}, s->key,
        s->workspace, {d->scratch, kUpdateChangelogStructurals}, &d->changelog);
    if (error == UpdateChangelogError::none && d->changelog.channel != channel) {
        d->changelog.count = 0; d->changelog.version = 0; d->changelog.text_bytes = 0;
        error = UpdateChangelogError::field;
    }
    return error;
}
const UpdateChangelog* changelog_load(UpdateService* s, UpdateChannel channel) noexcept {
    auto* d = s->changelog;
    wchar_t path[kUpdatePathCapacity];
    d->changelog.version = 0;
    const bool located = changelog_path(s->paths, channel, path, nullptr);
    const auto read = located ? file_persistence_read_file(path, {d->file, sizeof(d->file)}, 65) : FileReadResult{0, 0, FileReadError::open};
    if (read.error == FileReadError::missing) return nullptr;
    d->document_bytes = read.ok() ? read.bytes - 64 : 0;
    const auto error = read.ok() ? changelog_verify(s, channel) : UpdateChangelogError::invalid_input;
    if (error != UpdateChangelogError::none)
        UpdateLog("changelog_cache").field("read", static_cast<u8>(read.error)).field("error", static_cast<u8>(error)).write(LogLevel::warning);
    return error == UpdateChangelogError::none ? &d->changelog : nullptr;
}
const UpdateChangelog* changelog_held(UpdateService* s, UpdateChannel channel) noexcept {
    // The owner's copy of the last verified changelog spares the cache file's read and verification.
    if (const UpdateChangelog* shown = s->published; shown && shown->version && shown->channel == channel) return shown;
    const auto& held = s->changelog->changelog;
    return held.version && held.channel == channel ? &held : changelog_load(s, channel);
}
// Best effort: the changelog is display data, so any failure only leaves it out.
// The cached document stays when it already describes this manifest's version;
// otherwise the channel's file is fetched, and cached once it verifies.
const UpdateChangelog* changelog_refresh(UpdateService* s, const UpdateTransport& transport, Utf8View repository,
    UpdateChannel channel, const UpdateManifest& manifest, u64 now) noexcept {
    auto* d = s->changelog;
    if (!d) return nullptr;
    const UpdateChangelog* held = changelog_held(s, channel);
    if (held && held->version == manifest.version) return held;
    UpdateLocation location{};
    UpdateBufferSink document{d->file + 64, kUpdateChangelogMaximumBytes, 0};
    UpdateBufferSink signature{d->file, 64, 0};
    const bool fetched = update_asset_location(repository, channel, UpdateAsset::changelog, 0, &location) &&
        update_fetch(transport, location, kUpdateChangelogMaximumBytes, 0, update_buffer_sink, &document, now).ok() &&
        update_asset_location(repository, channel, UpdateAsset::changelog_signature, 0, &location) &&
        update_fetch(transport, location, 64, 64, update_buffer_sink, &signature, now).ok();
    d->document_bytes = document.used;
    const auto error = fetched ? changelog_verify(s, channel) : UpdateChangelogError::invalid_input;
    const bool matches = error == UpdateChangelogError::none && d->changelog.version == manifest.version;
    UpdateLog("changelog").field("fetched", fetched).field("error", static_cast<u8>(error)).field("matches", matches)
        .field("entries", matches ? d->changelog.count : 0).write(fetched && !matches ? LogLevel::warning : LogLevel::info);
    wchar_t path[kUpdatePathCapacity];
    u32 path_count = 0;
    if (matches) {
        if (ensure_storage(s->paths) && changelog_path(s->paths, channel, path, &path_count))
            file_persistence_write_atomic(path, path_count, {d->file, 64 + d->document_bytes}, false);
        return &d->changelog;
    }
    return changelog_load(s, channel);
}
// A tarball install and an AppImage of the same profile each keep their own record: their manifests for one version differ.
inline const wchar_t* acceptance_file() noexcept {
#if !defined(_WIN32) && !defined(__ANDROID__)
    if (g_update_flavor == UpdateFlavor::appimage) return L"acceptance-appimage.bin";
#endif
    return L"acceptance.bin";
}
// The stage this session left or an earlier one did: one file on Windows, on Android and for an AppImage, a directory
// tree for the tarball. Off Windows anything at its name goes.
#if defined(_WIN32)
bool remove_stage(const UpdatePaths& paths) noexcept { return file_remove(paths.staged); }
#else
bool remove_stage(const UpdatePaths& paths) noexcept { return update_tree_remove(paths.staged); }
#endif
#if defined(__ANDROID__)
// <cache>/maicord/updates/MaiCord.apk into `stage`, with the directories that hold it. Something other than a directory
// at <cache>/maicord or <cache>/maicord/updates (a file or a link that an earlier version or the system left) is
// removed and the directory made: else no check would run again until the user cleared the app's cache.
DataPathResult stage_directory(wchar_t* stage) noexcept {
    const DataPathResult made = cache_path(stage, kUpdatePathCapacity, L"updates\\MaiCord.apk", true);
    if (made.error != DataPathError::directory) return made;
    // A failed cache_path leaves the whole path in `stage`. The separators before "MaiCord.apk" and before "updates" end
    // the two directories.
    u32 cut = wide_length(stage, kUpdatePathCapacity);
    while (cut && stage[--cut] != kPathSeparator) {}
    u32 outer = cut;
    while (outer && stage[--outer] != kPathSeparator) {}
    bool removed = false;
    const u32 ends[2]{outer, cut};
    for (const u32 end : ends) {
        stage[end] = 0;
        FileKind kind{};
        if (file_path_kind(stage, &kind) && kind != FileKind::directory) removed = file_remove(stage) || removed;
        stage[end] = kPathSeparator;
    }
    const DataPathResult again = cache_path(stage, kUpdatePathCapacity, L"updates\\MaiCord.apk", true);
    UpdateLog("cache_repair").field("removed", removed).field("native", made.native_error).field("made", again.ok())
        .write(LogLevel::warning);
    return again;
}
#endif
}

bool update_service_config(Utf8View repository, Utf8View key_hex, u64 own_version, UpdateServiceConfig* out) noexcept {
    if (!own_version) return false;
    UpdateServiceConfig c{};
    c.own_version = own_version; c.maximum_artifact_bytes = kUpdateDefaultArtifactCap;
    c.default_channel = update_version_channel(own_version);
    if (repository.bytes || key_hex.bytes) {
        if (!update_repository_valid(repository) || !update_public_key_from_hex(key_hex, {c.public_key, 65})) return false;
        copy_bytes(c.repository, repository.data, repository.bytes); c.repository_bytes = repository.bytes;
        c.configured = true;
    }
    *out = c; return true;
}

bool update_paths_build(ConstSlice<wchar_t> base, ConstSlice<wchar_t> executable, UpdatePaths* out) noexcept {
    if (!out || !drive_path(base) || !drive_path(executable)) return false;
    UpdatePaths p{};
    copy_bytes(p.base, base.data, base.count * sizeof(wchar_t));
    copy_bytes(p.executable, executable.data, executable.count * sizeof(wchar_t));
    p.executable_count = executable.count;
    const bool ok = join(p.work, p.base, base.count, L"work", &p.work_count) &&
        join(p.channel, p.base, base.count, L"channel") && join(p.interval, p.base, base.count, L"interval") &&
        join(p.acceptance, p.work, p.work_count, acceptance_file(), &p.acceptance_count) &&
        join(p.download, p.work, p.work_count, L"package.download", &p.download_count) &&
        suffixed(p.staged, executable, L".update", &p.staged_count) && suffixed(p.replaced, executable, L".old");
    if (!ok) return false;
    *out = p; return true;
}
bool update_paths_default(UpdatePaths* out) noexcept {
    wchar_t base[kUpdatePathCapacity]{}, executable[kUpdatePathCapacity]{};
#if defined(__ANDROID__)
    // No executable: the stage is <cache>/maicord/updates/MaiCord.apk.update, and the download goes beside it.
    const DataPathResult built = data_path(base, kUpdatePathCapacity, L"updates");
    const DataPathResult cached = stage_directory(executable);
    UpdatePaths paths{};
    if (!built.ok() || !cached.ok() || !update_paths_build({base, built.length}, {executable, cached.length}, &paths))
        return false;
    const DataPathResult download = cache_path(paths.download, kUpdatePathCapacity, L"updates\\package.download");
    if (!download.ok()) return false;
    paths.download_count = download.length;
    *out = paths;
    return true;
#else
    const DataPathResult built = data_path(base, kUpdatePathCapacity, L"updates");
#if defined(_WIN32)
    const u32 n = executable_path(executable, kUpdatePathCapacity);
#else
    // An AppImage replaces its own file: the path the runtime started, not the program inside its mount.
    const u32 n = g_update_flavor == UpdateFlavor::appimage ? environment_variable(L"APPIMAGE", executable, kUpdatePathCapacity)
                                                            : executable_path(executable, kUpdatePathCapacity);
#endif
    return built.ok() && n && update_paths_build({base, built.length}, {executable, n}, out);
#endif
}
#if defined(_WIN32)
void update_paths_cleanup(const UpdatePaths& paths) noexcept {
    const bool replaced = file_remove(paths.replaced);
    const bool stale = file_remove(paths.staged);
    if (replaced || stale) UpdateLog("cleanup").field("replaced", replaced).field("stale_stage", stale).write();
}
#endif

Utf8View update_service_error_text(UpdateServiceError e) noexcept {
    switch (e) {
    case SE::none: return {};
    case SE::configuration: return MAICORD_OS_TEXT3("Updates aren't configured for this build.",
                                                    "This install doesn't update itself. Use your package manager or download a new release.",
                                                    "This build doesn't update itself. Install MaiCord's release APK to get updates.");
    case SE::transport: return utf8_literal("Couldn't reach GitHub. Check your connection.");
    case SE::rate_limited: return utf8_literal("GitHub is limiting requests. MaiCord will try again later.");
    case SE::not_found: return utf8_literal("No update is published for this channel yet.");
    case SE::unavailable: return utf8_literal("The update's download isn't available yet. MaiCord will try again later.");
    case SE::redirect: case SE::oversize: case SE::size: return utf8_literal("The download didn't match the release.");
    case SE::signature: return utf8_literal("The update isn't signed by the MaiCord publisher.");
    case SE::expired: return utf8_literal("The update information has expired. Check your clock.");
    case SE::manifest: return utf8_literal("The update information isn't valid.");
    case SE::state: return utf8_literal("There's no update to apply.");
#if defined(__ANDROID__)
    case SE::permission: return utf8_literal("Allow MaiCord to install unknown apps, then install the update again.");
    case SE::signer: return utf8_literal("Android refused the update: another key signed this build. Install MaiCord's release APK to get updates.");
#endif
    default: return utf8_literal("Couldn't install the update.");
    }
}

UpdateServiceError update_service_initialize(UpdateService* s, const UpdateServiceConfig& config, const UpdatePaths& paths) noexcept {
    if (s->initialized) return SE::state;
    clear_bytes(s, sizeof(*s));
    s->config = config; s->paths = paths;
    if (config.configured && (!kdf_sha256_initialize(&s->workspace).ok() ||
        !p256_import_public(&s->key, P256Kind::ecdsa, {config.public_key, 65}).ok())) {
        p256_release(&s->key); kdf_sha256_release(&s->workspace); clear_bytes(s, sizeof(*s));
        return SE::configuration;
    }
    s->initialized = true;
    return SE::none;
}
void update_service_release(UpdateService* s) noexcept {
    if (!s->initialized) return;
    release_work(s);
#if !defined(_WIN32) && !defined(__ANDROID__)
    const bool staged = s->staged.file != nullptr;
#endif
    update_package_release(&s->staged, true);
#if !defined(_WIN32) && !defined(__ANDROID__)
    if (staged) remove_stage(s->paths);
#endif
    p256_release(&s->key); kdf_sha256_release(&s->workspace);
    SecureZeroMemory(s, sizeof(*s));
}

UpdateCheckResult update_service_check(UpdateService* s, const UpdateTransport& transport, UpdateChannel channel, u64 now) noexcept {
    if (!s->initialized || channel > UpdateChannel::preview) return failed(SE::state);
    if (!s->config.configured) return failed(SE::configuration);
    const u64 floor = s->config.own_version;
    const u64 staged = s->staged.file ? s->staged.version : 0;
    UpdateLog("check").field("channel", static_cast<u8>(channel)).field("own", floor).field("staged", staged).write();
    const Utf8View repository{s->config.repository, s->config.repository_bytes};
    UpdateLocation location{};
    UpdateManifest manifest{};
    UpdateManifestPolicy policy{};
    UpdateBufferSink document{reinterpret_cast<u8*>(s->document), sizeof(s->document), 0};
    if (!update_asset_location(repository, channel, UpdateAsset::manifest, 0, &location)) return report(failed(SE::configuration), "location");
    auto fetched = update_fetch(transport, location, kUpdateManifestMaximumBytes, 0, update_buffer_sink, &document, now);
    if (!fetched.ok()) return report(fetch_failed(fetched), "manifest");
    UpdateBufferSink signature{s->signature, sizeof(s->signature), 0};
    if (!update_asset_location(repository, channel, UpdateAsset::signature, 0, &location)) return report(failed(SE::configuration), "location");
    fetched = update_fetch(transport, location, 64, 64, update_buffer_sink, &signature, now);
    if (!fetched.ok()) return report(fetch_failed(fetched), "signature");
    // 2. Publisher signature and schema first, once: every later step takes
    //    this manifest. An older or equal signed version is "up to date" and
    //    never reaches durable state.
    const auto verified = update_manifest_authenticate({s->document, document.used}, {s->signature, 64}, s->key, s->workspace,
        s->config.maximum_artifact_bytes, kUpdateMaximumValiditySeconds, {s->scratch, 256}, &manifest);
    if (!verified.ok()) return report(manifest_failed(manifest_error(verified.error), verified.error), "verify");
    UpdateLog("offer").field("channel", static_cast<u8>(manifest.channel)).field("version", manifest.version)
        .field("bytes", manifest.artifact_bytes).field("issued", manifest.issued_unix_seconds).field("expires", manifest.expires_unix_seconds).write();
    // The stable channel never offers a preview build, whatever its manifest says.
    if (manifest.channel != channel || (channel == UpdateChannel::stable && update_version_channel(manifest.version) != UpdateChannel::stable))
        return report(manifest_failed(SE::manifest, UpdateManifestError::unsupported), "channel");
    const bool newer = manifest.version > floor;
    const UpdateChangelog* changelog = changelog_refresh(s, transport, repository, channel, manifest, now);
    if (s->observer.verified) s->observer.verified(s->observer.context, manifest, changelog, newer);
    if (!newer) return up_to_date(s, floor, manifest.version);
    if (staged >= manifest.version) {
        UpdateLog("ready").field("version", staged).field("staged", 1).write();
        return outcome(UpdateCheckOutcome::ready, staged);
    }
    // 3. Freshness and the durable rollback floor. A missing record means no
    //    version was admitted yet: there is no other install record, and
    //    deleting it takes the same local write access as replacing the
    //    executable. The installed version stays the floor either way.
    UpdateAcceptanceState accepted{};
    if (file_path_kind(s->paths.acceptance, nullptr)) {
        const auto loaded = update_acceptance_load({s->paths.acceptance, s->paths.acceptance_count}, &accepted);
        if (!loaded.ok()) {
            UpdateLog("acceptance_load").field("error", static_cast<u8>(loaded.error)).field("native", loaded.native_error).write(LogLevel::warning);
            return report(failed(SE::acceptance), "acceptance");
        }
    }
    const auto& lane = accepted.channels[static_cast<u32>(channel)];
    policy = {floor, lane.present ? lane.highest_version : 0, now, channel, {}, lane.present};
    if (lane.present) copy_bytes(policy.accepted_manifest_sha256, lane.manifest_sha256, 32);
    const auto fresh = update_manifest_admit(manifest, policy);
    if (fresh.error == UpdateManifestError::rollback) return up_to_date(s, floor, manifest.version);
    if (!fresh.ok()) return report(manifest_failed(manifest_error(fresh.error), fresh.error), "freshness");
    if (!ensure_storage(s->paths)) { auto r = failed(SE::storage); r.native_error = thread_last_error(); return report(r, "storage"); }
    const auto admitted = admit(s, manifest, &policy);
    update_acceptance_release(&s->acceptance);
    if (!admitted.ok()) {
        auto r = failed(admitted.error == UpdateAcceptanceError::manifest ? manifest_error(admitted.manifest_error) : SE::acceptance);
        r.manifest_error = admitted.manifest_error; r.native_error = admitted.native_error;
        UpdateLog("admission").field("error", static_cast<u8>(admitted.error)).field("manifest", static_cast<u8>(admitted.manifest_error))
            .field("native", admitted.native_error).write(LogLevel::warning);
        return report(r, "admission");
    }
    UpdateLog("admitted").field("version", manifest.version).write();
    // 5. Package from the version's immutable release, capped at the signed
    //    size. The package an earlier session staged and left uninstalled is
    //    used again while it still has the signed size and digest; step 6
    //    verifies it once more under the acceptance lock.
    if (!update_asset_location(repository, channel, UpdateAsset::package, manifest.version, &location))
        return report(manifest_failed(SE::manifest, UpdateManifestError::unsupported), "tag");
    UpdateArtifact kept{};
    const bool reused = update_artifact_verify({s->paths.download, s->paths.download_count}, manifest, &kept).ok();
    update_artifact_release(&kept);
    if (reused) UpdateLog("package").field("version", manifest.version).field("reused", 1).write();
    else {
        s->download = file_open(s->paths.download, {FileAccess::write, FileCreate::create_always, kFileShareRead, 0});
        if (s->download == INVALID_HANDLE_VALUE) {
            s->download = nullptr; auto r = failed(SE::storage); r.native_error = thread_last_error(); return report(r, "download_file");
        }
        s->received = 0;
        s->total = manifest.artifact_bytes;
        fetched = update_fetch(transport, location, manifest.artifact_bytes, manifest.artifact_bytes, file_sink, s, now);
        const bool flushed = file_flush(s->download);
        const u32 flush_error = flushed ? 0 : thread_last_error();
        close(&s->download);
        if (!fetched.ok() || !flushed) {
            file_remove(s->paths.download);
            // A 404 here means the signed version's release is gone, unpublished or private.
            auto r = !flushed ? failed(SE::storage) : fetched.error == UpdateFetchError::not_found ? failed(SE::unavailable) : fetch_failed(fetched);
            r.fetch_error = fetched.error; r.retry_at_unix = fetched.retry_at_unix;
            if (!flushed) r.native_error = flush_error;
            return report(r, "package");
        }
    }
    // 6. Admission again under the acceptance lock, held until the stage is made, then the download's signed size and
    //    digest through a handle that denies writers until then.
    const auto readmitted = admit(s, manifest, &policy);
    const auto checked = readmitted.ok() ? update_artifact_verify({s->paths.download, s->paths.download_count}, manifest, &s->artifact)
                                         : UpdateArtifactResult{};
    const bool prepared = readmitted.ok() && checked.ok();
    {
        UpdateLog line("prepare");
        if (!prepared) line.field("acceptance", static_cast<u8>(readmitted.error)).field("manifest", static_cast<u8>(readmitted.manifest_error))
            .field("acceptance_native", readmitted.native_error).field("artifact", static_cast<u8>(checked.error))
            .field("artifact_native", checked.native_error);
        line.write(prepared ? LogLevel::info : LogLevel::warning);
    }
    if (!prepared) { discard_work(s); return report(failed(SE::stage), "prepare"); }
    // 7. The package's executable, verified and staged beside the running one.
    //    An earlier stage is replaced only now; a stale file from an earlier
    //    session is never adopted.
    update_package_release(&s->staged, true);
    if (!s->staged.file) remove_stage(s->paths);
    UpdatePackage package{};
    const auto extracted = update_package_extract(s->artifact, {s->paths.staged, s->paths.staged_count}, &package);
    {
        UpdateLog line("stage");
        line.field("error", static_cast<u8>(extracted.error));
        if (!extracted.ok()) line.field("native", extracted.native_error).field("crypto", static_cast<u32>(extracted.crypto_status))
            .field("cleanup", extracted.cleanup_error);
        line.write(extracted.ok() ? LogLevel::info : LogLevel::warning);
    }
    if (!extracted.ok()) {
        discard_work(s);
        auto r = failed(SE::install); r.native_error = extracted.native_error;
        return report(r, "stage");
    }
    // The package stays until the update is installed or superseded, so a
    // later session stages it again without downloading it.
    release_work(s);
    s->staged = package;
    UpdateLog("ready").field("version", manifest.version).write();
    return outcome(UpdateCheckOutcome::ready, manifest.version);
}

const UpdateChangelog* update_service_cached_changelog(UpdateService* s, UpdateChannel channel) noexcept {
    return s->initialized && s->changelog && s->config.configured && channel <= UpdateChannel::preview
        ? changelog_held(s, channel) : nullptr;
}

#if defined(_WIN32)
UpdateSwapResult update_swap(const UpdatePaths& paths) noexcept {
    UpdateSwapResult r{};
    if (!file_replace(paths.executable, paths.replaced, true)) {
        r.error = UpdateSwapError::replace; r.native_error = thread_last_error(); return r;
    }
    if (file_rename_noreplace(paths.staged, paths.executable)) return r;
    r.error = UpdateSwapError::install; r.native_error = thread_last_error();
    if (!file_rename_noreplace(paths.replaced, paths.executable)) {
        r.restore_error = thread_last_error();
        if (file_copy_new(paths.replaced, paths.executable)) r.restore_error = 0;
    }
    return r;
}
#endif
#if !defined(__ANDROID__)
UpdateSwapResult update_service_swap(UpdateService* s) noexcept {
    UpdateSwapResult r{};
    if (!s->initialized || !s->staged.file) { r.error = UpdateSwapError::nothing_staged; return r; }
    const u64 version = s->staged.version;
#if !defined(_WIN32)
    // Sharing is advisory here: before the stage moves, prove it still holds the file that was verified.
    const bool intact = update_package_intact(s->staged, {s->paths.staged, s->paths.staged_count});
    const u32 intact_error = intact ? 0 : thread_last_error();
#endif
    // Close (not discard) the verified stage: the moves need it unopened.
    const auto released = update_package_release(&s->staged, false);
    if (!released.ok()) { r.error = UpdateSwapError::release; r.native_error = released.native_error; }
#if !defined(_WIN32)
    else if (!intact) { r.error = UpdateSwapError::release; r.native_error = intact_error; }
#endif
    else r = update_swap(s->paths);
    if (r.ok()) file_remove(s->paths.download);
    UpdateLog("swap").field("version", version).field("error", static_cast<u8>(r.error)).field("native", r.native_error)
        .field("restore", r.restore_error).write(r.ok() ? LogLevel::info : LogLevel::warning);
    return r;
}
#endif

namespace {
u8 load_choice(const wchar_t* path, u8 maximum, u8 fallback) noexcept {
    HANDLE h = open_read(path); u64 bytes = 0; u8 value = 0xff; u32 native = 0;
    const bool ok = regular_size(h, &bytes) && bytes == 1 && file_persistence_read_complete(h, {&value, 1}, &native);
    close(&h);
    return ok && value <= maximum ? value : fallback;
}
bool save_choice(const UpdatePaths& paths, bool interval, u8 value) noexcept {
    return ensure_storage(paths) && file_write_new(interval ? paths.interval : paths.channel, &value, 1);
}
}

UpdateChannel update_channel_load(const UpdatePaths& paths, UpdateChannel fallback) noexcept {
    return static_cast<UpdateChannel>(load_choice(paths.channel, static_cast<u8>(UpdateChannel::preview), static_cast<u8>(fallback)));
}
bool update_channel_save(const UpdatePaths& paths, UpdateChannel channel) noexcept {
    return save_choice(paths, false, static_cast<u8>(channel));
}
UpdateCheckInterval update_interval_load(const UpdatePaths& paths, UpdateCheckInterval fallback) noexcept {
    return static_cast<UpdateCheckInterval>(load_choice(paths.interval, kUpdateCheckIntervalCount - 1, static_cast<u8>(fallback)));
}
bool update_interval_save(const UpdatePaths& paths, UpdateCheckInterval interval) noexcept {
    return save_choice(paths, true, static_cast<u8>(interval));
}

}
