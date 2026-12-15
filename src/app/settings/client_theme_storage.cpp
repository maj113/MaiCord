#include "maicord/app/settings/client_theme_storage.hpp"
#include "maicord/os/text.hpp"
#include "maicord/ui/theme/background_color_math.hpp"
#include "maicord/core/ascii.hpp"
#include "client_gradient_record.hpp"
#include "maicord/app/net/file_persistence.hpp"
#include "maicord/core/byte_order.hpp"
#include "maicord/core/data_path.hpp"
#include "maicord/core/hash.hpp"
#include "maicord/core/win32_process.hpp"

#include "maicord/core/win32_kernel.hpp"
#include "maicord/os/file.hpp"
#include "maicord/os/path.hpp"
#include "maicord/os/thread.hpp"
#include "maicord/core/heap.hpp"
#include "maicord/core/scratch_pages.hpp"

namespace maicord {
static_assert(kClientThemeCatalogFileUnits == MAX_PATH);
namespace {
constexpr u8 kMagic[8]{'M', 'A', 'I', 'C', 'T', 'H', 'M', 'E'};
constexpr u32 kChecksumOffset = 80;
struct Workspace {
    u8 record[kClientThemeStorageMaximumBytes];
    u32 structurals[kClientThemeImportMaximumBytes];
};
ClientThemeStorageResult failure(ClientThemeStorageError error, u32 native = 0) noexcept {
    return {native, 0, 0, error};
}
inline ClientThemeStorageResult document_failure(ClientThemeDocumentResult result) noexcept {
    return {0, result.error_offset, result.unsupported_fields, ClientThemeStorageError::document};
}
bool path_valid(ConstSlice<wchar_t> path) noexcept {
    if (!path.data || !path.count || path.count >= kClientThemeIoMaximumPathUnits - 4) return false;
    if (path_root(path, kPathRootSlash | kPathRootUnc) == PathRoot::none) return false;
#if defined(_WIN32)
    for (u32 i = 0; i < path.count; ++i)
        if (path[i] < 32 || path[i] == L'"' || path[i] == L'<' || path[i] == L'>' || path[i] == L'|' ||
            path[i] == L'*' || path[i] == L'?' || (path[i] == L':' && i != 1))
            return false;
    return true;
#else
    return path_plain(path);
#endif
}
bool path_length(const wchar_t* path, u32* length) noexcept {
    *length = wide_length(path, kClientThemeIoMaximumPathUnits);
    return path_valid({path, *length});
}
u64 checksum(const ConstSlice<u8>& record) noexcept {
    return hash64_bytes(hash64_bytes(kHash64Seed, record.data, kChecksumOffset),
                        record.data + kChecksumOffset + 8, record.count - kChecksumOffset - 8);
}
bool reserved_zero(ConstSlice<u8> record, u32 start, u32 end) noexcept {
    for (u32 i = start; i < end; ++i)
        if (record[i]) return false;
    return true;
}
ClientThemeStorageResult write_result(FilePersistenceWriteResult result) noexcept {
    switch (result.error) {
    case FilePersistenceWriteError::none: return {};
    case FilePersistenceWriteError::open:
        return failure(ClientThemeStorageError::open, result.native_error);
    case FilePersistenceWriteError::write:
        return failure(ClientThemeStorageError::write, result.native_error);
    case FilePersistenceWriteError::flush:
        return failure(ClientThemeStorageError::flush, result.native_error);
    case FilePersistenceWriteError::commit:
        return failure(ClientThemeStorageError::commit, result.native_error);
    }
    return failure(ClientThemeStorageError::write, result.native_error);
}
HANDLE open_read(const wchar_t* path, ClientThemeStorageResult* result) noexcept {
    const auto file = file_open(path, {FileAccess::read, FileCreate::existing, kFileShareRead, kFileSequential});
    if (file == INVALID_HANDLE_VALUE) {
        const u32 native = thread_last_error();
        *result = failure(native == ERROR_FILE_NOT_FOUND || native == ERROR_PATH_NOT_FOUND
                              ? ClientThemeStorageError::missing
                              : ClientThemeStorageError::open,
                          native);
    }
    return file;
}
ClientThemeStorageResult read_bytes(HANDLE file, const Slice<u8>& buffer, const FileSnapshot* expected,
                                    u32* bytes) noexcept {
    FileSnapshot before{};
    u32 native = 0;
    if (!file_snapshot_read(file, &before, &native)) return failure(ClientThemeStorageError::read, native);
    if (expected &&
        (!file_identity_equal(before.identity, expected->identity) || before.bytes != expected->bytes))
        return failure(ClientThemeStorageError::changed);
    if (!before.bytes || before.bytes > buffer.count) return failure(ClientThemeStorageError::size);
    if (!file_persistence_read_complete(file, {buffer.data, static_cast<u32>(before.bytes)}, &native))
        return failure(ClientThemeStorageError::read, native);
    FileSnapshot after{};
    if (!file_snapshot_read(file, &after, &native)) return failure(ClientThemeStorageError::read, native);
    if (!file_identity_equal(before.identity, after.identity) || before.bytes != after.bytes)
        return failure(ClientThemeStorageError::changed);
    *bytes = static_cast<u32>(before.bytes);
    return {};
}
// Opens path and reads it into a new workspace, which the caller frees; none is left on failure.
ClientThemeStorageResult read_workspace(const wchar_t* path, u32 maximum, const FileSnapshot* expected,
                                        Workspace** output, u32* bytes) noexcept {
    ClientThemeStorageResult result{};
    const HANDLE file = open_read(path, &result);
    if (file == INVALID_HANDLE_VALUE) return result;
    auto* workspace = commit_pages<Workspace>();
    if (workspace) result = read_bytes(file, {workspace->record, maximum}, expected, bytes);
    else result = failure(ClientThemeStorageError::memory, ERROR_NOT_ENOUGH_MEMORY);
    file_close(file);
    if (workspace && !result.ok()) {
        pages_release(workspace);
        workspace = nullptr;
    }
    *output = workspace;
    return result;
}
bool ascii_equal_folded(const wchar_t* a, const wchar_t* b, u32 units) noexcept {
    for (u32 i = 0; i < units; ++i)
        if (ascii_lower(a[i]) != ascii_lower(b[i])) return false;
    return true;
}
// Writes bytes as <directory>\<leaf> atomically, creating the directory.
ClientThemeStorageResult install_file(const wchar_t* directory, u32 length, const wchar_t* leaf, u32 leaf_units,
                                      ConstSlice<u8> bytes) noexcept {
    const u32 units = length + 1 + leaf_units;
    if (!leaf_units || leaf_units >= kClientThemeCatalogFileUnits || units >= kClientThemeIoMaximumPathUnits - 4)
        return failure(ClientThemeStorageError::path, ERROR_BAD_PATHNAME);
    wchar_t target[kClientThemeIoMaximumPathUnits];
    copy_bytes(target, directory, length * sizeof(wchar_t));
    target[length] = kPathSeparator;
    copy_bytes(target + length + 1, leaf, leaf_units * sizeof(wchar_t));
    target[units] = 0;
    u32 native = 0;
    if (!directory_ensure(directory, &native)) return failure(ClientThemeStorageError::directory, native);
    return write_result(file_persistence_write_atomic(target, units, bytes));
}
// A picked file joins the installed themes under its own name; one picked from that directory is already there.
__forceinline ClientThemeStorageResult install_copy(const wchar_t* directory, const wchar_t* source, ConstSlice<u8> bytes) noexcept {
    const u32 length = wide_length(directory, kClientThemeIoMaximumPathUnits);
    const u32 source_units = wide_length(source, kClientThemeIoMaximumPathUnits);
    u32 start = source_units;
    while (start && source[start - 1] != L'\\' && source[start - 1] != L'/') --start;
    if (start == length + 1 && ascii_equal_folded(source, directory, length)) return {};
    wchar_t leaf[kClientThemeCatalogFileUnits + 5];
    u32 leaf_units = source_units - start;
    if (!leaf_units || leaf_units >= kClientThemeCatalogFileUnits)
        return failure(ClientThemeStorageError::path, ERROR_BAD_PATHNAME);
    copy_bytes(leaf, source + start, leaf_units * sizeof(wchar_t));
    static constexpr wchar_t json[] = L".json";
    if (leaf_units < 5 || !ascii_equal_folded(leaf + leaf_units - 5, json, 5)) {
        copy_bytes(leaf + leaf_units, json, 5 * sizeof(wchar_t));
        leaf_units += 5;
    }
    return install_file(directory, length, leaf, leaf_units, bytes);
}
// The document as "<name>.json": characters a file name can't hold become '-'.
ClientThemeStorageResult export_document(const wchar_t* directory, const ClientThemeDocument& document) noexcept {
    const u32 length = wide_length(directory, kClientThemeIoMaximumPathUnits);
    wchar_t leaf[kClientThemeCatalogFileUnits];
    int converted = document.name_bytes ? utf8_to_utf16(document.name, static_cast<int>(document.name_bytes), leaf, kClientThemeCatalogFileUnits - 8, false)
                                        : 0;
    u32 units = converted > 0 ? static_cast<u32>(converted) : 0;
    for (u32 i = 0; i < units; ++i) {
        const wchar_t c = leaf[i];
        if (c < 32 || c == L'\\' || c == L'/' || c == L':' || c == L'*' || c == L'?' || c == L'"' || c == L'<' ||
            c == L'>' || c == L'|')
            leaf[i] = L'-';
    }
    while (units && (leaf[units - 1] == L'.' || leaf[units - 1] == L' ')) --units;
    if (!units) {
        copy_bytes(leaf, L"Theme", 5 * sizeof(wchar_t));
        units = 5;
    }
    copy_bytes(leaf + units, L".json", 5 * sizeof(wchar_t));
    units += 5;
    auto* text = commit_pages<char>(kClientThemeDocumentMaximumBytes);
    if (!text) return failure(ClientThemeStorageError::memory, ERROR_NOT_ENOUGH_MEMORY);
    u32 bytes = 0;
    auto result = client_theme_document_write(document, {text, kClientThemeDocumentMaximumBytes}, &bytes).error ==
                          ClientThemeDocumentError::none
                      ? install_file(directory, length, leaf, units, {reinterpret_cast<const u8*>(text), bytes})
                      : failure(ClientThemeStorageError::document);
    pages_release(text);
    return result;
}
ClientThemeStorageResult import_file(const wchar_t* path, const FileSnapshot& expected,
                                     const ClientThemeStorageSnapshot& baseline, const wchar_t* install_directory,
                                     ClientThemeStorageSnapshot* output) noexcept {
    Workspace* workspace{};
    u32 bytes = 0;
    auto result = read_workspace(path, kClientThemeImportMaximumBytes, &expected, &workspace, &bytes);
    if (!result.ok()) return result;
    auto candidate = baseline;
    const auto defaults = client_theme_document_defaults();
    const auto parsed = client_theme_document_parse({reinterpret_cast<const char*>(workspace->record), bytes},
                                                    defaults, {workspace->structurals, kClientThemeImportMaximumBytes},
                                                    &candidate.custom);
    if (parsed.ok() && install_directory)
        result = install_copy(install_directory, path, {workspace->record, bytes});
    if (!parsed.ok()) result = document_failure(parsed);
    else if (result.ok()) {
        candidate.custom_present = true;
        candidate.custom_active = false;
        *output = candidate;
        result.unsupported_fields = parsed.unsupported_fields;
    }
    pages_release(workspace);
    return result;
}
#if defined(__ANDROID__)
// The import of an Android choice, as import_file's: its contents from its source, and its display name `name` for
// the installed copy.
ClientThemeStorageResult import_source(UploadSource content, const wchar_t* name,
                                       const ClientThemeStorageSnapshot& baseline, const wchar_t* install_directory,
                                       ClientThemeStorageSnapshot* output) noexcept {
    auto* workspace = commit_pages<Workspace>();
    if (!workspace) return failure(ClientThemeStorageError::memory, ERROR_NOT_ENOUGH_MEMORY);
    const u32 bytes = static_cast<u32>(content.bytes);
    if (!upload_source_read_all(content, {workspace->record, bytes})) {
        pages_release(workspace);
        return failure(ClientThemeStorageError::read);
    }
    auto candidate = baseline;
    const auto parsed = client_theme_document_parse({reinterpret_cast<const char*>(workspace->record), bytes},
                                                    client_theme_document_defaults(),
                                                    {workspace->structurals, kClientThemeImportMaximumBytes},
                                                    &candidate.custom);
    ClientThemeStorageResult result{};
    if (parsed.ok() && install_directory) result = install_copy(install_directory, name, {workspace->record, bytes});
    if (!parsed.ok()) result = document_failure(parsed);
    else if (result.ok()) {
        candidate.custom_present = true;
        candidate.custom_active = false;
        *output = candidate;
        result.unsupported_fields = parsed.unsupported_fields;
    }
    pages_release(workspace);
    return result;
}
#endif
bool snapshot_valid(ClientTheme builtin_theme, const BackgroundTheme& gradient,
                    const BackgroundEffectSettings* effect_profiles, const ClientThemeDocument& custom, bool present,
                    bool active) noexcept {
    if (static_cast<u8>(builtin_theme) > static_cast<u8>(ClientTheme::custom_light_gradient) ||
        !background_theme_valid(gradient) || (active && !present) ||
        (present && !client_theme_document_valid(custom)))
        return false;
    for (u32 i = 0; i < kBackgroundEffectProfileCount; ++i)
        if (!background_effect_settings_valid(effect_profiles[i])) return false;
    return true;
}
}
bool client_theme_storage_valid(const ClientThemeStorageSnapshot& value) noexcept {
    return snapshot_valid(value.builtin_theme, value.gradient, value.effect_profiles, value.custom,
                          value.custom_present, value.custom_active);
}
BackgroundTheme client_theme_document_swatch(const ClientThemeDocument& document) noexcept {
    const auto& background = document.theme.background;
    if (background_theme_valid(background) && background.color_count >= 2) return background;
    BackgroundTheme swatch = background_theme_defaults();
    swatch.colors[0] = swatch.colors[1] = background_color_pack(document.theme.base_low);
    swatch.colors[2] = 0;
    swatch.color_count = 2;
    swatch.effect = background.effect;
    swatch.speed = background.speed;
    swatch.strength = background.strength;
    swatch.density = background.density;
    return background_theme_valid(swatch) ? swatch : background_theme_defaults();
}
bool client_theme_storage_capture(ClientThemeStorageSnapshot* output, const ClientPreferences& preferences,
                                  const ClientThemeDocument& document, bool present, bool active) noexcept {
    if (!snapshot_valid(preferences.theme, preferences.gradient, preferences.effect_profiles, document,
                        present, active))
        return false;
    // The document may be the output's own.
    if (&output->custom != &document) copy_value(&output->custom, document);
    output->gradient = preferences.gradient;
    output->builtin_theme = preferences.theme;
    output->custom_present = present;
    output->custom_active = active;
    for (u32 i = 0; i < kBackgroundEffectProfileCount; ++i)
        output->effect_profiles[i] = preferences.effect_profiles[i];
    return true;
}
bool client_theme_storage_apply_theme_fields(const ClientThemeStorageSnapshot& snapshot,
                                             ClientPreferences* output) noexcept {
    if (!client_theme_storage_valid(snapshot)) return false;
    output->theme = snapshot.builtin_theme;
    output->gradient = snapshot.gradient;
    for (u32 i = 0; i < kBackgroundEffectProfileCount; ++i)
        output->effect_profiles[i] = snapshot.effect_profiles[i];
    return true;
}
ClientThemeStorageResult client_theme_storage_encode(const ClientThemeStorageSnapshot& snapshot,
                                                     Slice<u8> record, u32* bytes) noexcept {
    // The one caller (save_file) gives a fresh record of kClientThemeStorageMaximumBytes and a snapshot that
    // client_theme_io_submit_save validated.
    u32 document_bytes = 0;
    if (snapshot.custom_present) {
        const u32 room = record.count - kClientThemeStorageHeaderBytes;
        const auto written = client_theme_document_write(
            snapshot.custom, {reinterpret_cast<char*>(record.data + kClientThemeStorageHeaderBytes), room},
            &document_bytes);
        if (!written.ok()) return document_failure(written);
    }
    const u32 total = kClientThemeStorageHeaderBytes + document_bytes;
    u8 header[kClientThemeStorageHeaderBytes]{};
    copy_bytes(header, kMagic, sizeof(kMagic));
    byte_store_le32(header + 8, kClientThemeStorageVersion);
    byte_store_le32(header + 12, total);
    header[16] = static_cast<u8>((snapshot.custom_present ? 1 : 0) | (snapshot.custom_active ? 2 : 0));
    header[17] = static_cast<u8>(snapshot.builtin_theme);
    gradient_record_store(header, snapshot.gradient, snapshot.effect_profiles);
    byte_store_le32(header + 68, document_bytes);
    copy_bytes(record.data, header, sizeof(header));
    byte_store_le64(record.data + kChecksumOffset, checksum({record.data, total}));
    *bytes = total;
    return {};
}
ClientThemeStorageResult client_theme_storage_decode(ConstSlice<u8> record, Slice<u32> scratch,
                                                     ClientThemeStorageSnapshot* output) noexcept {
    // The one caller (load_file) gives the record and scratch of its own workspace and a stack output;
    // read_bytes keeps the record inside kClientThemeStorageMaximumBytes.
    if (record.count < kClientThemeStorageHeaderBytes) return failure(ClientThemeStorageError::size);
    if (!bytes_equal(record.data, kMagic, sizeof(kMagic)) ||
        byte_load_le32(record.data + 12) != record.count || (record[16] & ~3u) ||
        !reserved_zero(record, 18, 20) || !reserved_zero(record, 66, 68) ||
        !reserved_zero(record, 72, 80) || !reserved_zero(record, 88, 96))
        return failure(ClientThemeStorageError::format);
    if (byte_load_le32(record.data + 8) != kClientThemeStorageVersion)
        return failure(ClientThemeStorageError::version);
    if (byte_load_le64(record.data + kChecksumOffset) != checksum(record))
        return failure(ClientThemeStorageError::checksum);
    const u32 json_bytes = byte_load_le32(record.data + 68);
    if (json_bytes != record.count - kClientThemeStorageHeaderBytes ||
        ((record[16] & 1) != 0) != (json_bytes != 0))
        return failure(ClientThemeStorageError::format);
    ClientThemeStorageSnapshot candidate{};
    candidate.custom = client_theme_document_defaults();
    candidate.custom_present = (record[16] & 1) != 0;
    candidate.custom_active = (record[16] & 2) != 0;
    candidate.builtin_theme = static_cast<ClientTheme>(record[17]);
    gradient_record_load(record.data, &candidate.gradient, candidate.effect_profiles);
    ClientThemeStorageResult result{};
    if (json_bytes) {
        const auto parsed = client_theme_document_parse(
            {reinterpret_cast<const char*>(record.data + kClientThemeStorageHeaderBytes), json_bytes},
            candidate.custom, scratch, &candidate.custom);
        if (!parsed.ok()) return document_failure(parsed);
        result.unsupported_fields = parsed.unsupported_fields;
    }
    if (!client_theme_storage_valid(candidate)) return failure(ClientThemeStorageError::format);
    *output = candidate;
    return result;
}
ClientThemeStorageResult client_theme_storage_load_file(const wchar_t* path,
                                                        ClientThemeStorageSnapshot* output) noexcept {
    u32 length = 0;
    if (!path_length(path, &length)) return failure(ClientThemeStorageError::invalid_input);
    Workspace* workspace{};
    u32 bytes = 0;
    auto result = read_workspace(path, kClientThemeStorageMaximumBytes, nullptr, &workspace, &bytes);
    if (!result.ok()) return result;
    result = client_theme_storage_decode({workspace->record, bytes},
                                         {workspace->structurals, kClientThemeImportMaximumBytes}, output);
    pages_release(workspace);
    return result;
}
ClientThemeStorageResult client_theme_storage_save_file(
    const wchar_t* path, const ClientThemeStorageSnapshot& snapshot) noexcept {
    u32 length = 0;
    if (!path_length(path, &length)) return failure(ClientThemeStorageError::invalid_input);
    auto* record = commit_pages<u8>(kClientThemeStorageMaximumBytes);
    if (!record) return failure(ClientThemeStorageError::memory, ERROR_NOT_ENOUGH_MEMORY);
    u32 bytes = 0;
    auto result = client_theme_storage_encode(snapshot, {record, kClientThemeStorageMaximumBytes}, &bytes);
    if (result.ok()) result = write_result(file_persistence_write_atomic(path, length, {record, bytes}));
    pages_release(record);
    return result;
}
static ClientThemeStorageResult client_theme_storage_user_path(const Slice<wchar_t>& output,
                                                               bool create_directory = false) noexcept {
    // Leaves path_valid()'s four spare units.
    const DataPathResult built =
        data_path(output.data, kClientThemeIoMaximumPathUnits - 4, L"themes.bin", create_directory);
    if (!built.ok())
        return failure(built.error == DataPathError::directory ? ClientThemeStorageError::directory
                                                               : ClientThemeStorageError::path,
                       built.native_error);
    return {};
}

namespace {
bool catalog_directory_beside(const wchar_t* storage, wchar_t* output) noexcept {
    u32 length = 0;
    if (!path_length(storage, &length)) return false;
    while (length && storage[length - 1] != L'\\' && storage[length - 1] != L'/') --length;
    static constexpr wchar_t themes[] = L"themes";
    constexpr u32 units = sizeof(themes) / sizeof(wchar_t);
    if (length < 3 || length + units >= kClientThemeIoMaximumPathUnits - kClientThemeCatalogFileUnits)
        return false;
    copy_bytes(output, storage, length * sizeof(wchar_t));
    copy_bytes(output + length, themes, sizeof(themes));
    return true;
}
bool wide_less(const wchar_t* a, u32 an, const wchar_t* b, u32 bn) noexcept {
    for (u32 i = 0; i < an && i < bn; ++i) {
        const wchar_t x = ascii_lower(a[i]), y = ascii_lower(b[i]);
        if (x != y) return x < y;
    }
    return an < bn;
}
}
ClientThemeStorageResult client_theme_catalog_directory(Slice<wchar_t> output) noexcept {
    wchar_t storage[kClientThemeIoMaximumPathUnits];
    auto result = client_theme_storage_user_path({storage, kClientThemeIoMaximumPathUnits});
    if (!result.ok()) return result;
    if (!catalog_directory_beside(storage, output.data))
        return failure(ClientThemeStorageError::path, ERROR_BAD_PATHNAME);
    return {};
}
bool client_theme_catalog_path(const wchar_t* directory, const ClientThemeCatalogEntry& entry,
                               const Slice<wchar_t>& output, u32* units) noexcept {
    u32 length = 0;
    if (!path_length(directory, &length) || length + 1 + entry.file_units >= output.count) return false;
    copy_bytes(output.data, directory, length * sizeof(wchar_t));
    output.data[length] = kPathSeparator;
    copy_bytes(output.data + length + 1, entry.file, entry.file_units * sizeof(wchar_t));
    *units = length + 1 + entry.file_units;
    output.data[*units] = 0;
    return path_valid({output.data, *units});
}
ClientThemeStorageResult client_theme_catalog_remove(const ClientThemeCatalogEntry& entry) noexcept {
    wchar_t directory[kClientThemeIoMaximumPathUnits], path[kClientThemeIoMaximumPathUnits];
    u32 units = 0;
    auto result = client_theme_catalog_directory({directory, kClientThemeIoMaximumPathUnits});
    if (!result.ok()) return result;
    if (!client_theme_catalog_path(directory, entry, {path, kClientThemeIoMaximumPathUnits}, &units))
        return failure(ClientThemeStorageError::path, ERROR_BAD_PATHNAME);
    if (file_remove(path)) return {};
    const u32 native = thread_last_error();
    return native == ERROR_FILE_NOT_FOUND || native == ERROR_PATH_NOT_FOUND ? ClientThemeStorageResult{}
                                                                            : failure(ClientThemeStorageError::write, native);
}
ClientThemeStorageResult client_theme_catalog_scan(const wchar_t* directory, ClientThemeCatalog* output) noexcept {
    u32 length = 0;
    if (!path_length(directory, &length) ||
        length + 8 + kClientThemeCatalogFileUnits >= kClientThemeIoMaximumPathUnits)
        return failure(ClientThemeStorageError::invalid_input);
    Workspace* const workspace = commit_pages<Workspace>();
    if (!workspace) return failure(ClientThemeStorageError::memory, ERROR_NOT_ENOUGH_MEMORY);
    auto& catalog = *output;
    catalog.count = catalog.skipped = 0;
    DirIter scan{};
    DirEntry data{};
    ClientThemeStorageResult result{};
    if (!dir_open(&scan, directory)) {
        const u32 error = thread_last_error();
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND)
            result = failure(ClientThemeStorageError::directory, error);
    } else {
        const auto defaults = client_theme_document_defaults();
        while (dir_next(&scan, &data)) {
            static constexpr wchar_t kExtension[] = L".json";
            const u32 name_length = wide_length(data.name, 260);
            bool json = name_length > 5;
            for (u32 i = 0; json && i < 5; ++i)
                json = (data.name[name_length - 5 + i] | 0x20) == kExtension[i];
            if (!json || data.kind != FileKind::regular) continue;
            ClientThemeCatalogEntry entry{};
            while (entry.file_units < kClientThemeCatalogFileUnits && data.name[entry.file_units])
                ++entry.file_units;
            wchar_t path[kClientThemeIoMaximumPathUnits];
            u32 units = 0;
            if (entry.file_units >= kClientThemeCatalogFileUnits || catalog.count == kClientThemeCatalogCapacity) {
                ++catalog.skipped;
                continue;
            }
            copy_bytes(entry.file, data.name, entry.file_units * sizeof(wchar_t));
            if (!client_theme_catalog_path(directory, entry, {path, kClientThemeIoMaximumPathUnits}, &units)) {
                ++catalog.skipped;
                continue;
            }
            ClientThemeStorageResult read{};
            const HANDLE file = open_read(path, &read);
            u32 bytes = 0;
            u32 native = 0;
            bool parsed = false;
            if (file != INVALID_HANDLE_VALUE) {
                read = read_bytes(file, {workspace->record, kClientThemeImportMaximumBytes}, nullptr, &bytes);
                parsed = read.ok() && file_snapshot_read(file, &entry.identity, &native);
                file_close(file);
            }
            ClientThemeDocument document{};
            if (parsed)
                parsed = client_theme_document_parse({reinterpret_cast<const char*>(workspace->record), bytes},
                                                     defaults, {workspace->structurals, kClientThemeImportMaximumBytes},
                                                     &document)
                             .ok();
            if (!parsed) {
                ++catalog.skipped;
                continue;
            }
            copy_bytes(entry.name, document.name, document.name_bytes + 1);
            entry.name_bytes = document.name_bytes;
            if (bytes_equal(document.name, defaults.name, defaults.name_bytes + 1)) {
                // Unnamed documents are listed by their file name without ".json".
                const int converted = utf16_to_utf8(entry.file, static_cast<int>(entry.file_units - 5), entry.name, kClientThemeNameMaximumBytes, true);
                if (converted > 0) {
                    entry.name_bytes = static_cast<u32>(converted);
                    entry.name[entry.name_bytes] = 0;
                }
            }
            entry.base = document.base;
            entry.preview = client_theme_document_swatch(document);
            u32 at = catalog.count++;
            while (at && wide_less(entry.file, entry.file_units, catalog.entries[at - 1].file,
                                   catalog.entries[at - 1].file_units))
                --at;
            copy_bytes(&catalog.entries[at + 1], &catalog.entries[at],
                       (catalog.count - 1 - at) * static_cast<u32>(sizeof(entry)));
            copy_value(&catalog.entries[at], entry);
        }
        const u32 error = thread_last_error();
        dir_close(&scan);
        if (error != ERROR_NO_MORE_FILES) result = failure(ClientThemeStorageError::read, error);
    }
    pages_release(workspace);
    return result;
}

