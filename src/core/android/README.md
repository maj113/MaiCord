# Android runtime, Bionic and ELF contract

One freestanding arm64-v8a shared library, `libmaicord.so`, that NativeActivity loads into the app process (a child of
zygote). It has no `_start` and no CRT: the dynamic linker runs its `DT_INIT_ARRAY` (`process.cpp`) and then
NativeActivity calls `ANativeActivity_onCreate` (`src/app/android/entry.cpp`), the one symbol it exports.

## Imports

- Every import is in `imports.txt`. `rules/android.txt` makes one stub library of each library there
  (`libc.so`, `libdl.so`, `liblog.so`, later the NDK's `libandroid.so`, `libEGL.so`, ...), which the image links
  against with `-nostdlib --no-undefined`: no NDK sysroot, as the Linux image's libc stub. `--as-needed` keeps a
  `DT_NEEDED` only for a library the image uses.
- The declarations are `include/maicord/sys/linux/libc.hpp` (Bionic has the same functions as glibc: the heap, pthread,
  `clock_gettime`, `getaddrinfo`, and `dlopen` in `libdl.so`), the memory functions of `include/maicord/sys/crt*.hpp`
  (Bionic's, which pick the device's fastest routines, instead of `src/core/runtime_x64.cpp`) and
  `include/maicord/sys/android`. `tools/check_android_abi.py` compares them, the AArch64 system call numbers, the kernel
  constants and the shared structures with the NDK's headers.
- Adding an import: declare it, add it to `imports.txt` and, for a constant or structure, to the check's tables.
- Bionic has no `malloc_trim`, and the image never names it: `heap_trim` is `mallopt(M_PURGE, 0)` there.

## What Android shares with Linux

The same kernel interface: `src/core/linux` (paths, data paths with the roots `data_path_set_roots` takes from the
activity, `dlopen`; not the resources: Android plays no message alert of its own) and all of `src/os/linux` (pages,
SRW locks, waits, threads, files, directories, local time, processes) compile for Android, with the AArch64 system
calls of `include/maicord/sys/linux/syscall.hpp`. Android's
own are the process record (`process.cpp`: Bionic's `environ` and `getauxval`, the 4 or 16 KiB page size) and the log
(`log.cpp`: logcat through `__android_log_write`, no file). `src/os/linux/local_time.cpp` has an Android branch: there
is no `/etc/localtime`, so the zone is the `persist.sys.timezone` property and its TZif data comes from the one `tzdata`
file of the time zone module (`/apex/com.android.tzdata/etc/tz/tzdata`, else `/system/usr/share/zoneinfo/tzdata`).
Thread stacks are rounded to 4 KiB (`src/os/linux/thread.cpp`); Bionic rounds them up again to the page size.

## The Java VM

Framework classes (ClipboardManager, SSLEngine, KeyStore, ...) are called through JNI: `include/maicord/sys/android/jni.hpp`
declares `<jni.h>` (both function tables entry by entry, checked by `tools/check_android_abi.py`) and
`include/maicord/core/android/jni.hpp` (`jni.cpp`) keeps the activity's VM. `jni_env()` gives any thread its `JNIEnv`,
attaching a thread the VM does not know on its first call and detaching it when it ends (a `pthread_key_create`
destructor: ART aborts when an attached thread exits). `jni_class` returns a global reference to a
framework class (`FindClass`; on a thread the VM did not start it sees only the system's classes).
`jni_methods` resolves a table of methods at once. A failed lookup clears the exception and logs the name. A
registered native names its function through `jni_native<f>()`, which wakes the application's loop after the call, or
through `jni_native_quiet<f>()` when `f` wakes the loop itself only when it changes something (the input connection's
natives); `tools/check_jni_natives.py` checks every table.

## Not done yet

- The shared-library fallback directories of `src/core/linux/shared_library.cpp` are desktop paths; on Android they are
  tried only after the linker's own lookup failed, and find nothing.
