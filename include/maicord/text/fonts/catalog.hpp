#pragma once
#include "maicord/text/fonts/family.hpp"
#include "maicord/text/fonts/store.hpp"
#include "maicord/core/win32_records.hpp"
namespace maicord {
// One physical face (file plus collection index) with its resolved WWS family
// name and candidate list, built by the host from a face it just opened. The
// arrays are the host's and stay alive and unchanged while the catalog is used;
// the host sizes them from `count` and `axis_count`, so no reader validates them.
// Candidate i has properties[i] and settings [i*axis_count, (i+1)*axis_count).
// coverage, null until the host keeps one, is the face's sfnt_cmap_coverage: a fallback decision tests it without
// opening the file again.
// Accepted files are <4 GiB; `path` is NUL terminated. Views keep no mappings or handles.
struct NativeFontCatalog {
    NativeFontFileStamp stamp;const wchar_t* path;ConstSlice<u16> name;
    const NativeFontProperties* properties;const FontAxisSetting* settings;
    u32 face_index,count,axis_count;const u8* coverage;
};
constexpr ConstSlice<FontAxisSetting> native_font_catalog_settings(const NativeFontCatalog& c,u32 candidate) noexcept {return {c.settings+candidate*c.axis_count,c.axis_count};}
// Check a catalog against the stamp its file has now (native_font_acquire's for the catalog's path). A changed
// identity, size, write or change time returns ERROR_RETRY.
NativeFontResult native_font_catalog_validate(const NativeFontCatalog&,const NativeFontFileStamp& current) noexcept;
static_assert(sizeof(NativeFontCatalog)==112);
}
