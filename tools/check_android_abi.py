#!/usr/bin/env python3
"""Checks MaiCord's declarations of the Android system interface against the NDK's headers. The Android image declares
what it imports itself (include/maicord/sys/linux/libc.hpp, the memory functions of include/maicord/sys/crt*.hpp,
include/maicord/sys/android) and issues raw AArch64 system calls (include/maicord/sys/linux/syscall.hpp, abi.hpp), and
nothing at build time proves those declarations match the system, so this compiles one unit that holds both:

  * every function and variable of src/core/android/imports.txt: defined by its library's API 33 stub in the NDK, and
    the NDK's declaration (renamed by a macro) against
    MaiCord's, which must agree in the calling convention (the same count of parameters and, for the result and each
    parameter, a pointer, or an integer or float of the same size); the declarations in include/maicord/sys/android must
    have the NDK's type exactly;
  * the AArch64 system call numbers of syscall.hpp against the NDK's __NR_* and every constant of abi.hpp and libc.hpp
    against its uapi or Bionic macro (a constant this script does not name fails the check: add it to CONSTANTS);
  * the size and field offsets of the structures MaiCord shares with the kernel or Bionic (struct addrinfo, timespec,
    epoll_event, statx, ...), of ANativeActivity and ANativeActivityCallbacks, whose callbacks agree as above, and of
    JNI's two function tables (JNINativeInterface, JNIInvokeInterface), entry by entry in the same way.

    check_android_abi.py [--ndk DIR]

DIR is the NDK root (default: $ANDROID_NDK_ROOT, else the newest C:/Android/ndk/* or ~/Android/Sdk/ndk/*); the check
runs its clang on the NDK's own headers and sysroot for aarch64-linux-android33.
"""

import argparse
import glob
import os
import re
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
INCLUDE = os.path.join(ROOT, "include")
IMPORTS = os.path.join(ROOT, "src", "core", "android", "imports.txt")
SYSCALL = os.path.join(INCLUDE, "maicord", "sys", "linux", "syscall.hpp")
ABI = os.path.join(INCLUDE, "maicord", "sys", "linux", "abi.hpp")
LIBC = os.path.join(INCLUDE, "maicord", "sys", "linux", "libc.hpp")
ANDROID = os.path.join(INCLUDE, "maicord", "sys", "android")
TARGET = "aarch64-linux-android33"

NDK_HEADERS = """dlfcn.h dirent.h errno.h fcntl.h netdb.h poll.h pthread.h sched.h signal.h stddef.h stdlib.h string.h time.h
unistd.h netinet/in.h netinet/tcp.h sys/auxv.h sys/epoll.h sys/eventfd.h sys/file.h sys/inotify.h sys/mman.h sys/prctl.h
sys/socket.h sys/signalfd.h sys/stat.h sys/statfs.h sys/syscall.h sys/timerfd.h sys/utsname.h linux/close_range.h
linux/futex.h linux/magic.h linux/fs.h sys/system_properties.h android/log.h android/native_activity.h jni.h
android/looper.h android/input.h android/keycodes.h android/native_window.h android/choreographer.h
android/configuration.h android/asset_manager_jni.h android/window.h android/trace.h malloc.h aaudio/AAudio.h
media/NdkMediaCodec.h media/NdkMediaFormat.h media/NdkImageReader.h media/NdkMediaExtractor.h media/NdkMediaMuxer.h
android/hardware_buffer.h android/native_window_jni.h android/surface_control.h
camera/NdkCameraManager.h camera/NdkCameraDevice.h camera/NdkCameraCaptureSession.h camera/NdkCaptureRequest.h
camera/NdkCameraMetadata.h android/font.h android/font_matcher.h android/imagedecoder.h android/bitmap.h
unicode/ubrk.h""".split()
OURS = ["maicord/sys/libc/string.h", "maicord/sys/android/bionic.hpp", "maicord/sys/android/log.hpp",
        "maicord/sys/android/native_activity.hpp", "maicord/sys/android/jni.hpp", "maicord/sys/android/window.hpp",
        "maicord/sys/android/aaudio.hpp", "maicord/sys/android/media.hpp", "maicord/sys/android/camera.hpp",
        "maicord/sys/android/font.hpp", "maicord/sys/android/graphics.hpp", "maicord/sys/android/icu.hpp", "maicord/sys/linux/abi.hpp",
        "maicord/sys/linux/syscall.hpp"]
# JNI's class, structure, union and enumeration names, which MaiCord defines too (jni.hpp).
JNI_TYPES = """_jobject _jclass _jstring _jarray _jobjectArray _jbooleanArray _jbyteArray _jcharArray _jshortArray _jintArray
_jlongArray _jfloatArray _jdoubleArray _jthrowable jobject jclass jstring jarray jobjectArray jbooleanArray jbyteArray
jcharArray jshortArray jintArray jlongArray jfloatArray jdoubleArray jthrowable jweak jvalue jobjectRefType
JNIInvalidRefType JNILocalRefType JNIGlobalRefType JNIWeakGlobalRefType JNINativeMethod _JNIEnv _JavaVM JNIEnv JavaVM
JNINativeInterface JNIInvokeInterface JavaVMAttachArgs""".split()
# The NDK's names that MaiCord declares too (types and the entry), renamed while the NDK's headers are read.
# The NDK media interface's enum and structures, which media.hpp declares by their ABI (an int; the same layouts).
MEDIA_TYPES = ["media_status_t", "AMediaCodecBufferInfo", "AImageCropRect", "AHardwareBuffer_Desc", "ARect",
               "ANativeWindow_Buffer", "AImageReader_ImageCallback", "AImageReader_ImageListener", "OutputFormat",
               "ASurfaceTransactionTransparency"]
