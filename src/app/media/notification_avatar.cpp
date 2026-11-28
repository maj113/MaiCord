// Where a desktop notification's author avatar is written (requests_message.cpp writes and names it).
#include "media.hpp"
#include "maicord/core/data_path.hpp"
#include "maicord/core/win32_kernel.hpp"

namespace maicord::app_detail {

u32 application_notification_avatar_path(u64 user_id, u32 variant, wchar_t* path, bool create) noexcept {
    // The files can be made again: they live in the cache directory ($XDG_CACHE_HOME/maicord on Linux). With
    // create_parents, cache_path makes the directories that hold the file.
    wchar_t relative[] = L"notification-avatars\\0000000000000000-00000000.png";
    constexpr u32 kName = 21; // after "notification-avatars\"
    for (u32 i = 0; i < 16; ++i)
        relative[kName + i] = L"0123456789abcdef"[(user_id >> ((15 - i) * 4)) & 15];
    for (u32 i = 0; i < 8; ++i)
        relative[kName + 17 + i] = L"0123456789abcdef"[(variant >> ((7 - i) * 4)) & 15];
    const DataPathResult located = cache_path(path, MAX_PATH, relative, create);
    return located.ok() ? located.length : 0;
}

} // namespace maicord::app_detail
