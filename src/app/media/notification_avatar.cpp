// Where a desktop notification's author avatar is written (requests_message.cpp writes and names it).
#include "media.hpp"
#include "maicord/core/data_path.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/win32_kernel.hpp"
#include "maicord/os/file.hpp"

namespace maicord::app_detail {
namespace {

// The files the folder keeps: past it, the oldest goes before a new one is written.
constexpr u32 kKeptAvatars = 64;
constexpr u32 kName = 21; // after "notification-avatars\"

// Before a new file of `user` (its name in path from `name`): removes the user's other files (an older avatar) and,
// when the folder holds kKeptAvatars others, the one written longest ago.
void make_room(wchar_t* path, u32 name) noexcept {
    path[name - 1] = 0;
    DirIter files{};
    const bool opened = dir_open(&files, path);
    path[name - 1] = kPathSeparator;
    if (!opened) return;
    wchar_t file[MAX_PATH];
    copy_bytes(file, path, name * static_cast<u32>(sizeof(wchar_t)));
    wchar_t oldest[260]{};
    u64 oldest_write = ~u64{0};
    u32 kept = 0;
    DirEntry entry;
    while (dir_next(&files, &entry)) {
        u32 length = name;
        file[length] = 0;
        if (entry.kind != FileKind::regular || !wide_append(file, MAX_PATH, &length, entry.name)) continue;
        // "<user>-": the first 17 characters name the user.
        if (bytes_equal(entry.name, path + name, 17 * sizeof(wchar_t))) {
            file_remove(file);
            continue;
        }
        ++kept;
        if (entry.last_write < oldest_write) {
            oldest_write = entry.last_write;
            copy_bytes(oldest, entry.name, sizeof(oldest));
        }
    }
    dir_close(&files);
    u32 length = name;
    file[length] = 0;
    if (kept >= kKeptAvatars && oldest[0] && wide_append(file, MAX_PATH, &length, oldest))
        file_remove(file);
}

} // namespace

u32 application_notification_avatar_path(u64 user_id, u32 variant, wchar_t* path, bool create) noexcept {
    // The files can be made again: they live in the cache directory ($XDG_CACHE_HOME/maicord on Linux). With
    // create_parents, cache_path makes the directories that hold the file.
    wchar_t relative[] = L"notification-avatars\\0000000000000000-00000000.png";
    for (u32 i = 0; i < 16; ++i)
        relative[kName + i] = L"0123456789abcdef"[(user_id >> ((15 - i) * 4)) & 15];
    for (u32 i = 0; i < 8; ++i)
        relative[kName + 17 + i] = L"0123456789abcdef"[(variant >> ((7 - i) * 4)) & 15];
    const DataPathResult located = cache_path(path, MAX_PATH, relative, create);
    if (!located.ok()) return 0;
    if (create)
        make_room(path, located.length - (static_cast<u32>(sizeof(relative) / sizeof(wchar_t)) - 1 - kName));
    return located.length;
}

} // namespace maicord::app_detail