# The camera interface's enums and structures, which camera.hpp declares by their ABI likewise.
CAMERA_TYPES = ["camera_status_t", "ACameraDevice_request_template", "ACameraIdList", "ACameraMetadata_const_entry",
                "ACameraDevice_StateCallbacks", "ACameraCaptureSession_stateCallbacks"]
# The bitmap encoder's structure and callback, which graphics.hpp declares by their ABI likewise.
GRAPHICS_TYPES = ["AndroidBitmapInfo", "AndroidBitmap_CompressWriteFunc"]
# ICU's break iterator, which icu.hpp declares by its ABI.
ICU_TYPES = ["UBreakIterator"]
RENAMED_TYPES = ["ANativeActivity", "ANativeActivityCallbacks", "ANativeActivity_createFunc",
                 "ANativeActivity_onCreate", "JNI_OnLoad"] + JNI_TYPES + MEDIA_TYPES + CAMERA_TYPES + GRAPHICS_TYPES + ICU_TYPES

# Each constant of abi.hpp and libc.hpp: the expression on the NDK's side.
CONSTANTS = {
    "kOpenReadOnly": "O_RDONLY", "kOpenWriteOnly": "O_WRONLY", "kOpenReadWrite": "O_RDWR", "kOpenCreate": "O_CREAT",
    "kOpenExclusive": "O_EXCL", "kOpenTruncate": "O_TRUNC", "kOpenAppend": "O_APPEND", "kOpenDirectory": "O_DIRECTORY",
    "kOpenNoFollow": "O_NOFOLLOW", "kOpenCloseOnExec": "O_CLOEXEC", "kCloseRangeCloseOnExec": "CLOSE_RANGE_CLOEXEC",
    "kAtCurrentDirectory": "AT_FDCWD", "kAtRemoveDirectory": "AT_REMOVEDIR", "kAccessWrite": "W_OK",
    "kSeekSet": "SEEK_SET", "kSeekCurrent": "SEEK_CUR", "kSeekEnd": "SEEK_END", "kProtectNone": "PROT_NONE",
    "kProtectRead": "PROT_READ", "kProtectWrite": "PROT_WRITE", "kMapPrivate": "MAP_PRIVATE",
    "kMapAnonymous": "MAP_ANONYMOUS", "kMapNoReserve": "MAP_NORESERVE", "kAdviseDontNeed": "MADV_DONTNEED",
    "kClockRealtime": "CLOCK_REALTIME", "kClockMonotonic": "CLOCK_MONOTONIC", "kClockBoottime": "CLOCK_BOOTTIME",
    "kPollIn": "POLLIN", "kPollInvalid": "POLLNVAL", "kEventfdNonBlock": "EFD_NONBLOCK",
    "kEventfdCloseOnExec": "EFD_CLOEXEC", "kTimerfdNonBlock": "TFD_NONBLOCK", "kTimerfdCloseOnExec": "TFD_CLOEXEC",
    "kSignalHangup": "SIGHUP", "kSignalInterrupt": "SIGINT", "kSignalTerminate": "SIGTERM",
    "kSignalBlock": "SIG_BLOCK", "kSignalSetMask": "SIG_SETMASK", "kSignalfdNonBlock": "O_NONBLOCK",
    "kSignalfdCloseOnExec": "O_CLOEXEC", "kSignalfdRecordBytes": "sizeof(struct signalfd_siginfo)",
    "kPrctlSetTimerSlack": "PR_SET_TIMERSLACK", "kSchedRoundRobin": "SCHED_RR", "kFutexWait": "FUTEX_WAIT",
    "kFutexWake": "FUTEX_WAKE", "kFutexPrivate": "FUTEX_PRIVATE_FLAG", "kErrorPermission": "EPERM",
    "kErrorNoEntry": "ENOENT", "kErrorInterrupted": "EINTR", "kErrorBadDescriptor": "EBADF", "kErrorAgain": "EAGAIN",
    "kErrorNoMemory": "ENOMEM", "kErrorAccess": "EACCES", "kErrorExists": "EEXIST", "kErrorNotDirectory": "ENOTDIR",
    "kErrorIsDirectory": "EISDIR", "kErrorInvalid": "EINVAL", "kErrorTimedOut": "ETIMEDOUT", "kErrorPipe": "EPIPE",
    "kErrorLoop": "ELOOP",
    "kErrorMessageSize": "EMSGSIZE", "kErrorAddressFamily": "EAFNOSUPPORT", "kErrorAddressInUse": "EADDRINUSE",
    "kErrorAddressNotAvailable": "EADDRNOTAVAIL", "kErrorNetworkUnreachable": "ENETUNREACH",
    "kErrorConnectionAborted": "ECONNABORTED", "kErrorConnectionReset": "ECONNRESET",
    "kErrorNotConnected": "ENOTCONN", "kErrorConnectionRefused": "ECONNREFUSED",
    "kErrorHostUnreachable": "EHOSTUNREACH", "kErrorInProgress": "EINPROGRESS", "kErrorCanceled": "ECANCELED",
    "kOpenDataSync": "O_DSYNC", "kOpenPath": "O_PATH", "kAtSymlinkNoFollow": "AT_SYMLINK_NOFOLLOW",
    "kAtEmptyPath": "AT_EMPTY_PATH", "kOpenNonBlock": "O_NONBLOCK", "kOpenNoControllingTerminal": "O_NOCTTY",
    "kFcntlGetFlags": "F_GETFL", "kFcntlSetFlags": "F_SETFL", "kFcntlDuplicateCloseOnExec": "F_DUPFD_CLOEXEC",
    "kMemfdCloseOnExec": "MFD_CLOEXEC", "kMemfdAllowSealing": "MFD_ALLOW_SEALING", "kFcntlAddSeals": "F_ADD_SEALS",
    "kSealSeal": "F_SEAL_SEAL", "kSealShrink": "F_SEAL_SHRINK", "kSealGrow": "F_SEAL_GROW", "kSealWrite": "F_SEAL_WRITE",
    "kStatxType": "STATX_TYPE", "kStatxMtime": "STATX_MTIME", "kStatxCtime": "STATX_CTIME", "kStatxSize": "STATX_SIZE",
    "kStatxBasicStats": "STATX_BASIC_STATS", "kStatxMode": "STATX_MODE", "kStatxUser": "STATX_UID",
    "kModeTypeMask": "S_IFMT", "kModeRegular": "S_IFREG", "kModeDirectory": "S_IFDIR", "kModeLink": "S_IFLNK",
    "kModeGroupWrite": "S_IWGRP", "kModeOtherWrite": "S_IWOTH", "kModeSticky": "S_ISVTX",
    "kDirentNameOffset": "offsetof(struct dirent64, d_name)", "kLockShared": "LOCK_SH", "kLockExclusive": "LOCK_EX",
    "kLockNonBlock": "LOCK_NB", "kAdviseRandom": "POSIX_FADV_RANDOM", "kAdviseSequential": "POSIX_FADV_SEQUENTIAL",
    "kRenameNoReplace": "RENAME_NOREPLACE", "kMapShared": "MAP_SHARED", "kInotifyNonBlock": "IN_NONBLOCK",
    "kInotifyCloseOnExec": "IN_CLOEXEC", "kInotifyModify": "IN_MODIFY", "kInotifyAttrib": "IN_ATTRIB",
    "kInotifyCloseWrite": "IN_CLOSE_WRITE", "kInotifyMovedFrom": "IN_MOVED_FROM", "kInotifyMovedTo": "IN_MOVED_TO",
    "kInotifyCreate": "IN_CREATE", "kInotifyDelete": "IN_DELETE", "kMagicNfs": "NFS_SUPER_MAGIC",
    "kMagic9p": "V9FS_MAGIC", "kMagicFuse": "FUSE_SUPER_MAGIC", "kMagicCifs": "CIFS_SUPER_MAGIC",
    "kMagicSmb2": "SMB2_SUPER_MAGIC", "kAfUnspec": "AF_UNSPEC", "kAfInet": "AF_INET", "kAfInet6": "AF_INET6",
    "kSockStream": "SOCK_STREAM", "kSockDatagram": "SOCK_DGRAM", "kSockNonBlock": "SOCK_NONBLOCK",
    "kSockCloseOnExec": "SOCK_CLOEXEC", "kProtocolTcp": "IPPROTO_TCP", "kSolSocket": "SOL_SOCKET",
    "kSolTcp": "SOL_TCP", "kSocketReuseAddress": "SO_REUSEADDR", "kSocketReceiveBuffer": "SO_RCVBUF",
    "kTcpNoDelay": "TCP_NODELAY", "kTcpSynCount": "TCP_SYNCNT", "kMessageTruncate": "MSG_TRUNC",
    "kMessageNoSignal": "MSG_NOSIGNAL", "kSocketAddressStorageBytes": "sizeof(struct sockaddr_storage)",
    "kEpollCloseOnExec": "EPOLL_CLOEXEC", "kEpollAdd": "EPOLL_CTL_ADD", "kEpollModify": "EPOLL_CTL_MOD",
    "kEpollIn": "EPOLLIN", "kEpollOut": "EPOLLOUT", "kEpollError": "EPOLLERR", "kEpollHangUp": "EPOLLHUP",
    "kEpollReadHangUp": "EPOLLRDHUP", "kEpollEdgeTriggered": "EPOLLET", "kAuxNull": "AT_NULL",
    "kAuxPageSize": "AT_PAGESZ", "kAuxRandom": "AT_RANDOM", "kAuxSystemInfoHeader": "AT_SYSINFO_EHDR",
    "kAuxHardwareCapabilities": "AT_HWCAP", "kDlNow": "RTLD_NOW", "kDlLocal": "RTLD_LOCAL",
    "kAndroidLogDebug": "ANDROID_LOG_DEBUG", "kAndroidLogInfo": "ANDROID_LOG_INFO",
    "kAndroidLogWarn": "ANDROID_LOG_WARN", "kAndroidLogError": "ANDROID_LOG_ERROR",
    "kAndroidPropertyValueBytes": "PROP_VALUE_MAX", "kMallocPurge": "M_PURGE", "kJniFalse": "JNI_FALSE", "kJniTrue": "JNI_TRUE",
    "kJniVersion16": "JNI_VERSION_1_6", "kJniOk": "JNI_OK", "kJniError": "JNI_ERR", "kJniAbort": "JNI_ABORT",
    "kAAudioOk": "AAUDIO_OK",
    "kAAudioDirectionOutput": "AAUDIO_DIRECTION_OUTPUT", "kAAudioDirectionInput": "AAUDIO_DIRECTION_INPUT",
    "kAAudioFormatI16": "AAUDIO_FORMAT_PCM_I16", "kAAudioFormatFloat": "AAUDIO_FORMAT_PCM_FLOAT",
    "kAAudioSharingShared": "AAUDIO_SHARING_MODE_SHARED", "kAAudioPerformanceNone": "AAUDIO_PERFORMANCE_MODE_NONE",
    "kAAudioPerformanceLowLatency": "AAUDIO_PERFORMANCE_MODE_LOW_LATENCY", "kAAudioUsageMedia": "AAUDIO_USAGE_MEDIA",
    "kAAudioUsageVoiceCommunication": "AAUDIO_USAGE_VOICE_COMMUNICATION",
    "kAAudioUsageNotification": "AAUDIO_USAGE_NOTIFICATION", "kAAudioContentSpeech": "AAUDIO_CONTENT_TYPE_SPEECH",
    "kAAudioContentMusic": "AAUDIO_CONTENT_TYPE_MUSIC", "kAAudioContentSonification": "AAUDIO_CONTENT_TYPE_SONIFICATION",
    "kAAudioInputVoiceRecognition": "AAUDIO_INPUT_PRESET_VOICE_RECOGNITION",
    "kAAudioInputVoiceCommunication": "AAUDIO_INPUT_PRESET_VOICE_COMMUNICATION",
    "kAAudioSessionIdNone": "AAUDIO_SESSION_ID_NONE", "kAAudioSessionIdAllocate": "AAUDIO_SESSION_ID_ALLOCATE",
    "kAAudioStateDisconnected": "AAUDIO_STREAM_STATE_DISCONNECTED",
    "kLooperPollCallback": "ALOOPER_POLL_CALLBACK",
    "kLooperEventInput": "ALOOPER_EVENT_INPUT", "kInputEventKey": "AINPUT_EVENT_TYPE_KEY",
    "kInputEventMotion": "AINPUT_EVENT_TYPE_MOTION", "kInputSourceMouse": "AINPUT_SOURCE_MOUSE",
    "kKeyActionDown": "AKEY_EVENT_ACTION_DOWN",
    "kKeyActionUp": "AKEY_EVENT_ACTION_UP", "kMotionActionMask": "AMOTION_EVENT_ACTION_MASK",
    "kMotionActionPointerIndexShift": "AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT",
    "kMotionActionDown": "AMOTION_EVENT_ACTION_DOWN", "kMotionActionUp": "AMOTION_EVENT_ACTION_UP",
    "kMotionActionMove": "AMOTION_EVENT_ACTION_MOVE", "kMotionActionCancel": "AMOTION_EVENT_ACTION_CANCEL",
    "kMotionActionPointerDown": "AMOTION_EVENT_ACTION_POINTER_DOWN",
    "kMotionActionPointerUp": "AMOTION_EVENT_ACTION_POINTER_UP",
    "kMotionActionHoverMove": "AMOTION_EVENT_ACTION_HOVER_MOVE", "kMotionActionScroll": "AMOTION_EVENT_ACTION_SCROLL",
    "kMotionActionHoverEnter": "AMOTION_EVENT_ACTION_HOVER_ENTER", "kMotionActionHoverExit": "AMOTION_EVENT_ACTION_HOVER_EXIT",
    "kMotionActionButtonPress": "AMOTION_EVENT_ACTION_BUTTON_PRESS",
    "kMotionActionButtonRelease": "AMOTION_EVENT_ACTION_BUTTON_RELEASE",
    "kMotionAxisVerticalScroll": "AMOTION_EVENT_AXIS_VSCROLL", "kMotionAxisHorizontalScroll": "AMOTION_EVENT_AXIS_HSCROLL",
    "kMotionButtonPrimary": "AMOTION_EVENT_BUTTON_PRIMARY", "kMotionButtonSecondary": "AMOTION_EVENT_BUTTON_SECONDARY",
    "kMotionButtonTertiary": "AMOTION_EVENT_BUTTON_TERTIARY", "kMetaShift": "AMETA_SHIFT_ON", "kMetaAlt": "AMETA_ALT_ON",
    "kMetaCtrl": "AMETA_CTRL_ON", "kMetaMeta": "AMETA_META_ON", "kMetaCapsLock": "AMETA_CAPS_LOCK_ON",
    "kMetaNumLock": "AMETA_NUM_LOCK_ON", "kKeycodeBack": "AKEYCODE_BACK", "kKeycodeDpadUp": "AKEYCODE_DPAD_UP",
    "kKeycodeDpadDown": "AKEYCODE_DPAD_DOWN", "kKeycodeDpadLeft": "AKEYCODE_DPAD_LEFT",
    "kKeycodeDpadRight": "AKEYCODE_DPAD_RIGHT", "kKeycodeA": "AKEYCODE_A", "kKeycodeZ": "AKEYCODE_Z",
    "kKeycode0": "AKEYCODE_0", "kKeycode9": "AKEYCODE_9", "kKeycodeTab": "AKEYCODE_TAB", "kKeycodeSpace": "AKEYCODE_SPACE",
    "kKeycodeEnter": "AKEYCODE_ENTER", "kKeycodeDel": "AKEYCODE_DEL", "kKeycodePageUp": "AKEYCODE_PAGE_UP",
    "kKeycodePageDown": "AKEYCODE_PAGE_DOWN", "kKeycodeEscape": "AKEYCODE_ESCAPE",
    "kKeycodeForwardDel": "AKEYCODE_FORWARD_DEL", "kKeycodeMoveHome": "AKEYCODE_MOVE_HOME",
    "kKeycodeMoveEnd": "AKEYCODE_MOVE_END",
    "kFrameRateCompatibilityDefault": "ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_DEFAULT",
    "kConfigurationUiModeNightYes": "ACONFIGURATION_UI_MODE_NIGHT_YES",
    "kWindowFlagKeepScreenOn": "AWINDOW_FLAG_KEEP_SCREEN_ON", "kWindowFlagSecure": "AWINDOW_FLAG_SECURE",
    "kMediaOk": "AMEDIA_OK", "kMediaCodecTryAgainLater": "AMEDIACODEC_INFO_TRY_AGAIN_LATER",
    "kMediaCodecFormatChanged": "AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED",
    "kMediaCodecBuffersChanged": "AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED",
    "kMediaCodecEndOfStream": "AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM", "kImageFormatPrivate": "AIMAGE_FORMAT_PRIVATE",
    "kHardwareBufferGpuSampled": "AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE",
    "kHardwareBufferFormatRgba8": "AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM",
    "kHardwareBufferGpuColorOutput": "AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT",
    "kHardwareBufferComposerOverlay": "AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY",
    "kSurfaceTransparencyOpaque": "ASURFACE_TRANSACTION_TRANSPARENCY_OPAQUE",
    "kImageFormatYuv420": "AIMAGE_FORMAT_YUV_420_888", "kHardwareBufferCpuReadOften": "AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN",
    "kMediaCodecKeyFrame": "AMEDIACODEC_BUFFER_FLAG_KEY_FRAME", "kMediaCodecConfig": "AMEDIACODEC_BUFFER_FLAG_CODEC_CONFIG",
    "kMediaCodecConfigureEncode": "AMEDIACODEC_CONFIGURE_FLAG_ENCODE", "kWindowFormatRgba8888": "WINDOW_FORMAT_RGBA_8888",
    "kWindowFormatRgb565": "WINDOW_FORMAT_RGB_565",
    "kCameraOk": "ACAMERA_OK", "kCameraTemplateRecord": "TEMPLATE_RECORD", "kCameraTemplatePreview": "TEMPLATE_PREVIEW", "kCameraLensFacing": "ACAMERA_LENS_FACING",
    "kCameraSensorOrientation": "ACAMERA_SENSOR_ORIENTATION",
    "kMuxerOutputMpeg4": "AMEDIAMUXER_OUTPUT_FORMAT_MPEG_4",
    "kImageDecoderSuccess": "ANDROID_IMAGE_DECODER_SUCCESS", "kBitmapFormatRgba8888": "ANDROID_BITMAP_FORMAT_RGBA_8888",
    "kBitmapFlagsAlphaPremultiplied": "ANDROID_BITMAP_FLAGS_ALPHA_PREMUL",
    "kBitmapCompressJpeg": "ANDROID_BITMAP_COMPRESS_FORMAT_JPEG", "kBitmapResultSuccess": "ANDROID_BITMAP_RESULT_SUCCESS",
    "kDataSpaceUnknown": "ADATASPACE_UNKNOWN", "kDataSpaceSrgb": "ADATASPACE_SRGB",
    "kCameraStreamConfigurations": "ACAMERA_SCALER_AVAILABLE_STREAM_CONFIGURATIONS",
    "kCameraLensFacingFront": "ACAMERA_LENS_FACING_FRONT",
    "kCameraControlZoomRatioRange": "ACAMERA_CONTROL_ZOOM_RATIO_RANGE", "kCameraControlZoomRatio": "ACAMERA_CONTROL_ZOOM_RATIO",
    "kIcuBreakLine": "UBRK_LINE", "kIcuBreakDone": "UBRK_DONE", "kIcuZeroError": "U_ZERO_ERROR",
}

