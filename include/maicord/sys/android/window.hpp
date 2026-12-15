#pragma once

// The NDK's window, input, looper, choreographer, configuration, asset and trace interface (libandroid.so:
// <android/looper.h>, input.h, keycodes.h, native_window.h, choreographer.h, configuration.h, asset_manager_jni.h,
// trace.h and the soft-keyboard calls of native_activity.h), declared as the NDK declares it: what the window backend
// (src/platform/window/android) and the activity glue (src/app/android) use. The constants are the NDK's enumerators
// under MaiCord names. tools/check_android_abi.py compares every declaration and constant with the NDK's.

#include "maicord/sys/android/native_activity.hpp"

struct ALooper;
typedef struct ALooper ALooper;
struct AInputEvent;
typedef struct AInputEvent AInputEvent;
struct AChoreographer;
typedef struct AChoreographer AChoreographer;
struct AConfiguration;
typedef struct AConfiguration AConfiguration;

extern "C" {

// <android/looper.h>
typedef int (*ALooper_callbackFunc)(int fd, int events, void* data);
ALooper* ALooper_forThread();
int ALooper_addFd(ALooper* looper, int fd, int ident, int events, ALooper_callbackFunc callback, void* data);
int ALooper_removeFd(ALooper* looper, int fd);

// <android/input.h>
int32_t AInputEvent_getType(const AInputEvent* event);
int32_t AInputEvent_getDeviceId(const AInputEvent* event);
int32_t AInputEvent_getSource(const AInputEvent* event);
int32_t AKeyEvent_getAction(const AInputEvent* key_event);
int32_t AKeyEvent_getKeyCode(const AInputEvent* key_event);
int32_t AKeyEvent_getMetaState(const AInputEvent* key_event);
int32_t AKeyEvent_getRepeatCount(const AInputEvent* key_event);
int64_t AKeyEvent_getEventTime(const AInputEvent* key_event);
int32_t AMotionEvent_getAction(const AInputEvent* motion_event);
int32_t AMotionEvent_getMetaState(const AInputEvent* motion_event);
int32_t AMotionEvent_getButtonState(const AInputEvent* motion_event);
int64_t AMotionEvent_getEventTime(const AInputEvent* motion_event);
size_t AMotionEvent_getPointerCount(const AInputEvent* motion_event);
int32_t AMotionEvent_getPointerId(const AInputEvent* motion_event, size_t pointer_index);
float AMotionEvent_getX(const AInputEvent* motion_event, size_t pointer_index);
float AMotionEvent_getY(const AInputEvent* motion_event, size_t pointer_index);
float AMotionEvent_getAxisValue(const AInputEvent* motion_event, int32_t axis, size_t pointer_index);
size_t AMotionEvent_getHistorySize(const AInputEvent* motion_event);
int64_t AMotionEvent_getHistoricalEventTime(const AInputEvent* motion_event, size_t history_index);
float AMotionEvent_getHistoricalX(const AInputEvent* motion_event, size_t pointer_index, size_t history_index);
float AMotionEvent_getHistoricalY(const AInputEvent* motion_event, size_t pointer_index, size_t history_index);
void AInputQueue_attachLooper(AInputQueue* queue, ALooper* looper, int ident, ALooper_callbackFunc callback,
                              void* data);
void AInputQueue_detachLooper(AInputQueue* queue);
int32_t AInputQueue_getEvent(AInputQueue* queue, AInputEvent** outEvent);
int32_t AInputQueue_preDispatchEvent(AInputQueue* queue, AInputEvent* event);
void AInputQueue_finishEvent(AInputQueue* queue, AInputEvent* event, int handled);

// <android/native_window.h>
int32_t ANativeWindow_getWidth(ANativeWindow* window);
int32_t ANativeWindow_getHeight(ANativeWindow* window);
int32_t ANativeWindow_setFrameRate(ANativeWindow* window, float frameRate, int8_t compatibility);

// <android/choreographer.h>
typedef void (*AChoreographer_frameCallback64)(int64_t frameTimeNanos, void* data);
AChoreographer* AChoreographer_getInstance();
void AChoreographer_postFrameCallback64(AChoreographer* choreographer, AChoreographer_frameCallback64 callback,
                                        void* data);

// <android/asset_manager_jni.h>
AAssetManager* AAssetManager_fromJava(JNIEnv* env, jobject assetManager);

// <android/configuration.h>
AConfiguration* AConfiguration_new();
void AConfiguration_fromAssetManager(AConfiguration* out, AAssetManager* am);
int32_t AConfiguration_getDensity(AConfiguration* config);
int32_t AConfiguration_getUiModeNight(AConfiguration* config);

// <android/trace.h>
bool ATrace_isEnabled();
void ATrace_beginSection(const char* sectionName);
void ATrace_endSection();

// <android/native_activity.h>
void ANativeActivity_setWindowFlags(ANativeActivity* activity, uint32_t addFlags, uint32_t removeFlags);
}

