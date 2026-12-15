#pragma once

// The Bionic functions and variables an Android image imports beyond maicord/sys/linux/libc.hpp (which Bionic
// shares: malloc, pthread, clock_gettime and getaddrinfo from libc.so, dlopen from libdl.so; Bionic has no malloc_trim,
// and the image never names it), declared as the NDK headers declare them. Every import is in
// src/core/android/imports.txt, which makes the stub libraries the image links against; tools/check_android_abi.py
// compares these declarations with the NDK's.

#include "maicord/sys/linux/libc.hpp"

extern "C" {

// <unistd.h>, <stdlib.h> (libc.so): the process environment the app process inherits from zygote.
extern char** environ;
char* getenv(const char* name);

// <sys/auxv.h> (libc.so): the auxiliary vector the kernel gave the app process.
unsigned long getauxval(unsigned long type);

// <sys/system_properties.h> (libc.so): a system property's value (at most kAndroidPropertyValueBytes with its NUL)
// and its length; 0 when it is not set.
int __system_property_get(const char* name, char* value);

// <android/api-level.h> (libc.so, API 29): the device's API level, the same as Java's Build.VERSION.SDK_INT; -1 on
// failure.
int android_get_device_api_level();

// <pthread.h> (libc.so): thread-specific keys, whose destructor runs when a thread that set a value ends (the JNI
// detach of src/core/android/jni.cpp).
typedef int pthread_key_t;
int pthread_key_create(pthread_key_t* key, void (*destructor)(void*));
int pthread_setspecific(pthread_key_t key, const void* value);

// <malloc.h> (libc.so): the allocator's options; M_PURGE hands the pages of free blocks back to the system.
int mallopt(int option, int value);
}

namespace maicord {

inline constexpr int kAndroidPropertyValueBytes = 92; // PROP_VALUE_MAX
inline constexpr int kMallocPurge = -101;              // M_PURGE

} // namespace maicord
