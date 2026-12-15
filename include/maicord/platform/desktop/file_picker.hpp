#pragma once
#include "maicord/core/slice.hpp"
#include "maicord/platform/desktop/file_identity.hpp"
#include "maicord/platform/desktop/clipboard_attachment.hpp"
#include "maicord/core/win32_types.hpp"
#include "maicord/platform/window/dropped_files.hpp"
#include "maicord/platform/window/window.hpp"
namespace maicord {
inline constexpr u32 kNativeFilePickerMaximumFiles = 64;
inline constexpr u32 kNativeFilePickerMaximumPathUnits = 32767;
enum class NativeFilePickerPhase : u8 { empty, starting, showing, complete };
enum class NativeFilePickerError : u8 { none, invalid_input, memory, thread, com, dialog, cancelled, capacity, path };
struct NativeFilePickerResult {
    u32 count;
    u32 native_error;
    NativeFilePickerError error;
    NativeFilePickerPhase phase;
    // With native_error ERROR_FILE_TOO_LARGE from a clipboard paste: the byte count of the file or image over the
    // allowance (zero when unknown); native_file_picker_oversize_name names it.
    u64 oversize_bytes;
    bool ok() const noexcept { return phase == NativeFilePickerPhase::complete && error == NativeFilePickerError::none; }
};
struct NativeFilePicker {
    HANDLE thread;
    HANDLE notification;
    void* runtime;
    volatile LONG phase;
};
struct NativeFileSaveSelection {
    ConstSlice<wchar_t> path;
    FileSnapshot destination;
    bool destination_exists;
    bool overwrite_authorized;
};
// Reuses the dedicated dialog STA. An existing destination has already passed
// the native overwrite prompt; the worker snapshots the chosen file.
NativeFilePickerError native_file_picker_save_start(NativeFilePicker*, Window owner,
    Utf8View default_filename, Utf8View title = {}) noexcept;
bool native_file_picker_save_selection(const NativeFilePicker*, NativeFileSaveSelection*) noexcept;
// A dedicated STA thread runs the Windows dialog and holds its COM objects. The
// calling thread starts/polls/cancels/releases this object; no filesystem/Shell work runs there.
// Every selected absolute UTF-16 path is kept until release. Selection is
// all-or-nothing: exceeding maximum_files returns capacity, never a partial list.
NativeFilePickerError native_file_picker_start(NativeFilePicker* picker, Window owner,
    u32 maximum_files, Utf8View title = {}) noexcept;
// Accepts dropped files without enumerating paths or opening files on the caller thread. Success transfers them to
// the worker, which releases them once (dropped_files_release). On failure the caller still owns them.
// Uses the same batch result/cancel/release contract as the dialog.
NativeFilePickerError native_file_picker_take_drop(NativeFilePicker* picker, DroppedFiles* drop,
    u32 maximum_files) noexcept;
NativeFilePickerError native_file_picker_take_clipboard(NativeFilePicker* picker, ClipboardCapture* input,
    u32 maximum_files, u64 maximum_bytes) noexcept;
// Virtual clipboard files expose a filename and borrowed source instead of a path.
ConstSlice<wchar_t> native_file_picker_filename(const NativeFilePicker* picker, u32 index) noexcept;
UploadSource native_file_picker_source(const NativeFilePicker* picker, u32 index) noexcept;
// The clipboard attachment refused for size ("image.png" for a pasted image); valid until release.
ConstSlice<wchar_t> native_file_picker_oversize_name(const NativeFilePicker* picker) noexcept;
NativeFilePickerResult native_file_picker_status(const NativeFilePicker* picker) noexcept;
ConstSlice<wchar_t> native_file_picker_path(const NativeFilePicker* picker, u32 index) noexcept;
bool native_file_picker_snapshot(const NativeFilePicker* picker, u32 index, FileSnapshot* output) noexcept;
void native_file_picker_cancel(NativeFilePicker* picker) noexcept;
// Nonblocking with timeout=0. False keeps all worker-owned storage alive.
bool native_file_picker_release(NativeFilePicker* picker, u32 timeout_ms = 0) noexcept;
// Shared absolute-path validation for dialog, drop and clipboard files; no disk I/O.
bool native_file_picker_valid_path(ConstSlice<wchar_t> path) noexcept;
#if defined(__ANDROID__)
// Android: the system Photo Picker (images and videos, no storage permission) where native_file_picker_start shows the
// documents picker; the same result contract. Every Android choice is a source with its file name, never a path.
NativeFilePickerError native_file_picker_start_media(NativeFilePicker* picker, u32 maximum_files) noexcept;
// The answer to the pickers' startActivityForResult (MainActivity.onActivityResult with this request code, main thread).
inline constexpr int kNativeFilePickerRequest = 2;
void native_file_picker_android_result(int result, jobject data) noexcept;
// Data Saving Mode and Video Uploads (ClientPreferences::data_saving, video_uploads), which the pickers read on the main
// thread when choices arrive: photos and videos convert before they are published, as Discord mobile converts them
// (src/platform/desktop/android/upload_image.hpp, upload_video.hpp).
void native_file_picker_android_preferences(const bool* data_saving, const u8* video_uploads) noexcept;
// The terms of the next choices: the channel's upload allowance, and whether the account's Nitro uploads videos in
// higher quality. Set before a picker starts or takes a paste.
void native_file_picker_android_upload_terms(u64 limit, bool video_perk) noexcept;
// The share of a converting picker's choices done, in thousandths; ~0u when the picker converts nothing.
u32 native_file_picker_android_progress(const NativeFilePicker* picker) noexcept;
#endif
}

