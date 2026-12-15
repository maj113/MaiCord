// A finished save into the shared Download folder (file_picker.cpp chose the path; staged_file.cpp committed it):
// DownloadManager records it as a completed download, which indexes it in MediaStore's Downloads (the Files app and
// other apps' pickers list it) and posts the system's "download complete" notification, whose tap opens the file. A
// file written by path is not indexed on its own: the downloader writes a hidden stage file and renames it.
#include "download.hpp"

#include "framework.hpp"

namespace maicord {

void android_download_saved(const wchar_t* path, u64 bytes) noexcept {
    const wchar_t* shared = L"/storage/";
    for (u32 i = 0; shared[i]; ++i)
        if (path[i] != shared[i]) return;
    u32 units = 0, name = 0, dot = 0;
    for (; path[units]; ++units)
        if (path[units] == L'/') name = units + 1;
        else if (path[units] == L'.') dot = units + 1;
    JniScope jni;
    if (!jni.ok()) return;
    jstring full = android_desktop::string_utf16(jni.env, path, units);
    jstring title = android_desktop::string_utf16(jni.env, path + name, units - name);
    jstring extension = dot > name ? android_desktop::string_utf16(jni.env, path + dot, units - dot) : nullptr;
    jstring fallback = jni.text("application/octet-stream");
    jobject manager = jni_system_service(jni, "download");
    jobject types = jni.call_static("android/webkit/MimeTypeMap", "getSingleton", "()Landroid/webkit/MimeTypeMap;");
    jstring type = jni.call<jstring>(extension ? types : nullptr, "android/webkit/MimeTypeMap", "getMimeTypeFromExtension",
                                     "(Ljava/lang/String;)Ljava/lang/String;", extension);
    jni.call<jlong>(manager, "android/app/DownloadManager", "addCompletedDownload",
                    "(Ljava/lang/String;Ljava/lang/String;ZLjava/lang/String;Ljava/lang/String;JZ)J", title, title,
                    static_cast<jboolean>(true), type ? type : fallback, full, static_cast<jlong>(bytes),
                    static_cast<jboolean>(true));
}

} // namespace maicord