# MaiCord's structure, the NDK's, and {MaiCord's field: the NDK's}. The alignments must match too, but for the socket
# addresses: MaiCord keeps their address as bytes (alignment 2, the NDK's 4), which only the kernel reads, by copy.
LAYOUTS = [
    ("maicord::AddrInfo", "struct addrinfo", {"flags": "ai_flags", "family": "ai_family", "type": "ai_socktype",
     "protocol": "ai_protocol", "address_length": "ai_addrlen", "canonical_name": "ai_canonname",
     "address": "ai_addr", "next": "ai_next"}),
    ("maicord::TimeSpec", "struct timespec", {"seconds": "tv_sec", "nanoseconds": "tv_nsec"}),
    ("maicord::ITimerSpec", "struct itimerspec", {"interval": "it_interval", "value": "it_value"}),
    ("maicord::PollFd", "struct pollfd", {"fd": "fd", "events": "events", "revents": "revents"}),
    ("maicord::EpollEvent", "struct epoll_event", {"events": "events", "data": "data"}),
    ("maicord::Statx", "struct statx", {"mask": "stx_mask", "mode": "stx_mode", "size": "stx_size",
     "user": "stx_uid", "change": "stx_ctime", "modify": "stx_mtime", "inode": "stx_ino"}),
    ("maicord::StatxTimestamp", "struct statx_timestamp", {"seconds": "tv_sec", "nanoseconds": "tv_nsec"}),
    ("maicord::StatFs", "struct statfs", {"type": "f_type"}),
    ("maicord::Utsname", "struct utsname", {"release": "release", "machine": "machine"}),
    ("maicord::SockAddrIn", "struct sockaddr_in", {"family": "sin_family", "port": "sin_port",
     "address": "sin_addr"}),
    ("maicord::SockAddrIn6", "struct sockaddr_in6", {"family": "sin6_family", "port": "sin6_port",
     "flow": "sin6_flowinfo", "address": "sin6_addr", "scope": "sin6_scope_id"}),
    ("maicord::SchedParam", "struct sched_param", {"priority": "sched_priority"}),
    ("maicord::PthreadAttribute", "pthread_attr_t", {}),
    ("::jvalue", "maicord_ndk_jvalue", {"j": "j", "l": "l"}),
    ("::JNINativeMethod", "maicord_ndk_JNINativeMethod", {"name": "name", "signature": "signature", "fnPtr": "fnPtr"}),
    ("::JavaVMAttachArgs", "maicord_ndk_JavaVMAttachArgs", {"version": "version", "name": "name", "group": "group"}),
    ("::ARect", "maicord_ndk_ARect", {"left": "left", "top": "top", "right": "right", "bottom": "bottom"}),
    ("::ANativeWindow_Buffer", "maicord_ndk_ANativeWindow_Buffer",
     {"width": "width", "height": "height", "stride": "stride", "format": "format", "bits": "bits"}),
    ("::AImageReader_ImageListener", "maicord_ndk_AImageReader_ImageListener",
     {"context": "context", "onImageAvailable": "onImageAvailable"}),
    ("::ACameraIdList", "maicord_ndk_ACameraIdList", {"numCameras": "numCameras", "cameraIds": "cameraIds"}),
    ("::ACameraMetadata_const_entry", "maicord_ndk_ACameraMetadata_const_entry",
     {"tag": "tag", "type": "type", "count": "count", "data": "data"}),
    ("::ACameraDevice_StateCallbacks", "maicord_ndk_ACameraDevice_StateCallbacks",
     {"context": "context", "onDisconnected": "onDisconnected", "onError": "onError"}),
    ("::ACameraCaptureSession_stateCallbacks", "maicord_ndk_ACameraCaptureSession_stateCallbacks",
     {"context": "context", "onClosed": "onClosed", "onReady": "onReady", "onActive": "onActive"}),
    ("::AndroidBitmapInfo", "maicord_ndk_AndroidBitmapInfo",
     {"width": "width", "height": "height", "stride": "stride", "format": "format", "flags": "flags"}),
]

