#pragma once

#include "maicord/core/slice.hpp"
#include "maicord/core/module.hpp"

// Data that ships inside the executable and is read by a numeric id: the RCDATA resources of the PE image on Windows
// (inline, config/notification_sounds.rc.in lists them), tables of data linked into the ELF image on Linux
// (src/core/linux/resource.cpp). The bytes are read-only and live as long as the image.

namespace maicord {

#if defined(_WIN32)
// The resource `id` of type `type` (RCDATA unless given) in `module`, an image mapped with its resources (the callers
// give module_image()), empty when there is none. The PE resource tree (types, ids, languages; id entries follow the
// named ones) is read in place, and the first language is taken, as FindResourceW takes a resource stored in one.
inline ConstSlice<u8> program_resource(HMODULE module, u32 id, u32 type = 10) noexcept {
    const auto* image = reinterpret_cast<const u8*>(module);
    const auto word = [](const u8* at) noexcept { return *reinterpret_cast<const u32*>(at); };
    const u8* const root = image + word(image + word(image + 0x3C) + 0x98); // PE32+ data directory 2
    const u8* node = root;
    const u32 path[] = {type, id, 0};
    for (const u32 key : path) {
        const u8* entry = node + 16 + (word(node + 12) & 0xFFFF) * 8;
        const u8* const end = entry + (word(node + 12) >> 16) * 8;
        while (key && entry != end && word(entry) != key)
            entry += 8;
        if (entry == end)
            return {};
        node = root + (word(entry + 4) & 0x7FFFFFFF);
    }
    return {image + word(node), word(node + 4)}; // IMAGE_RESOURCE_DATA_ENTRY: the RVA and size of the bytes
}
#else
// The resource `id`; `module` is ignored (the image has one table), empty when there is none.
ConstSlice<u8> program_resource(HMODULE module, u32 id) noexcept;
#endif

} // namespace maicord
