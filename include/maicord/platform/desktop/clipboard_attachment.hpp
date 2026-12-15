#pragma once
#include "maicord/platform/desktop/upload_source.hpp"
#include "maicord/platform/window/clipboard.hpp"
#include "maicord/core/win32_types.hpp"
#if defined(__ANDROID__)
#include "maicord/sys/android/jni.hpp"
#endif

struct IStream;
namespace maicord {
// sequence is the Win32 clipboard sequence at capture (zero for providers that
// are not the live clipboard); image formats fall back to the Win32 clipboard
// only while it still holds the captured contents.
#if defined(_WIN32)
struct ClipboardCapture { IStream* object; DWORD sequence; };
void clipboard_attachment_release(ClipboardCapture* input) noexcept;
void clipboard_attachment_shutdown() noexcept;
#else
// A capture on Linux is the window backend's own (platform/window/clipboard.hpp): it holds no system object that
// outlives the application, so there is nothing to shut down.
inline void clipboard_attachment_shutdown() noexcept {}
#endif
#if defined(__ANDROID__)
// Android: content another app hands over (a share's streams, an image the keyboard inserts) is offered as the next
// attachment: clipboard_capture_attachment takes it before the clipboard's, so the composer attaches it with its paste.
// `uri` is an android.net.Uri, opened at once (false when it does not open); main thread.
bool clipboard_android_offer(jobject uri) noexcept;
// Drops what was offered and not taken.
void clipboard_android_withdraw() noexcept;
#endif
// The attachment that exceeded `maximum_bytes`, as far as the clipboard states it: its byte count and name (a
// pasted image is "image.png"). Zero bytes when nothing was refused for size.
struct ClipboardAttachmentOversize { u64 bytes; u32 name_units; wchar_t name[260]; };
#if defined(_WIN32)
// Called on an initialized MTA. Successful visit transfers one source reference. A named file or image refused
// for size returns ERROR_FILE_TOO_LARGE and is recorded in `oversize` (a path the visitor refuses is the visitor's to
// record).
using ClipboardAttachmentVisitor = bool (*)(void*, ConstSlice<wchar_t> path,
    ConstSlice<wchar_t> filename, UploadSource source) noexcept;
DWORD clipboard_attachment_visit(ClipboardCapture* input, u32 maximum_files, u64 maximum_bytes,
    ClipboardAttachmentVisitor visitor, void* context, u32* count,
    ClipboardAttachmentOversize* oversize) noexcept;
// Records a file refused for size in `oversize`; a name past the record's capacity is cut. The file picker records the
// files its visitor refuses with it.
void clipboard_attachment_note_oversize(ClipboardAttachmentOversize* oversize, ConstSlice<wchar_t> name,
    u64 bytes) noexcept;
#endif
}
