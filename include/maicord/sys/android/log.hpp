#pragma once

// <android/log.h> (liblog.so), declared as the NDK declares it: one line to logcat. tools/check_android_abi.py compares
// the declaration and the priorities with the NDK's.

extern "C" {
int __android_log_write(int prio, const char* tag, const char* text);
}

namespace maicord {

// android_LogPriority.
inline constexpr int kAndroidLogDebug = 3;
inline constexpr int kAndroidLogInfo = 4;
inline constexpr int kAndroidLogWarn = 5;
inline constexpr int kAndroidLogError = 6;

} // namespace maicord