PRELUDE = """
template <class T> constexpr int maicord_abi_kind() {
    if constexpr (__is_pointer(T) || __is_same(T, decltype(nullptr))) return 1000;
    else if constexpr (__is_same(T, __builtin_va_list)) return 2000;
    else if constexpr (__is_same(T, void)) return 0;
    else if constexpr (__is_floating_point(T)) return 100 + (int)sizeof(T);
    else if constexpr (__is_integral(T) || __is_enum(T)) return (int)sizeof(T);
    else return -1;
}
template <class F> struct MaicordSignature;
template <class R, class... A> struct MaicordSignature<R(A...)> {
    static constexpr int count = sizeof...(A);
    static constexpr int kinds[] = {maicord_abi_kind<R>(), maicord_abi_kind<A>()...};
    static constexpr bool variadic = false;
};
template <class R, class... A> struct MaicordSignature<R(A..., ...)> : MaicordSignature<R(A...)> {
    static constexpr bool variadic = true;
};
template <class R, class... A> struct MaicordSignature<R(A...) noexcept> : MaicordSignature<R(A...)> {};
template <class F, class G> constexpr bool maicord_abi_same() {
    using Left = MaicordSignature<F>;
    using Right = MaicordSignature<G>;
    if (Left::count != Right::count || Left::variadic != Right::variadic) return false;
    for (int index = 0; index <= Left::count; ++index)
        if (Left::kinds[index] < 0 || Left::kinds[index] != Right::kinds[index]) return false;
    return true;
}
"""


