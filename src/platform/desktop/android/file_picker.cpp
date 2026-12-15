// platform/desktop/file_picker.hpp on Android. The dialogs are the system's: the documents picker
// (ACTION_OPEN_DOCUMENT) and the Photo Picker (ACTION_PICK_IMAGES); neither needs a storage permission. The activity
// starts them for a result on the main thread, which is the UI thread, and its onActivityResult (entry.cpp) brings the
// chosen content URIs, opened at once into descriptors (content.hpp): each choice is an upload source with its display
// name, never a path. A paste (and what a share or the keyboard offers) arrives the same way, already opened. Saving
// shows no dialog: the file goes to the shared Download folder under its own name (" (1)" added when the name is
// taken), which an app may write without a permission since Android 11; the system's media scan lists it in Files.
// Everything runs on the main thread, so each result is published when it arrives, but for photos: Discord mobile
// converts them before their upload (upload_image.hpp), which a thread of the picker does before it publishes.
#include "maicord/platform/desktop/file_picker.hpp"
#include "maicord/core/decimal.hpp"
#include "maicord/core/heap.hpp"
#include "maicord/core/interlocked.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/utf.hpp"
#include "maicord/os/linux/interlocked.hpp"
#include "maicord/core/win32_error.hpp"
#include "maicord/os/text.hpp"
#include "maicord/os/thread.hpp"
#include "maicord/os/wait.hpp"
#include "maicord/sys/linux/calls.hpp"

#include "content.hpp"
#include "upload_image.hpp"
#include "upload_image_plan.hpp"
#include "upload_video.hpp"

