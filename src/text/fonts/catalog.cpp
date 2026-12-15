#include "maicord/text/fonts/catalog.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/win32_error.hpp"
#include <stddef.h>
namespace maicord {
static_assert(sizeof(Win32FileTime)==sizeof(FILETIME)&&alignof(Win32FileTime)==alignof(FILETIME)&&
              offsetof(Win32FileTime,dwHighDateTime)==offsetof(FILETIME,dwHighDateTime));
static_assert(sizeof(Win32FileId128)==sizeof(FILE_ID_128)&&sizeof(Win32FileIdInfo)==sizeof(FILE_ID_INFO)&&
              alignof(Win32FileIdInfo)==alignof(FILE_ID_INFO)&&offsetof(Win32FileIdInfo,FileId)==offsetof(FILE_ID_INFO,FileId));
// The stamp's fields fill its 48 bytes: one comparison covers them.
NativeFontResult native_font_catalog_validate(const NativeFontCatalog& c,const NativeFontFileStamp& current) noexcept {
    if(!bytes_equal(&c.stamp,&current,sizeof(current)))return {NativeFontError::io,SfntStatus::ok,ERROR_RETRY};
    return {};
}
}
