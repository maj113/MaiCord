#pragma once

// The content other apps hand MaiCord as content:// URIs: the Photo Picker's and the documents picker's choices, an
// image on the clipboard, the streams of a share and the keyboard's inserted images. Each is opened at once, while the
// read grant holds (it can end with the intent), with ContentResolver.openFileDescriptor; the descriptor is detached
// from Java and read by native code (pread), so no copy is made in Java or on disk. The Android ClipboardCapture is a
// list of them; the file picker (file_picker.cpp) turns one into upload sources.

#include "maicord/platform/desktop/upload_source.hpp"
#include "maicord/platform/window/clipboard.hpp"

#include "content_name.hpp"
#include "framework.hpp"

namespace maicord {

// Composer attachments stop at 10; a share of more is refused whole, as a paste of too many files is.
inline constexpr u32 kAndroidContentCapacity = 16;

struct AndroidContent {
    int fd;
    u64 bytes;
    u32 name_units;
    wchar_t name[kAndroidContentNameUnits];
};

struct ClipboardCapture {
    u32 count;
    bool too_many;
    AndroidContent items[kAndroidContentCapacity];
};

// A new, empty capture (null when out of memory); clipboard_capture_release frees it and closes its descriptors.
ClipboardCapture* android_content_capture() noexcept;
// Opens `uri` (android.net.Uri) for reading into the capture, named by its OpenableColumns display name. A uri that
// does not open as a regular file (a provider that streams through a pipe) or a full capture leaves the capture as it
// is (a full one is marked too_many). Main thread or any attached thread.
bool android_content_add(ClipboardCapture* capture, jobject uri) noexcept;
// The item's descriptor as an upload source that reads it with pread; the source owns and closes it.
UploadSource android_content_source(AndroidContent* item) noexcept;

} // namespace maicord
