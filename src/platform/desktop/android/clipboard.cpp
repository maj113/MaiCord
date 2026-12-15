// maicord/platform/window/clipboard.hpp on Android: text, and attachments (content.hpp), through the framework's
// ClipboardManager. Android lets an app read the clipboard only while it has the input focus, which a paste always has.
// An image or file on the clipboard is a content URI (Gallery's or a browser's Copy image), opened when it is pasted.
// Copy Image needs a content provider of MaiCord's own to put an image there: it fails.
#include "maicord/platform/window/clipboard.hpp"
#include "maicord/core/heap.hpp"
#include "maicord/os/linux/interlocked.hpp"
#include "maicord/platform/desktop/clipboard_attachment.hpp"
#include "maicord/sys/linux/calls.hpp"

#include "content.hpp"
#include "framework.hpp"

namespace maicord {
namespace {

constexpr char kManager[] = "android/content/ClipboardManager";

// The clipboard's first item as text (ClipData.Item.coerceToText), or null when there is none.
jstring clipboard_text(JniScope& jni) noexcept {
    jobject clip = jni.call<jobject>(jni_system_service(jni, "clipboard"), kManager, "getPrimaryClip",
                                     "()Landroid/content/ClipData;");
    jobject item = jni.call<jobject>(clip, "android/content/ClipData", "getItemAt", "(I)Landroid/content/ClipData$Item;",
                                     jint{0});
    jobject sequence = jni.call<jobject>(item, "android/content/ClipData$Item", "coerceToText",
                                         "(Landroid/content/Context;)Ljava/lang/CharSequence;", jni_activity());
    return jni.call<jstring>(sequence, "java/lang/Object", "toString", "()Ljava/lang/String;");
}

} // namespace

ClipboardTextResult clipboard_read_utf8(const Slice<char>& output) noexcept {
    ClipboardTextResult result{0, ClipboardTextError::unavailable};
    JniScope jni;
    JNIEnv* env = jni.env;
    jstring text = clipboard_text(jni);
    if (!text) return result;
    const jsize units = env->GetStringLength(text);
    const jchar* chars = env->GetStringChars(text, nullptr);
    if (!chars) {
        result.error = ClipboardTextError::data_failed;
        return result;
    }
    const u32 bytes = units ? utf16_to_utf8(reinterpret_cast<const wchar_t*>(chars), static_cast<u32>(units),
                                            output.data, output.count, true)
                            : 0;
    env->ReleaseStringChars(text, chars);
    result.bytes = bytes;
    // A failed conversion of text that fits even at 3 bytes a unit held an unpaired surrogate.
    result.error = !units || bytes ? ClipboardTextError::none
                   : static_cast<u64>(units) * 3 <= output.count ? ClipboardTextError::invalid_text
                                                                 : ClipboardTextError::capacity;
    return result;
}

bool clipboard_has_text() noexcept {
    // Each loop turn while the selection toolbar shows (touch_text_turn): the manager and the method are kept.
    static jobject manager;
    static jmethodID has;
    JniScope jni;
    if (!manager && jni.ok()) manager = jni_global(jni, jni_system_service(jni, "clipboard"));
    return jni.call_cached<jboolean>(has, manager, kManager, "hasPrimaryClip", "()Z") && jni.ok();
}

bool clipboard_write_utf8(const Utf8View& text) noexcept {
    JniScope jni;
    jstring value = jni.ok() ? android_desktop::string_utf8(jni.env, text) : nullptr;
    jobject clip = value ? jni.call_static("android/content/ClipData", "newPlainText",
                                           "(Ljava/lang/CharSequence;Ljava/lang/CharSequence;)Landroid/content/ClipData;",
                                           jni.text("MaiCord"), value)
                         : nullptr;
    jni.call<void>(clip ? jni_system_service(jni, "clipboard") : nullptr, kManager, "setPrimaryClip",
                   "(Landroid/content/ClipData;)V", clip);
    return clip && jni.ok();
}

bool clipboard_write_image(const u8*, u32, u32, u32, const Utf8View&) noexcept { return false; }

// The clipboard holds an attachment when its first type is not text (ClipDescription, which never reads the clip).
bool clipboard_has_attachment() noexcept {
    JniScope jni;
    jobject description = jni.call<jobject>(jni_system_service(jni, "clipboard"), kManager, "getPrimaryClipDescription",
                                            "()Landroid/content/ClipDescription;");
    jstring type = jni.call<jstring>(description, "android/content/ClipDescription", "getMimeType",
                                     "(I)Ljava/lang/String;", static_cast<jint>(0));
    const char* text = type ? jni.env->GetStringUTFChars(type, nullptr) : nullptr;
    if (!text) return false;
    const bool attachment = !c_string_starts(text, "text/");
    jni.env->ReleaseStringUTFChars(type, text);
    return attachment;
}

namespace {
// What a share or the keyboard offered (clipboard_android_offer), until the next capture takes it. Main thread.
ClipboardCapture* g_offered;
} // namespace

ClipboardCapture* android_content_capture() noexcept {
    auto* capture = static_cast<ClipboardCapture*>(heap_allocate(sizeof(ClipboardCapture), true));
    if (capture)
        for (AndroidContent& item : capture->items)
            item.fd = -1;
    return capture;
}

bool android_content_add(ClipboardCapture* capture, jobject uri) noexcept {
    if (capture->count == kAndroidContentCapacity) {
        capture->too_many = true;
        return false;
    }
    constexpr char kResolver[] = "android/content/ContentResolver", kCursor[] = "android/database/Cursor";
    JniScope jni;
    jobject resolver = jni.call<jobject>(jni_activity(), "android/content/Context", "getContentResolver",
                                         "()Landroid/content/ContentResolver;");
    jobject descriptor = jni.call<jobject>(resolver, kResolver, "openFileDescriptor",
                                           "(Landroid/net/Uri;Ljava/lang/String;)Landroid/os/ParcelFileDescriptor;", uri,
                                           jni.text("r"));
    const int fd = jni.call<jint>(descriptor, "android/os/ParcelFileDescriptor", "detachFd", "()I");
    if (!descriptor || !jni.ok()) return false;
    Statx status;
    if (syscall_failed(sys_statx(fd, "", kAtEmptyPath, kStatxType | kStatxSize, &status)) ||
        (status.mode & kModeTypeMask) != kModeRegular) {
        sys_close(fd);
        return false;
    }
    AndroidContent& item = capture->items[capture->count++];
    item.fd = fd;
    item.bytes = status.size;
    // The name: OpenableColumns.DISPLAY_NAME, else the type's (a provider that refuses the query names nothing).
    const jclass string_type = jni.type("java/lang/String");
    jobjectArray columns = string_type ? jni.env->NewObjectArray(1, string_type, jni.text("_display_name")) : nullptr;
    jobject cursor = jni.call<jobject>(resolver, kResolver, "query",
                                       "(Landroid/net/Uri;[Ljava/lang/String;Landroid/os/Bundle;"
                                       "Landroid/os/CancellationSignal;)Landroid/database/Cursor;",
                                       uri, columns, static_cast<jobject>(nullptr), static_cast<jobject>(nullptr));
    jstring display = jni.call<jboolean>(cursor, kCursor, "moveToFirst", "()Z")
                          ? jni.call<jstring>(cursor, kCursor, "getString", "(I)Ljava/lang/String;", static_cast<jint>(0))
                          : nullptr;
    jni.call<void>(cursor, kCursor, "close", "()V");
    jstring type = display ? nullptr : jni.call<jstring>(resolver, kResolver, "getType", "(Landroid/net/Uri;)Ljava/lang/String;", uri);
    const jchar* units = display ? jni.env->GetStringChars(display, nullptr) : nullptr;
    const char* mime = type ? jni.env->GetStringUTFChars(type, nullptr) : nullptr;
    item.name_units = android_content_name(
        {reinterpret_cast<const wchar_t*>(units), units ? static_cast<u32>(jni.env->GetStringLength(display)) : 0u},
        {mime, mime ? c_string_length(mime) : 0u}, item.name);
    if (units) jni.env->ReleaseStringChars(display, units);
    if (mime) jni.env->ReleaseStringUTFChars(type, mime);
    return true;
}

namespace {
struct FdSource {
    volatile LONG references;
    int fd;
};

void fd_retain(void* opaque) noexcept { InterlockedIncrement(&static_cast<FdSource*>(opaque)->references); }

void fd_release(void* opaque) noexcept {
    auto* source = static_cast<FdSource*>(opaque);
    if (InterlockedDecrement(&source->references) == 0) {
        sys_close(source->fd);
        heap_free(source);
    }
}

// Reads into scratch only: the descriptor owns no immutable memory to lend.
ConstSlice<u8> fd_read(void* opaque, u64 offset, Slice<u8> scratch) noexcept {
    if (!scratch.data || !scratch.count) return {};
    const long read = sys_pread(static_cast<FdSource*>(opaque)->fd, scratch.data, scratch.count, offset);
    return read > 0 ? ConstSlice<u8>{scratch.data, static_cast<u32>(read)} : ConstSlice<u8>{};
}

const UploadSourceOps kFdSourceOperations{fd_retain, fd_release, fd_read};
} // namespace

UploadSource android_content_source(AndroidContent* item) noexcept {
    auto* source = static_cast<FdSource*>(heap_allocate(sizeof(FdSource), true));
    if (!source) return {};
    source->references = 1;
    source->fd = item->fd;
    item->fd = -1;
    return {source, &kFdSourceOperations, item->bytes};
}

// The offered content first, else the content URIs of the clipboard's items.
ClipboardCapture* clipboard_capture_attachment() noexcept {
    if (ClipboardCapture* offered = g_offered) {
        g_offered = nullptr;
        return offered;
    }
    ClipboardCapture* capture = android_content_capture();
    JniScope jni;
    jobject clip = jni.call<jobject>(capture ? jni_system_service(jni, "clipboard") : nullptr, kManager,
                                     "getPrimaryClip", "()Landroid/content/ClipData;");
    const jint count = jni.call<jint>(clip, "android/content/ClipData", "getItemCount", "()I");
    for (jint i = 0; i < count && jni.ok(); ++i) {
        jobject item = jni.call<jobject>(clip, "android/content/ClipData", "getItemAt",
                                         "(I)Landroid/content/ClipData$Item;", i);
        if (jobject uri = jni.call<jobject>(item, "android/content/ClipData$Item", "getUri", "()Landroid/net/Uri;"))
            android_content_add(capture, uri);
    }
    if (capture && !capture->count && !capture->too_many) {
        clipboard_capture_release(capture);
        return nullptr;
    }
    return capture;
}

void clipboard_capture_release(ClipboardCapture* capture) noexcept {
    if (!capture) return;
    for (const AndroidContent& item : capture->items)
        if (item.fd >= 0) sys_close(item.fd);
    heap_free(capture);
}

bool clipboard_android_offer(jobject uri) noexcept {
    if (!g_offered) g_offered = android_content_capture();
    return g_offered && android_content_add(g_offered, uri);
}

void clipboard_android_withdraw() noexcept {
    clipboard_capture_release(g_offered);
    g_offered = nullptr;
}

} // namespace maicord
