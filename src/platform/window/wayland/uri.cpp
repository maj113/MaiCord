#include "maicord/core/heap.hpp"
#include "maicord/platform/dbus/file_chooser.hpp"
#include "maicord/platform/window/wayland/uri.hpp"
#include "maicord/sys/linux/path.hpp"

namespace maicord::wayland {
namespace {

constexpr u32 kPathCapacity = 4096;

bool starts_with(const char* text, u32 length, const char* prefix) noexcept {
    u32 i = 0;
    for (; prefix[i]; ++i)
        if (i >= length || text[i] != prefix[i]) return false;
    return true;
}

} // namespace

DroppedFiles* uri_list_files(const u8* text, u32 bytes) noexcept {
    DroppedFiles* files = static_cast<DroppedFiles*>(heap_allocate(sizeof(DroppedFiles), true));
    if (!files) return nullptr;
    // UTF-16 never has more units than the UTF-8 it came from has bytes.
    files->characters = static_cast<wchar_t*>(heap_allocate((bytes + 1) * sizeof(wchar_t)));
    if (!files->characters) {
        heap_free(files);
        return nullptr;
    }
    u32 used = 0;
    u32 line = 0;
    bool first_line = true;
    while (line < bytes && files->count < kMaxDroppedFiles) {
        u32 end = line;
        while (end < bytes && text[end] != '\n' && text[end] != '\r') ++end;
        const char* entry = reinterpret_cast<const char*>(text + line);
        const u32 length = end - line;
        // x-special/gnome-copied-files starts with its verb line.
        const bool gnome_verb = first_line && (starts_with(entry, length, "copy") || starts_with(entry, length, "cut"));
        first_line = false;
        if (length != 0 && entry[0] != '#' && !gnome_verb) {
            char path[kPathCapacity];
            if (dbus::file_uri_to_path(entry, length, path, kPathCapacity)) {
                const u32 units = path_from_utf8(path, files->characters + used, bytes + 1 - used);
                if (units != 0) {
                    files->start[files->count] = used;
                    files->length[files->count] = units;
                    ++files->count;
                    used += units + 1;  // path_from_utf8 wrote a terminator: leave it
                }
            }
        }
        line = end;
        while (line < bytes && (text[line] == '\n' || text[line] == '\r')) ++line;
    }
    if (files->count == 0) {
        heap_free(files->characters);
        heap_free(files);
        return nullptr;
    }
    return files;
}

} // namespace maicord::wayland