namespace maicord {
namespace {

constexpr jint kResultOk = -1; // Activity.RESULT_OK
constexpr u32 kPathUnits = 1024;
constexpr const char* kIntent = "android/content/Intent";

struct Runtime {
    NativeFilePickerResult result;
    u32 maximum_files;
    bool save;
    UploadSource sources[kAndroidContentCapacity];
    FileSnapshot snapshots[kAndroidContentCapacity];
    ConstSlice<wchar_t> filenames[kAndroidContentCapacity];
    wchar_t names[kAndroidContentCapacity][kAndroidContentNameUnits];
    ClipboardAttachmentOversize oversize;
    ConstSlice<wchar_t> path;
    wchar_t path_text[kPathUnits];
    // The choices the converter thread converts (upload_image.hpp, upload_video.hpp) before it publishes them, and the
    // thread, which stops converting once `abandoned` is set. `low`: Data Saving Mode on a cellular network. The
    // videos' quality and the upload allowance they are held to; `converted` choices are done, and the current one
    // has `progress` thousandths done.
    Thread* converter;
    LONG abandoned;
    bool low;
    UploadVideoQuality video_quality;
    u64 limit;
    LONG converted;
    LONG progress;
    u32 content_count;
    AndroidContent content[kAndroidContentCapacity];
};

// The picker the shown system picker answers; the activity shows one at a time.
NativeFilePicker* g_waiting;
// Data Saving Mode and Video Uploads (native_file_picker_android_preferences), and the terms of the next choices
// (native_file_picker_android_upload_terms), read on the main thread.
const bool* g_data_saving;
const u8* g_video_uploads;
u64 g_limit;
bool g_video_perk;

Runtime* runtime_of(const NativeFilePicker* picker) noexcept {
    return static_cast<Runtime*>(picker->runtime);
}

void publish(NativeFilePicker* picker, NativeFilePickerResult outcome) noexcept {
    Runtime* runtime = runtime_of(picker);
    if (outcome.error != NativeFilePickerError::none) {
        outcome.count = 0;
        for (UploadSource& source : runtime->sources) {
            upload_source_release(source);
            source = {};
        }
    }
    outcome.phase = NativeFilePickerPhase::complete;
    runtime->result = outcome;
    InterlockedExchange(&picker->phase, static_cast<LONG>(NativeFilePickerPhase::complete));
    event_set(picker->notification);
}

void destroy(NativeFilePicker* picker) noexcept {
    if (g_waiting == picker) g_waiting = nullptr;
    if (Runtime* runtime = runtime_of(picker)) {
        for (const UploadSource source : runtime->sources) upload_source_release(source);
        for (u32 i = 0; i < runtime->content_count; ++i)
            if (runtime->content[i].fd >= 0) sys_close(runtime->content[i].fd);
        heap_free(runtime);
    }
    if (picker->notification) waitable_close(picker->notification);
    reset_value(picker);
}

NativeFilePickerError initialize(NativeFilePicker* picker, u32 maximum_files) noexcept {
    if (picker->runtime || picker->notification || !maximum_files || maximum_files > kNativeFilePickerMaximumFiles)
        return NativeFilePickerError::invalid_input;
    reset_value(picker);
    auto* runtime = static_cast<Runtime*>(heap_allocate(sizeof(Runtime), true));
    picker->runtime = runtime;
    picker->notification = runtime ? event_create(true, false) : nullptr;
    if (!picker->notification) {
        destroy(picker);
        return NativeFilePickerError::memory;
    }
    runtime->maximum_files = maximum_files;
    picker->phase = static_cast<LONG>(NativeFilePickerPhase::starting);
    return NativeFilePickerError::none;
}

// The items as the result, each an upload source with its name and size.
void finish(NativeFilePicker* picker, AndroidContent* items, u32 count) noexcept {
    Runtime* runtime = runtime_of(picker);
    NativeFilePickerResult outcome{};
    for (u32 i = 0; outcome.error == NativeFilePickerError::none && i < count; ++i) {
        AndroidContent& item = items[i];
        copy_bytes(runtime->names[i], item.name, item.name_units * sizeof(wchar_t));
        runtime->filenames[i] = {runtime->names[i], item.name_units};
        runtime->snapshots[i].bytes = item.bytes;
        runtime->sources[i] = android_content_source(&item);
        if (!runtime->sources[i].context) outcome.error = NativeFilePickerError::memory;
    }
    if (outcome.error == NativeFilePickerError::none) outcome.count = count;
    publish(picker, outcome);
}

u32 convert(void* argument) noexcept {
    auto* picker = static_cast<NativeFilePicker*>(argument);
    Runtime* runtime = runtime_of(picker);
    for (u32 i = 0; i < runtime->content_count && !read_acquire(&runtime->abandoned); ++i) {
        InterlockedExchange(&runtime->progress, 0);
        android_upload_image_convert(&runtime->content[i], runtime->low);
        android_upload_video_convert(&runtime->content[i], runtime->video_quality, runtime->limit,
                                     &runtime->abandoned, &runtime->progress);
        InterlockedExchange(&runtime->converted, static_cast<LONG>(i + 1));
    }
    finish(picker, runtime->content, runtime->content_count);
    return 0;
}

// The capture's content as the result: all of it, or the first refusal (too many, or one over `maximum_bytes`).
// Photos and videos are converted first, on the converter thread; a video is held to the allowance once transcoded.
void take(NativeFilePicker* picker, ClipboardCapture* capture, u64 maximum_bytes) noexcept {
    Runtime* runtime = runtime_of(picker);
    NativeFilePickerResult outcome{};
    if (capture->too_many || capture->count > runtime->maximum_files)
        outcome.error = NativeFilePickerError::capacity;
    else if (!capture->count) outcome.error = NativeFilePickerError::path;
    bool convertible = false;
    for (u32 i = 0; outcome.error == NativeFilePickerError::none && i < capture->count; ++i) {
        const AndroidContent& item = capture->items[i];
        const bool video = upload_video_named({item.name, item.name_units});
        if (item.bytes > maximum_bytes && !video) {
            auto& oversize = runtime->oversize;
            copy_bytes(oversize.name, item.name, item.name_units * sizeof(wchar_t));
            oversize.name_units = item.name_units;
            oversize.bytes = outcome.oversize_bytes = item.bytes;
            outcome.error = NativeFilePickerError::path;
            outcome.native_error = ERROR_FILE_TOO_LARGE;
        }
        convertible = convertible || video ||
                      upload_image_plan(upload_image_format({item.name, item.name_units}), true).convert;
    }
    if (outcome.error != NativeFilePickerError::none) {
        publish(picker, outcome);
        return;
    }
    if (!convertible) {
        finish(picker, capture->items, capture->count);
        return;
    }
    runtime->low = g_data_saving && *g_data_saving && android_network_cellular();
    const u8 choice = g_video_uploads ? *g_video_uploads : 0;
    runtime->video_quality = upload_video_quality(static_cast<UploadVideoChoice>(choice), runtime->low, g_video_perk);
    runtime->limit = g_limit;
    runtime->content_count = capture->count;
    for (u32 i = 0; i < capture->count; ++i) {
        runtime->content[i] = capture->items[i];
        capture->items[i].fd = -1;
    }
    runtime->converter = thread_start(convert, picker, 1024 * 1024, nullptr);
    if (!runtime->converter) finish(picker, runtime->content, runtime->content_count);
}

// The documents picker (any file) or the Photo Picker (images and videos), for a result of request
// kNativeFilePickerRequest.
NativeFilePickerError start(NativeFilePicker* picker, u32 maximum_files, bool media) noexcept {
    const auto initialized = initialize(picker, maximum_files);
    if (initialized != NativeFilePickerError::none) return initialized;
    JniScope jni;
    jobject intent = jni.make(kIntent, "(Ljava/lang/String;)V",
                              jni.text(media ? "android.provider.action.PICK_IMAGES" : "android.intent.action.OPEN_DOCUMENT"));
    if (!media) {
        jni.call<jobject>(intent, kIntent, "addCategory", "(Ljava/lang/String;)Landroid/content/Intent;",
                          jni.text("android.intent.category.OPENABLE"));
        jni.call<jobject>(intent, kIntent, "setType", "(Ljava/lang/String;)Landroid/content/Intent;", jni.text("*/*"));
    }
    // One choice unless more are allowed; the Photo Picker takes a count, the documents picker a flag.
    if (maximum_files > 1 && media)
        jni.call<jobject>(intent, kIntent, "putExtra", "(Ljava/lang/String;I)Landroid/content/Intent;",
                          jni.text("android.provider.extra.PICK_IMAGES_MAX"), static_cast<jint>(maximum_files));
    else if (maximum_files > 1)
        jni.call<jobject>(intent, kIntent, "putExtra", "(Ljava/lang/String;Z)Landroid/content/Intent;",
                          jni.text("android.intent.extra.ALLOW_MULTIPLE"), static_cast<jboolean>(true));
    if (!jni_start_activity(jni, intent, kNativeFilePickerRequest)) {
        destroy(picker);
        return NativeFilePickerError::dialog;
    }
    if (g_waiting) publish(g_waiting, {0, 0, NativeFilePickerError::cancelled});
    g_waiting = picker;
    InterlockedExchange(&picker->phase, static_cast<LONG>(NativeFilePickerPhase::showing));
    return NativeFilePickerError::none;
}

// The shared Download folder's path (Environment.getExternalStoragePublicDirectory) in UTF-8; its length, 0 if none.
u32 download_folder(char (&output)[kPathUnits]) noexcept {
    JniScope jni;
    jobject folder = jni.call_static("android/os/Environment", "getExternalStoragePublicDirectory",
                                     "(Ljava/lang/String;)Ljava/io/File;", jni.text("Download"));
    jstring path = jni.call<jstring>(folder, "java/io/File", "getPath", "()Ljava/lang/String;");
    const jsize bytes = path ? jni.env->GetStringUTFLength(path) : 0;
    if (!bytes || bytes >= static_cast<jsize>(kPathUnits) - 1) return 0;
    jni.env->GetStringUTFRegion(path, 0, jni.env->GetStringLength(path), output);
    return static_cast<u32>(bytes);
}

} // namespace

NativeFilePickerError native_file_picker_start(NativeFilePicker* picker, Window window, u32 maximum_files,
                                               Utf8View) noexcept {
    return window ? start(picker, maximum_files, false) : NativeFilePickerError::invalid_input;
}

NativeFilePickerError native_file_picker_start_media(NativeFilePicker* picker, u32 maximum_files) noexcept {
    return start(picker, maximum_files, true);
}

void native_file_picker_android_preferences(const bool* data_saving, const u8* video_uploads) noexcept {
    g_data_saving = data_saving;
    g_video_uploads = video_uploads;
}

void native_file_picker_android_upload_terms(u64 limit, bool video_perk) noexcept {
    g_limit = limit;
    g_video_perk = video_perk;
}

u32 native_file_picker_android_progress(const NativeFilePicker* picker) noexcept {
    const Runtime* runtime = runtime_of(picker);
    if (!runtime || !runtime->converter || !runtime->content_count) return ~0u;
    const u32 done = static_cast<u32>(read_acquire(&runtime->converted)) * 1000 +
                     static_cast<u32>(read_acquire(&runtime->progress));
    return minimum<u32>(done / runtime->content_count, 1000);
}

void native_file_picker_android_result(int result, jobject data) noexcept {
    NativeFilePicker* picker = g_waiting;
    g_waiting = nullptr;
    if (!picker) return;
    ClipboardCapture* capture = result == kResultOk && data ? android_content_capture() : nullptr;
    if (!capture) {
        publish(picker, {0, 0, result == kResultOk ? NativeFilePickerError::memory : NativeFilePickerError::cancelled});
        return;
    }
    // Several choices come as the ClipData of the answer, one as its data URI.
    bool opened = true;
    {
        JniScope jni;
        jobject clip = jni.call<jobject>(data, kIntent, "getClipData", "()Landroid/content/ClipData;");
        const jint count = clip ? jni.call<jint>(clip, "android/content/ClipData", "getItemCount", "()I") : 1;
        for (jint i = 0; i < count && jni.ok(); ++i) {
            jobject item = clip ? jni.call<jobject>(clip, "android/content/ClipData", "getItemAt",
                                                    "(I)Landroid/content/ClipData$Item;", i)
                                : nullptr;
            jobject uri = clip ? jni.call<jobject>(item, "android/content/ClipData$Item", "getUri", "()Landroid/net/Uri;")
                               : jni.call<jobject>(data, kIntent, "getData", "()Landroid/net/Uri;");
            opened = uri && (android_content_add(capture, uri) || capture->too_many) && opened;
        }
    }
    if (opened) take(picker, capture, ~u64{0});
    else publish(picker, {0, 0, NativeFilePickerError::path});
    clipboard_capture_release(capture);
}

NativeFilePickerError native_file_picker_save_start(NativeFilePicker* picker, Window window, Utf8View filename,
                                                    Utf8View) noexcept {
    if (!window || !filename.data || !filename.bytes || filename.bytes > 255 || !utf8_validate(filename).valid)
        return NativeFilePickerError::invalid_input;
    for (u32 i = 0; i < filename.bytes; ++i)
        if (static_cast<u8>(filename.data[i]) < 32 || filename.data[i] == '/' || filename.data[i] == '\\')
            return NativeFilePickerError::invalid_input;
    const auto initialized = initialize(picker, 1);
    if (initialized != NativeFilePickerError::none) return initialized;
    Runtime* runtime = runtime_of(picker);
    runtime->save = true;
    // <Download>/<name>, or <Download>/<stem> (n)<extension> for the first n from 1 that is free.
    char path[kPathUnits];
    u32 folder = download_folder(path);
    u32 dot = filename.bytes;
    while (dot && filename.data[dot - 1] != '.') --dot;
    const u32 stem = dot > 1 ? dot - 1 : filename.bytes;
    u32 bytes = 0;
    for (u32 n = 0; folder && n < 100; ++n) {
        bytes = folder;
        path[bytes++] = '/';
        copy_bytes(path + bytes, filename.data, stem);
        bytes += stem;
        if (n) {
            path[bytes++] = ' ';
            path[bytes++] = '(';
            bytes += decimal_write(path + bytes, n);
            path[bytes++] = ')';
        }
        copy_bytes(path + bytes, filename.data + stem, filename.bytes - stem);
        bytes += filename.bytes - stem;
        path[bytes] = 0;
        Statx status;
        if (sys_statx(kAtCurrentDirectory, path, 0, kStatxType, &status) == -kErrorNoEntry) break;
        bytes = 0;
    }
    const u32 units = bytes ? utf8_to_utf16(path, bytes, runtime->path_text, kPathUnits - 1, true) : 0;
    if (!units) {
        publish(picker, {0, 0, NativeFilePickerError::path});
        return NativeFilePickerError::none;
    }
    runtime->path_text[units] = 0;
    runtime->path = {runtime->path_text, units};
    publish(picker, {1, 0, NativeFilePickerError::none});
    return NativeFilePickerError::none;
}

bool native_file_picker_save_selection(const NativeFilePicker* picker, NativeFileSaveSelection* output) noexcept {
    reset_value(output);
    const Runtime* runtime = native_file_picker_status(picker).ok() ? runtime_of(picker) : nullptr;
    if (!runtime || !runtime->save) return false;
    output->path = runtime->path;
    return true;
}

// The window takes no drops on Android.
NativeFilePickerError native_file_picker_take_drop(NativeFilePicker*, DroppedFiles*, u32) noexcept {
    return NativeFilePickerError::dialog;
}

NativeFilePickerError native_file_picker_take_clipboard(NativeFilePicker* picker, ClipboardCapture* input,
                                                        u32 maximum_files, u64 maximum_bytes) noexcept {
    const auto initialized = initialize(picker, maximum_files);
    if (initialized == NativeFilePickerError::none) take(picker, input, maximum_bytes);
    return initialized;
}

#include "../file_picker_accessors.inc"

// Choices are sources, never paths.
ConstSlice<wchar_t> native_file_picker_path(const NativeFilePicker*, u32) noexcept { return {}; }

bool native_file_picker_snapshot(const NativeFilePicker* picker, u32 index, FileSnapshot* output) noexcept {
    const auto status = native_file_picker_status(picker);
    if (!status.ok() || index >= status.count) return false;
    *output = runtime_of(picker)->snapshots[index];
    return true;
}

// A shown picker is closed (Activity.finishActivity) and ends cancelled; its late answer finds no picker. A converting
// one stops converting: its thread publishes the choices as they are, which the canceller drops.
void native_file_picker_cancel(NativeFilePicker* picker) noexcept {
    if (Runtime* runtime = runtime_of(picker); runtime && runtime->converter)
        InterlockedExchange(&runtime->abandoned, 1);
    if (g_waiting != picker || !picker->runtime) return;
    g_waiting = nullptr;
    JniScope jni;
    jni.call<void>(jni_activity(), "android/app/Activity", "finishActivity", "(I)V",
                   static_cast<jint>(kNativeFilePickerRequest));
    publish(picker, {0, 0, NativeFilePickerError::cancelled});
}

// A converting picker stops converting; its thread ends within a turn of the codecs or the photo it converts.
bool native_file_picker_release(NativeFilePicker* picker, u32 timeout_ms) noexcept {
    native_file_picker_cancel(picker);
    if (Runtime* runtime = runtime_of(picker); runtime && runtime->converter) {
        if (!thread_wait(runtime->converter, timeout_ms)) return false;
        thread_close(runtime->converter);
        runtime->converter = nullptr;
    }
    if (picker->runtime || picker->notification) destroy(picker);
    return true;
}

// Android pickers give no paths to check.
bool native_file_picker_valid_path(ConstSlice<wchar_t>) noexcept { return false; }

} // namespace maicord
