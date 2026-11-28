// Where a desktop notification's author avatar is written (requests_message.cpp writes and names it).
#include "media.hpp"
#include "maicord/core/data_path.hpp"
#include "maicord/core/win32_kernel.hpp"
#include "maicord/os/file.hpp"

namespace maicord::app_detail {
namespace {

// A path being built in place; every piece stops at the end of the buffer.
struct PathBuilder {
    wchar_t* path;
    u32 used;
    __declspec(noinline) void append(const wchar_t* text) noexcept {
        while (*text && used + 1 < MAX_PATH)
            path[used++] = *text++;
        path[used] = 0;
    }
    __declspec(noinline) void append_hex(u64 value, u32 digits) noexcept {
        for (u32 i = digits; i-- && used + 1 < MAX_PATH;)
            path[used++] = L"0123456789abcdef"[(value >> (i * 4)) & 15];
        path[used] = 0;
    }
};

} // namespace

u32 application_notification_avatar_path(u64 user_id, u32 variant, wchar_t* path, bool create) noexcept {
#if defined(_WIN32)
    const u32 base = local_data_root(path, MAX_PATH);
    if (!base || base >= MAX_PATH - 96)
        return 0;
    PathBuilder builder{path, base};
    if (path[builder.used - 1] != L'\\')
        builder.append(L"\\");
    builder.append(L"MaiCord");
    const u32 application_end = builder.used;
    builder.append(L"\\notification-avatars");
    const u32 directory_end = builder.used;
#else
    // The files can be made again: they live in the cache directory ($XDG_CACHE_HOME/maicord/notification-avatars).
    (void)create;
    const DataPathResult directory = cache_path(path, MAX_PATH - 32, L"notification-avatars", true);
    if (!directory.ok())
        return 0;
    PathBuilder builder{path, directory.length};
#endif
    builder.append(L"\\");
    builder.append_hex(user_id, 16);
    builder.append(L"-");
    builder.append_hex(variant, 8);
    builder.append(L".png");
#if defined(_WIN32)
    if (create) {
        // Only a new file needs its two directories. An avatar file that is there costs no create call.
        path[application_end] = 0;
        dir_create(path);
        path[application_end] = L'\\';
        path[directory_end] = 0;
        dir_create(path);
        path[directory_end] = L'\\';
    }
#endif
    return builder.used;
}

} // namespace maicord::app_detail