def read(path):
    with open(path, encoding="utf-8") as handle:
        return handle.read()


def ndk_root(argument):
    if argument:
        return argument
    if os.environ.get("ANDROID_NDK_ROOT"):
        return os.environ["ANDROID_NDK_ROOT"]
    found = sorted(glob.glob("C:/Android/ndk/*") + glob.glob(os.path.expanduser("~/Android/Sdk/ndk/*")))
    if not found:
        raise SystemExit("check_android_abi: no NDK found (--ndk or ANDROID_NDK_ROOT)")
    return found[-1]


def imports():
    """(symbol, is_data) of every import."""
    result = []
    for line in read(IMPORTS).splitlines():
        if line and not line.startswith("#"):
            parts = line.split()
            result.append((parts[1], len(parts) == 3))
    return result


def library_failures(root):
    """The imports whose library in imports.txt does not define them in the NDK's API 33 stubs: the dynamic linker would
    refuse the image (ANativeWindow_setFrameRate is libnativewindow.so's, not libandroid.so's)."""
    tools = glob.glob(os.path.join(root, "toolchains", "llvm", "prebuilt", "*", "bin"))[0]
    stubs = glob.glob(os.path.join(root, "toolchains", "llvm", "prebuilt", "*", "sysroot", "usr", "lib",
                                   "aarch64-linux-android", "33"))[0]
    entries = [line.split()[:2] for line in read(IMPORTS).splitlines() if line and not line.startswith("#")]
    libraries = sorted({library for library, _ in entries})
    # One llvm-nm for every library: -A names the file on each line.
    listing = subprocess.run([os.path.join(tools, "llvm-nm"), "-D", "-A", "--defined-only", "--format=just-symbols"] +
                             [os.path.join(stubs, library) for library in libraries],
                             capture_output=True, text=True).stdout
    defined = {(os.path.basename(path), name.split("@")[0])
               for path, name in (line.rsplit(": ", 1) for line in listing.splitlines())}
    return ["%s is not in the NDK's %s" % (symbol, library) for library, symbol in entries
            if (library, symbol) not in defined]


