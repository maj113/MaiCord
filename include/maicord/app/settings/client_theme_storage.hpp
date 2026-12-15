#pragma once

#include "maicord/app/settings/client_theme_document.hpp"
#include "maicord/app/settings/client_preferences.hpp"
#include "maicord/platform/desktop/file_identity.hpp"
#if defined(__ANDROID__)
#include "maicord/platform/desktop/upload_source.hpp"
#endif

#include "maicord/core/win32_types.hpp"

namespace maicord {
inline constexpr u32 kClientThemeStorageVersion = 1;
inline constexpr u32 kClientThemeStorageHeaderBytes = 96;
inline constexpr u32 kClientThemeImportMaximumBytes = 64u * 1024u;
inline constexpr u32 kClientThemeStorageMaximumBytes =
    kClientThemeStorageHeaderBytes + kClientThemeImportMaximumBytes;
inline constexpr u32 kClientThemeIoMaximumPathUnits = 1024;
struct ClientThemeStorageSnapshot {
    ClientThemeDocument custom;
    BackgroundTheme gradient;
    BackgroundEffectSettings effect_profiles[kBackgroundEffectProfileCount];
    ClientTheme builtin_theme;
    bool custom_present, custom_active;
};
enum class ClientThemeStorageError : u8 {
    none,
    invalid_input,
    path,
    directory,
    missing,
    open,
    size,
    read,
    format,
    version,
    checksum,
    document,
    changed,
    memory,
    write,
    flush,
    commit
};
struct ClientThemeStorageResult {
    u32 native_error, document_offset, unsupported_fields;
    ClientThemeStorageError error;
    bool ok() const noexcept { return error == ClientThemeStorageError::none; }
};
bool client_theme_storage_valid(const ClientThemeStorageSnapshot&) noexcept;
bool client_theme_storage_capture(ClientThemeStorageSnapshot*, const ClientPreferences&,
                                  const ClientThemeDocument&, bool custom_present,
                                  bool custom_active) noexcept;
// Only theme, gradient, and effect_profiles are authoritative in this file.
// Every notification, accessibility, navigation, and other preference is preserved.
bool client_theme_storage_apply_theme_fields(const ClientThemeStorageSnapshot&,
                                             ClientPreferences*) noexcept;
// Portable 96-byte envelope plus canonical JSON: explicit fields, zeroed reserved bytes, checksum.
// Missing/corrupt/invalid files and decode errors preserve caller output.
// Encode takes a record of kClientThemeStorageMaximumBytes and a valid snapshot; failure preserves output/bytes.
ClientThemeStorageResult client_theme_storage_encode(const ClientThemeStorageSnapshot&, Slice<u8>,
                                                     u32* bytes) noexcept;
ClientThemeStorageResult client_theme_storage_decode(ConstSlice<u8>, Slice<u32> document_scratch,
                                                     ClientThemeStorageSnapshot*) noexcept;
// Blocking operations are worker/test boundaries, never frame/poll calls.
ClientThemeStorageResult client_theme_storage_load_file(const wchar_t*,
                                                        ClientThemeStorageSnapshot*) noexcept;
ClientThemeStorageResult client_theme_storage_save_file(const wchar_t*,
                                                        const ClientThemeStorageSnapshot&) noexcept;

// Installed themes: every *.json document in %LOCALAPPDATA%\MaiCord\themes.
// Invalid, oversized or unreadable files are skipped and counted.
inline constexpr u32 kClientThemeCatalogCapacity = 64;
inline constexpr u32 kClientThemeCatalogFileUnits = 260; // MAX_PATH, checked in client_theme_storage.cpp
struct ClientThemeCatalogEntry {
    char name[kClientThemeNameMaximumBytes + 1];
    ClientThemeBase base;
    u32 name_bytes;
    wchar_t file[kClientThemeCatalogFileUnits];
    u32 file_units;
    BackgroundTheme preview;
    FileSnapshot identity;
};
// A document's look as a gradient: its own gradient, or its flat surface as two equal stops (keeping its effect).
// Theme swatches show it, and the theme editor starts from it.
BackgroundTheme client_theme_document_swatch(const ClientThemeDocument&) noexcept;
struct ClientThemeCatalog {
    ClientThemeCatalogEntry entries[kClientThemeCatalogCapacity];
    u32 count, skipped;
};
ClientThemeStorageResult client_theme_catalog_directory(Slice<wchar_t>) noexcept;
// Blocking worker/test boundary. Entries are sorted by file name; a missing
// directory is an empty catalog. A failure leaves the output undefined.
ClientThemeStorageResult client_theme_catalog_scan(const wchar_t* directory, ClientThemeCatalog*) noexcept;
// Full path of an entry inside directory; false when it does not fit.
bool client_theme_catalog_path(const wchar_t* directory, const ClientThemeCatalogEntry&,
                               const Slice<wchar_t>&, u32* units) noexcept;
// Deletes an installed theme file from the user's theme directory; one already gone counts as removed.
// Blocking: an explicit user action, never a frame or poll call.
ClientThemeStorageResult client_theme_catalog_remove(const ClientThemeCatalogEntry&) noexcept;

enum class ClientThemeIoOperation : u8 { load, import_document, save, catalog };
// The catalog of a scan goes to the caller's output (client_theme_io_submit_catalog), not here: a completion stays
// small enough for the stack of its poll.
struct ClientThemeIoCompletion {
    ClientThemeStorageSnapshot snapshot;
    ClientThemeStorageResult result;
    u64 generation;
    ClientThemeIoOperation operation;
};
struct ClientThemeIo;
// Lazy thread owner of the user-global themes.bin. Creation
// creates handles only; disk reads/writes/parser run on a
// worker that a submission starts and that exits once nothing is pending.
bool client_theme_io_create(ClientThemeIo**) noexcept;
// The load of the saved theme. It runs on the caller's thread when no worker runs (the client loads once, at startup,
// while it waits for the GPU device), else on the worker; the completion publishes as for a submission.
bool client_theme_io_load(ClientThemeIo*, u64* generation) noexcept;
// install: a valid document is also copied into the installed theme directory under its file name (".json"
// appended when missing), unless it is already there.
bool client_theme_io_submit_import(ClientThemeIo*, ConstSlice<wchar_t> path, const FileSnapshot&,
                                   const ClientThemeStorageSnapshot& baseline, bool install, u64* generation) noexcept;
#if defined(__ANDROID__)
// The import of an Android choice, which has no path: the worker reads `content`, the picker's upload source, and
// `name`, its display name, names the installed copy. The request holds the source until it ends, is cancelled or a
// newer request takes its place.
bool client_theme_io_submit_import_source(ClientThemeIo*, UploadSource content, ConstSlice<wchar_t> name,
                                          const ClientThemeStorageSnapshot& baseline, bool install,
                                          u64* generation) noexcept;
#endif
// export_document: the snapshot's custom document is also written into the installed theme directory as
// "<name>.json" (characters a file name can't hold become '-').
bool client_theme_io_submit_save(ClientThemeIo*, const ClientThemeStorageSnapshot&, bool export_document,
                                 u64* generation) noexcept;
// Scans the installed theme directory (beside the storage file's directory) into *output, which the worker writes
// until this generation completes (only on success); the caller reads it only after that completion.
bool client_theme_io_submit_catalog(ClientThemeIo*, ClientThemeCatalog* output, u64* generation) noexcept;
HANDLE client_theme_io_completion_event(const ClientThemeIo*) noexcept;
// One active job plus replaceable latest request/completion; no growing queue.
// True when a completion was ready: it is copied to the output, which is untouched otherwise.
bool client_theme_io_poll(ClientThemeIo*, ClientThemeIoCompletion*) noexcept;
// True when a completion awaits client_theme_io_poll; copies nothing. io must be live.
bool client_theme_io_completion_pending(ClientThemeIo*) noexcept;
// Cancels publication of this exact generation; cancels it if still queued.
// An admitted atomic write may finish and cannot be rolled back by cancellation.
void client_theme_io_cancel(ClientThemeIo*, u64 generation) noexcept;
// Stop drains accepted work then joins. Timeout/failure retains all resources
// and rejects future submissions; retry stop later. Joined success frees owner.
bool client_theme_io_stop(ClientThemeIo**, u32 timeout_ms) noexcept;
}
