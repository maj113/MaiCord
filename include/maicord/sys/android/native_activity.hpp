#pragma once

// <android/native_activity.h> (libandroid.so), declared as the NDK declares it: the entry NativeActivity calls in
// the image (ANativeActivity_onCreate, on the main thread, with the activity's callbacks to fill in) and the activity
// record. The JNI, window, input and asset types are opaque here. tools/check_android_abi.py compares both structures
// with the NDK's.

#include <stddef.h>
#include <stdint.h>

struct _JavaVM;
struct _JNIEnv;
class _jobject;
typedef _JavaVM JavaVM;
typedef _JNIEnv JNIEnv;
typedef _jobject* jobject;
struct AAssetManager;
typedef struct AAssetManager AAssetManager;
struct AInputQueue;
typedef struct AInputQueue AInputQueue;
struct ANativeWindow;
typedef struct ANativeWindow ANativeWindow;
struct ARect;
typedef struct ARect ARect;

extern "C" {

struct ANativeActivityCallbacks;
typedef struct ANativeActivity {
    struct ANativeActivityCallbacks* callbacks;
    JavaVM* vm;
    JNIEnv* env;
    jobject clazz;
    const char* internalDataPath;
    const char* externalDataPath;
    int32_t sdkVersion;
    void* instance;
    AAssetManager* assetManager;
    const char* obbPath;
} ANativeActivity;

typedef struct ANativeActivityCallbacks {
    void (*onStart)(ANativeActivity* activity);
    void (*onResume)(ANativeActivity* activity);
    void* (*onSaveInstanceState)(ANativeActivity* activity, size_t* outSize);
    void (*onPause)(ANativeActivity* activity);
    void (*onStop)(ANativeActivity* activity);
    void (*onDestroy)(ANativeActivity* activity);
    void (*onWindowFocusChanged)(ANativeActivity* activity, int hasFocus);
    void (*onNativeWindowCreated)(ANativeActivity* activity, ANativeWindow* window);
    void (*onNativeWindowResized)(ANativeActivity* activity, ANativeWindow* window);
    void (*onNativeWindowRedrawNeeded)(ANativeActivity* activity, ANativeWindow* window);
    void (*onNativeWindowDestroyed)(ANativeActivity* activity, ANativeWindow* window);
    void (*onInputQueueCreated)(ANativeActivity* activity, AInputQueue* queue);
    void (*onInputQueueDestroyed)(ANativeActivity* activity, AInputQueue* queue);
    void (*onContentRectChanged)(ANativeActivity* activity, const ARect* rect);
    void (*onConfigurationChanged)(ANativeActivity* activity);
    void (*onLowMemory)(ANativeActivity* activity);
} ANativeActivityCallbacks;

typedef void ANativeActivity_createFunc(ANativeActivity* activity, void* savedState, size_t savedStateSize);
// The image defines it (with default visibility: the one symbol NativeActivity looks up).
extern ANativeActivity_createFunc ANativeActivity_onCreate;
}