def syscall_name(constant):
    return "_".join(part.lower() for part in re.findall(r"[A-Z][a-z]*\d*", constant))


def struct_fields(text, name):
    """The members of `typedef struct name { ... } name;` in `text`: (member, is_callback)."""
    block = re.search(r"typedef struct %s \{(.*?)\} %s;" % (name, name), text, re.S)
    if not block:
        raise SystemExit("check_android_abi: no struct %s" % name)
    fields = []
    for line in block[1].splitlines():
        callback = re.search(r"\(\*(\w+)\)\(", line)
        member = re.search(r"(\w+);\s*$", line)
        if callback:
            fields.append((callback[1], True))
        elif member:
            fields.append((member[1], False))
    return fields


def table_entries(text, name):
    """The entries of `struct name { ... };` in `text`, a function table: (member, is_callback)."""
    block = re.search(r"struct %s \{(.*?)\n\};" % name, text, re.S)
    if not block:
        raise SystemExit("check_android_abi: no struct %s" % name)
    return [(member, True) for member in re.findall(r"\(\*(\w+)\)\(", block[1])] + \
        [(member, False) for member in re.findall(r"void\* (reserved\d);", block[1])]


def assertions():
    """(description, C++ constant expression) pairs, each of which must hold."""
    checks = []
    # A declaration that names a type the unit renames (ANativeActivity, the JNI types) has another type than the NDK's
    # by construction: it is held to the calling convention.
    renamed = re.compile(r"\b(%s)\b" % "|".join(RENAMED_TYPES))
    exact = set()
    for path in glob.glob(os.path.join(ANDROID, "*.hpp")):
        for line in read(path).splitlines():
            if not renamed.search(line):
                exact.update(re.findall(r"\b(\w+)\(", line))
    for symbol, data in imports():
        if data or symbol in exact:
            checks.append(("%s has the NDK's type" % symbol,
                           "__is_same(decltype(maicord_ndk_%s), decltype(::%s))" % (symbol, symbol)))
        else:
            checks.append(("%s has the NDK's calling convention" % symbol,
                           "maicord_abi_same<decltype(maicord_ndk_%s), decltype(::%s)>()" % (symbol, symbol)))
    syscalls = re.search(r"#elif defined\(__aarch64__\)\s*enum SyscallNumber : long \{(.*?)\};", read(SYSCALL), re.S)
    if not syscalls:
        raise SystemExit("check_android_abi: syscall.hpp has no AArch64 SyscallNumber")
    for constant, value in re.findall(r"kSys(\w+) = (\d+),", syscalls[1]):
        checks.append(("kSys%s is __NR_%s" % (constant, syscall_name(constant)),
                       "%s == __NR_%s" % (value, syscall_name(constant))))
    named = set()
    for path in (ABI, LIBC, os.path.join(ANDROID, "log.hpp"), os.path.join(ANDROID, "bionic.hpp"),
                 os.path.join(ANDROID, "jni.hpp"), os.path.join(ANDROID, "window.hpp"),
                 os.path.join(ANDROID, "aaudio.hpp"), os.path.join(ANDROID, "media.hpp"),
                 os.path.join(ANDROID, "camera.hpp"), os.path.join(ANDROID, "graphics.hpp"),
                 os.path.join(ANDROID, "icu.hpp")):
        # A constant with an x86 and an AArch64 value appears twice; the unit compiles the AArch64 one.
        for constant in dict.fromkeys(re.findall(r"inline constexpr \w+ (k\w+) = ", read(path))):
            if constant not in CONSTANTS:
                raise SystemExit("check_android_abi: no NDK expression for %s (add it to CONSTANTS)" % constant)
            named.add(constant)
            checks.append(("%s == %s" % (constant, CONSTANTS[constant]),
                           "maicord::%s == (%s)" % (constant, CONSTANTS[constant])))
    for constant in sorted(set(CONSTANTS) - named):
        raise SystemExit("check_android_abi: CONSTANTS names %s, which no header declares" % constant)
    checks.append(("RTLD_DEFAULT is a null handle", "RTLD_DEFAULT == 0"))
    checks.append(("pthread_t is 8 bytes", "sizeof(pthread_t) == 8"))
    for ours, theirs, fields in LAYOUTS:
        checks.append(("%s size" % ours, "sizeof(%s) == sizeof(%s)" % (ours, theirs)))
        if "SockAddr" not in ours:
            checks.append(("%s alignment" % ours, "alignof(%s) == alignof(%s)" % (ours, theirs)))
        for field, native in fields.items():
            checks.append(("%s::%s offset" % (ours, field),
                           "__builtin_offsetof(%s, %s) == __builtin_offsetof(%s, %s)" % (ours, field, theirs, native)))
    activity = read(os.path.join(ANDROID, "native_activity.hpp"))
    jni = read(os.path.join(ANDROID, "jni.hpp"))
    structures = [(name, struct_fields(activity, name)) for name in ("ANativeActivity", "ANativeActivityCallbacks")]
    structures += [(name, table_entries(jni, name)) for name in ("JNINativeInterface", "JNIInvokeInterface")]
    for name, members in structures:
        checks.append(("%s size" % name, "sizeof(::%s) == sizeof(maicord_ndk_%s)" % (name, name)))
        for field, callback in members:
            checks.append(("%s::%s offset" % (name, field), "__builtin_offsetof(::%s, %s) == "
                           "__builtin_offsetof(maicord_ndk_%s, %s)" % (name, field, name, field)))
            if callback:
                checks.append(("%s::%s calling convention" % (name, field), "maicord_abi_same<"
                               "__remove_pointer(decltype(::%s::%s)), __remove_pointer(decltype(maicord_ndk_%s::%s))>()"
                               % (name, field, name, field)))
            else:
                checks.append(("%s::%s type" % (name, field), "maicord_abi_kind<decltype(::%s::%s)>() == "
                               "maicord_abi_kind<decltype(maicord_ndk_%s::%s)>()" % (name, field, name, field)))
    checks.append(("ANativeActivity_onCreate has the NDK's calling convention",
                   "maicord_abi_same<ANativeActivity_createFunc, maicord_ndk_ANativeActivity_createFunc>()"))
    checks.append(("JNI_OnLoad has the NDK's calling convention",
                   "maicord_abi_same<decltype(maicord_ndk_JNI_OnLoad), decltype(::JNI_OnLoad)>()"))
    return checks


