#pragma once

// The Java strings the desktop services of the Android build hand the framework (maicord/core/android/jni_scope.hpp
// makes their calls): from UTF-16, and from UTF-8.

#include "maicord/core/android/jni_scope.hpp"
#include "maicord/core/slice.hpp"
#include "maicord/os/text.hpp"

namespace maicord::android_desktop {

inline jstring string_utf16(JNIEnv* env, const wchar_t* text, u32 units) noexcept {
    return env->NewString(reinterpret_cast<const jchar*>(text), static_cast<jsize>(units));
}

// Valid UTF-8 as a Java string (NewStringUTF reads modified UTF-8, which differs for NUL and outside the BMP); null when
// it is malformed or longer than the buffer.
inline jstring string_utf8(JNIEnv* env, Utf8View text) noexcept {
    wchar_t units[8192];
    const u32 count = text.bytes ? utf8_to_utf16(text.data, text.bytes, units, 8192, true) : 0;
    if (text.bytes && !count) return nullptr;
    return string_utf16(env, units, count);
}

} // namespace maicord::android_desktop
