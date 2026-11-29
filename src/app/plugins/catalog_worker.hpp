#pragma once

#include "catalog_service.hpp"

// The catalog's one background thread (catalog_worker.cpp): network through the update fetch, the
// signature and digest checks, and the catalog's file writes. Jobs go in and results come out through two
// small queues; the UI thread takes results in application_catalog_poll. The thread runs only while jobs wait:
// a submit starts it, and it ends when the queue is empty.
namespace maicord::app_detail {

enum class CatalogJobKind : u8 {
    none,
    load_cache,  // read and re-verify catalog.bin (an expired index reads as browse-only)
    check,       // fetch, verify and cache the index
    download,    // fetch, verify and write one listed file
    asset,       // a details or preview blob: disk cache, else fetch and verify
    delete_data, // a removed plugin's plugin-data folder
    copy,        // Developer Mode: copy a DLL into plugins\<sha256>.dll
};
struct CatalogJob {
    CatalogJobKind kind;
    CatalogKind item_kind;     // download
    CatalogAssetKind asset;    // asset
    u8 slug_bytes;             // download: the catalog slug of a theme or effect
    char slug[kCatalogSlugMaximumBytes];
    u64 serial;
    u64 floor_sequence;        // check and load_cache: the replay floor
    u8 floor_digest[32];
    CatalogBlob blob;          // download and asset
    u64 owner;                 // delete_data
};
// The longest source path of a Developer Mode copy job, terminator included.
inline constexpr u32 kCatalogCopyPathCharacters = 520;
struct CatalogJobResult {
    CatalogJobKind kind;
    u64 serial;
    CatalogError error;
    CatalogIndex* index; // load_cache and check: the verified index, owned by the taker
    u8* bytes;           // asset: owned by the taker (catalog_worker_free)
    u32 count;
    u8 sha256[32];       // download, asset and copy
    u64 retry_at_unix;   // check: a rate limit's retry time
};

// The service's own options (application_catalog_initialize checked them). The worker keeps the views: what they
// point to stays in the service, unchanged, until catalog_worker_stop.
struct CatalogWorkerOptions {
    ConstSlice<wchar_t> base; // NUL-terminated
    Utf8View repository;
    ConstSlice<u8> keys;      // the 65-byte public keys, one after another
    UpdateTransport transport;
    u64 (*clock_unix)() noexcept;
};
bool catalog_worker_start(const CatalogWorkerOptions&) noexcept;
// Cancels the request in flight and joins the thread; results not taken are freed. False when the thread did not stop
// within 5 s: it keeps the worker's memory and still reads the options' views.
bool catalog_worker_stop() noexcept;
HANDLE catalog_worker_notification() noexcept;
// False when the queue is full or the worker is not running. A copy job's source path is held by the worker until the
// job's result is taken: the service starts one copy at a time (nothing starts while an operation is in progress).
bool catalog_worker_submit(const CatalogJob&, ConstSlice<wchar_t> path = {}) noexcept;
bool catalog_worker_take(CatalogJobResult*) noexcept;
// The download in flight: bytes received of total.
void catalog_worker_progress(u64* bytes, u64* total) noexcept;
void catalog_worker_free(void* memory) noexcept;

// <base>\<relative> (base: the service's, 1 to 479 characters), NUL-terminated; characters written or 0. Linux writes
// the separators as '/'.
u32 catalog_path(const ConstSlice<wchar_t>& base, const wchar_t* relative, wchar_t (&output)[600]) noexcept;
// The file extension of a native plugin on this system: a DLL, or a shared object.
#if defined(_WIN32)
inline constexpr wchar_t kCatalogPluginExtension[] = L".dll";
#else
inline constexpr wchar_t kCatalogPluginExtension[] = L".so";
#endif
inline constexpr u32 kCatalogPluginExtensionCharacters = sizeof(kCatalogPluginExtension) / sizeof(wchar_t) - 1;
// "<64 hex>.dll" (".so" on Linux): a catalog plugin's file in plugins\.
inline constexpr u32 kCatalogPluginLeafCharacters = 64 + kCatalogPluginExtensionCharacters;
void catalog_plugin_leaf(const u8 (&sha256)[32], wchar_t (&leaf)[69]) noexcept;

} // namespace maicord::app_detail