def source(checks):
    renamed = [symbol for symbol, _ in imports()] + RENAMED_TYPES
    lines = ["#define %s maicord_ndk_%s" % (name, name) for name in renamed]
    lines += ["#include <%s>" % header for header in NDK_HEADERS]
    lines += ["#undef %s" % name for name in renamed]
    # RTLD_DEFAULT is a reinterpret_cast, which no constant expression takes: its value, as an integer.
    lines += ["#undef __BIONIC_CAST", "#define __BIONIC_CAST(kind, type, value) (value)"]
    lines += ['#include "%s"' % header for header in OURS]
    lines.append(PRELUDE)
    lines += ['static_assert(%s, "%s");' % (expression, description) for description, expression in checks]
    return "\n".join(lines) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--ndk", help="the NDK root")
    arguments = parser.parse_args()
    root = ndk_root(arguments.ndk)
    compilers = glob.glob(os.path.join(root, "toolchains", "llvm", "prebuilt", "*", "bin", "clang++*"))
    compilers = [path for path in compilers if re.search(r"clang\+\+(\.exe)?$", path)]
    if not compilers:
        raise SystemExit("check_android_abi: no clang++ in %s" % root)
    checks = assertions()
    missing = library_failures(root)
    for failure in missing:
        print("check_android_abi: %s" % failure, file=sys.stderr)
    with tempfile.TemporaryDirectory() as directory:
        unit = os.path.join(directory, "android_abi.cpp")
        with open(unit, "w", encoding="utf-8") as handle:
            handle.write(source(checks))
        result = subprocess.run([compilers[0], "--target=" + TARGET, "-std=c++23", "-fsyntax-only", "-fshort-wchar",
                                 "-fms-extensions", "-Wno-ignored-attributes", "-Wno-unknown-attributes",
                                 "-ferror-limit=0", "-I", INCLUDE, unit], capture_output=True, text=True)
    if result.returncode == 0:
        if missing:
            return 1
        print("Android ABI check passed: %d assertions against the NDK at %s" % (len(checks), root))
        return 0
    failures = [line for line in result.stderr.splitlines() if "error:" in line]
    for line in failures or result.stderr.splitlines():
        print("check_android_abi: %s" % line.split("error:", 1)[-1].strip(), file=sys.stderr)
    return 1


if __name__ == "__main__":
    sys.exit(main())