struct ClientThemeIoRequest {
    ClientThemeStorageSnapshot snapshot;
    FileSnapshot expected;
    wchar_t path[kClientThemeIoMaximumPathUnits];
#if defined(__ANDROID__)
    // An Android choice's import: its upload source, read in place of the file, `path` holding its display name.
    UploadSource content;
#endif
    u64 generation;
    ClientThemeIoOperation operation;
    bool install; // import: copy into the installed directory; save: export the custom document there
};
// The worker starts with a submission and exits once nothing is pending, so
// no thread (or its stack) stays parked between the rare theme loads/saves.
struct ClientThemeIo {
    SRWLOCK lock;
    HANDLE completion_event, thread; // thread: the current or last worker
    ClientThemeIoRequest pending;
    ClientThemeIoCompletion completion;
    ClientThemeCatalog* catalog; // the output of the scans (client_theme_io_submit_catalog)
    u64 next_generation, active_generation;
    bool pending_ready, completion_ready, active_cancelled, stopping, running;
};
namespace {
bool reject(u32 error) noexcept {
    SetLastError(error);
    return false;
}
void release_io(ClientThemeIo* io) noexcept {
    if (io->thread) thread_close(static_cast<Thread*>(io->thread));
    if (io->completion_event) waitable_close(io->completion_event);
    heap_free(io);
}
u32 io_work(void* opaque) noexcept {
    auto* io = static_cast<ClientThemeIo*>(opaque);
    for (;;) {
        AcquireSRWLockExclusive(&io->lock);
        if (!io->pending_ready) {
            io->running = false; // the next submission starts a new worker
            ReleaseSRWLockExclusive(&io->lock);
            return 0;
        }
        const ClientThemeIoRequest request = io->pending;
        ClientThemeCatalog* const catalog = io->catalog;
#if defined(__ANDROID__)
        io->pending.content = {}; // the request holds the source now
#endif
        io->pending_ready = false;
        io->active_generation = request.generation;
        io->active_cancelled = false;
        ReleaseSRWLockExclusive(&io->lock);
        ClientThemeIoCompletion completed{};
        completed.generation = request.generation;
        completed.operation = request.operation;
        wchar_t path[kClientThemeIoMaximumPathUnits];
        wchar_t directory[kClientThemeIoMaximumPathUnits];
        const bool import = request.operation == ClientThemeIoOperation::import_document;
        if (!import || request.install) {
            completed.result = client_theme_storage_user_path(
                {path, kClientThemeIoMaximumPathUnits},
                request.operation == ClientThemeIoOperation::save || request.install);
            if (completed.result.ok() && (request.install || request.operation == ClientThemeIoOperation::catalog) &&
                !catalog_directory_beside(path, directory))
                completed.result = failure(ClientThemeStorageError::path, ERROR_BAD_PATHNAME);
        }
        if (completed.result.ok()) {
#if defined(__ANDROID__)
            if (import && request.content.context)
                completed.result = import_source(request.content, request.path, request.snapshot,
                                                 request.install ? directory : nullptr, &completed.snapshot);
            else if (import)
#else
            if (import)
#endif
                completed.result = import_file(request.path, request.expected, request.snapshot,
                                               request.install ? directory : nullptr, &completed.snapshot);
            else if (request.operation == ClientThemeIoOperation::catalog)
                completed.result = client_theme_catalog_scan(directory, catalog);
            else if (request.operation == ClientThemeIoOperation::save) {
                completed.snapshot = request.snapshot;
                completed.result = client_theme_storage_save_file(path, request.snapshot);
                if (completed.result.ok() && request.install && request.snapshot.custom_present)
                    completed.result = export_document(directory, request.snapshot.custom);
            } else completed.result = client_theme_storage_load_file(path, &completed.snapshot);
        }
#if defined(__ANDROID__)
        upload_source_release(request.content);
#endif
        AcquireSRWLockExclusive(&io->lock);
        if (!io->active_cancelled) {
            io->completion = completed;
            io->completion_ready = true;
            event_set(io->completion_event);
        }
        io->active_generation = 0;
        io->active_cancelled = false;
        ReleaseSRWLockExclusive(&io->lock);
    }
}
// Queues an operation in place of a queued one. Only an import reads the path and the expected file, and only an
// import (its baseline) and a save read the snapshot; the others pass none. With run_here, no worker starts: when none
// runs, *run_here tells the caller to run io_work itself.
#if defined(__ANDROID__)
// An Android choice's import also passes its source, which the queued request holds.
bool submit(ClientThemeIo* io, ClientThemeIoOperation operation, const ClientThemeStorageSnapshot* snapshot,
            bool install, u64* generation, ConstSlice<wchar_t> path = {},
            const FileSnapshot* expected = nullptr, bool* run_here = nullptr, UploadSource content = {}) noexcept {
#else
bool submit(ClientThemeIo* io, ClientThemeIoOperation operation, const ClientThemeStorageSnapshot* snapshot,
            bool install, u64* generation, ConstSlice<wchar_t> path = {},
            const FileSnapshot* expected = nullptr, bool* run_here = nullptr) noexcept {
#endif
    AcquireSRWLockExclusive(&io->lock);
    if (io->stopping) {
        ReleaseSRWLockExclusive(&io->lock);
        return reject(ERROR_OPERATION_ABORTED);
    }
    if (!io->running && run_here) {
        *run_here = true;
    } else if (!io->running) {
        // The previous worker (if any) has exited or is returning.
        const HANDLE thread = thread_start(io_work, io, 256u * 1024u, nullptr);
        if (!thread) {
            const u32 error = thread_last_error();
            ReleaseSRWLockExclusive(&io->lock);
            return reject(error);
        }
        if (io->thread) thread_close(static_cast<Thread*>(io->thread));
        io->thread = thread;
    }
    io->running = true;
    auto& pending = io->pending;
    if (snapshot) copy_value(&pending.snapshot, *snapshot);
    if (expected) pending.expected = *expected;
    copy_bytes(pending.path, path.data, path.count * sizeof(wchar_t));
    pending.path[path.count] = 0;
    pending.operation = operation;
    pending.install = install;
#if defined(__ANDROID__)
    // A queued request that this one replaces lets its source go.
    if (io->pending_ready) upload_source_release(pending.content);
    upload_source_retain(content);
    pending.content = content;
#endif
    io->pending.generation = ++io->next_generation;
    io->pending_ready = true;
    *generation = io->next_generation;
    ReleaseSRWLockExclusive(&io->lock);
    return true;
}
}
bool client_theme_io_create(ClientThemeIo** output) noexcept {
    auto* io =
        static_cast<ClientThemeIo*>(heap_allocate(sizeof(ClientThemeIo), true));
    if (!io) return reject(ERROR_NOT_ENOUGH_MEMORY);
    io->completion_event = event_create(true, false);
    if (!io->completion_event) {
        const u32 error = thread_last_error();
        release_io(io);
        return reject(error);
    }
    *output = io;
    return true;
}
bool client_theme_io_load(ClientThemeIo* io, u64* generation) noexcept {
    bool run_here = false;
    if (!submit(io, ClientThemeIoOperation::load, nullptr, false, generation, {}, nullptr, &run_here))
        return false;
    if (run_here) io_work(io);
    return true;
}
bool client_theme_io_submit_import(ClientThemeIo* io, ConstSlice<wchar_t> path,
                                   const FileSnapshot& expected, const ClientThemeStorageSnapshot& baseline,
                                   bool install, u64* generation) noexcept {
    if (!path_valid(path) || !expected.bytes || expected.bytes > kClientThemeImportMaximumBytes ||
        expected.identity.reserved)
        return reject(ERROR_INVALID_PARAMETER);
    return submit(io, ClientThemeIoOperation::import_document, &baseline, install, generation, path, &expected);
}
#if defined(__ANDROID__)
bool client_theme_io_submit_import_source(ClientThemeIo* io, UploadSource content, ConstSlice<wchar_t> name,
                                          const ClientThemeStorageSnapshot& baseline, bool install,
                                          u64* generation) noexcept {
    // The name becomes the installed copy's file name: one name, without a folder.
    if (!upload_source_valid(content) || content.bytes > kClientThemeImportMaximumBytes || !name.data || !name.count ||
        name.count >= kClientThemeCatalogFileUnits)
        return reject(ERROR_INVALID_PARAMETER);
    for (u32 i = 0; i < name.count; ++i)
        if (name[i] < 32 || name[i] == L'/' || name[i] == L'\\') return reject(ERROR_INVALID_PARAMETER);
    FileSnapshot expected{};
    expected.bytes = content.bytes;
    return submit(io, ClientThemeIoOperation::import_document, &baseline, install, generation, name, &expected,
                  nullptr, content);
}
#endif
bool client_theme_io_submit_save(ClientThemeIo* io, const ClientThemeStorageSnapshot& snapshot, bool export_document,
                                 u64* generation) noexcept {
    return submit(io, ClientThemeIoOperation::save, &snapshot, export_document, generation);
}
bool client_theme_io_submit_catalog(ClientThemeIo* io, ClientThemeCatalog* output, u64* generation) noexcept {
    AcquireSRWLockExclusive(&io->lock);
    io->catalog = output;
    ReleaseSRWLockExclusive(&io->lock);
    return submit(io, ClientThemeIoOperation::catalog, nullptr, false, generation);
}
HANDLE client_theme_io_completion_event(const ClientThemeIo* io) noexcept {
    return io ? io->completion_event : nullptr;
}
bool client_theme_io_poll(ClientThemeIo* io, ClientThemeIoCompletion* completion) noexcept {
    AcquireSRWLockExclusive(&io->lock);
    const bool ready = io->completion_ready;
    if (ready) {
        *completion = io->completion;
        io->completion_ready = false;
        event_reset(io->completion_event);
    }
    ReleaseSRWLockExclusive(&io->lock);
    return ready;
}
bool client_theme_io_completion_pending(ClientThemeIo* io) noexcept {
    // Runs on every main-loop wake. The worker publishes the completion under the lock and then sets the manual-reset
    // completion event, which stays set until client_theme_io_poll consumes the completion (under the lock), so a
    // read that misses a just-published completion is repaired by the next wake.
    return *static_cast<const volatile bool*>(&io->completion_ready);
}
void client_theme_io_cancel(ClientThemeIo* io, u64 generation) noexcept {
    AcquireSRWLockExclusive(&io->lock);
#if defined(__ANDROID__)
    if (io->pending_ready && io->pending.generation == generation) {
        upload_source_release(io->pending.content);
        io->pending.content = {};
    }
#endif
    if (io->pending_ready && io->pending.generation == generation) io->pending_ready = false;
    if (io->active_generation == generation) io->active_cancelled = true;
    if (io->completion_ready && io->completion.generation == generation) {
        io->completion_ready = false;
        event_reset(io->completion_event);
    }
    ReleaseSRWLockExclusive(&io->lock);
}
bool client_theme_io_stop(ClientThemeIo** output, u32 timeout) noexcept {
    auto* io = *output;
    if (!io) return true;
    AcquireSRWLockExclusive(&io->lock);
    io->stopping = true; // no new worker starts; a running one drains and exits
    const HANDLE thread = io->thread;
    ReleaseSRWLockExclusive(&io->lock);
    if (thread && !thread_wait(static_cast<Thread*>(thread), timeout)) return reject(WAIT_TIMEOUT);
    release_io(io);
    *output = nullptr;
    return true;
}
}