namespace maicord {

// ALOOPER_POLL_CALLBACK, ALOOPER_EVENT_INPUT.
inline constexpr int kLooperPollCallback = -2;
inline constexpr int kLooperEventInput = 1;
// AINPUT_EVENT_TYPE_*, AINPUT_SOURCE_* (a source's class is its low byte).
inline constexpr int32_t kInputEventKey = 1;
inline constexpr int32_t kInputEventMotion = 2;
inline constexpr int32_t kInputSourceMouse = 0x2002;
// AKEY_EVENT_ACTION_*, AMOTION_EVENT_ACTION_* (the index of a pointer that went down or up is in the bits above the mask).
inline constexpr int32_t kKeyActionDown = 0;
inline constexpr int32_t kKeyActionUp = 1;
inline constexpr int32_t kMotionActionMask = 0xff;
inline constexpr int32_t kMotionActionPointerIndexShift = 8;
inline constexpr int32_t kMotionActionDown = 0;
inline constexpr int32_t kMotionActionUp = 1;
inline constexpr int32_t kMotionActionMove = 2;
inline constexpr int32_t kMotionActionCancel = 3;
inline constexpr int32_t kMotionActionPointerDown = 5;
inline constexpr int32_t kMotionActionPointerUp = 6;
inline constexpr int32_t kMotionActionHoverMove = 7;
inline constexpr int32_t kMotionActionScroll = 8;
inline constexpr int32_t kMotionActionHoverEnter = 9;
inline constexpr int32_t kMotionActionHoverExit = 10;
inline constexpr int32_t kMotionActionButtonPress = 11;
inline constexpr int32_t kMotionActionButtonRelease = 12;
// AMOTION_EVENT_AXIS_*, AMOTION_EVENT_BUTTON_*.
inline constexpr int32_t kMotionAxisVerticalScroll = 9;
inline constexpr int32_t kMotionAxisHorizontalScroll = 10;
inline constexpr int32_t kMotionButtonPrimary = 1;
inline constexpr int32_t kMotionButtonSecondary = 2;
inline constexpr int32_t kMotionButtonTertiary = 4;
// AMETA_*_ON.
inline constexpr int32_t kMetaShift = 0x01;
inline constexpr int32_t kMetaAlt = 0x02;
inline constexpr int32_t kMetaCtrl = 0x1000;
inline constexpr int32_t kMetaMeta = 0x10000;
inline constexpr int32_t kMetaCapsLock = 0x100000;
inline constexpr int32_t kMetaNumLock = 0x200000;
// AKEYCODE_*: the keys the backend translates without the key character map.
inline constexpr int32_t kKeycodeBack = 4;
inline constexpr int32_t kKeycodeDpadUp = 19;
inline constexpr int32_t kKeycodeDpadDown = 20;
inline constexpr int32_t kKeycodeDpadLeft = 21;
inline constexpr int32_t kKeycodeDpadRight = 22;
inline constexpr int32_t kKeycodeA = 29;
inline constexpr int32_t kKeycodeZ = 54;
inline constexpr int32_t kKeycode0 = 7;
inline constexpr int32_t kKeycode9 = 16;
inline constexpr int32_t kKeycodeTab = 61;
inline constexpr int32_t kKeycodeSpace = 62;
inline constexpr int32_t kKeycodeEnter = 66;
inline constexpr int32_t kKeycodeDel = 67;
inline constexpr int32_t kKeycodePageUp = 92;
inline constexpr int32_t kKeycodePageDown = 93;
inline constexpr int32_t kKeycodeEscape = 111;
inline constexpr int32_t kKeycodeForwardDel = 112;
inline constexpr int32_t kKeycodeMoveHome = 122;
inline constexpr int32_t kKeycodeMoveEnd = 123;
// ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_DEFAULT; ACONFIGURATION_UI_MODE_NIGHT_YES; AWINDOW_FLAG_KEEP_SCREEN_ON and
// AWINDOW_FLAG_SECURE (the window flags ANativeActivity_setWindowFlags sets).
inline constexpr int8_t kFrameRateCompatibilityDefault = 0;
inline constexpr int32_t kConfigurationUiModeNightYes = 2;
inline constexpr uint32_t kWindowFlagKeepScreenOn = 0x80;
inline constexpr uint32_t kWindowFlagSecure = 0x2000;

} // namespace maicord
