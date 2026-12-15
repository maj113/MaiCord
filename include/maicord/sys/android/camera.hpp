#pragma once

// The NDK camera interface (libcamera2ndk.so: <camera/NdkCameraManager.h>, NdkCameraDevice.h, NdkCameraCaptureSession.h,
// NdkCaptureRequest.h, NdkCameraMetadata.h), as the NDK declares it: what the camera capture
// (src/platform/capture/android/camera.cpp) uses. camera_status_t and the request template are the NDK's enums (an
// int here); the structures keep the NDK's layouts (a metadata entry's data union is one pointer).
// tools/check_android_abi.py compares the functions by calling convention, the layouts field by field and the
// constants by value.

#include "maicord/sys/android/native_activity.hpp"

extern "C" {

typedef struct ACameraManager ACameraManager;
typedef struct ACameraDevice ACameraDevice;
typedef struct ACameraMetadata ACameraMetadata;
typedef struct ACameraCaptureSession ACameraCaptureSession;
typedef struct ACaptureRequest ACaptureRequest;
typedef struct ACameraOutputTarget ACameraOutputTarget;
typedef struct ACaptureSessionOutput ACaptureSessionOutput;
typedef struct ACaptureSessionOutputContainer ACaptureSessionOutputContainer;
typedef struct ACameraCaptureSession_captureCallbacks ACameraCaptureSession_captureCallbacks;
typedef int camera_status_t;
typedef int ACameraDevice_request_template;

struct ACameraIdList {
    int numCameras;
    const char** cameraIds;
};
struct ACameraMetadata_const_entry {
    unsigned tag;
    unsigned char type;
    unsigned count;
    const void* data;
};
typedef void (*ACameraDevice_StateCallback)(void* context, ACameraDevice* device);
typedef void (*ACameraDevice_ErrorStateCallback)(void* context, ACameraDevice* device, int error);
typedef void (*ACameraDevice_ClientSharedAccessPriorityChangedCallback)(void* context, ACameraDevice* device,
                                                                        bool isPrimaryClient);
struct ACameraDevice_StateCallbacks {
    void* context;
    ACameraDevice_StateCallback onDisconnected;
    ACameraDevice_ErrorStateCallback onError;
    ACameraDevice_ClientSharedAccessPriorityChangedCallback onClientSharedAccessPriorityChanged; // newer systems
};
typedef void (*ACameraCaptureSession_stateCallback)(void* context, ACameraCaptureSession* session);
struct ACameraCaptureSession_stateCallbacks {
    void* context;
    ACameraCaptureSession_stateCallback onClosed;
    ACameraCaptureSession_stateCallback onReady;
    ACameraCaptureSession_stateCallback onActive;
};

ACameraManager* ACameraManager_create();
void ACameraManager_delete(ACameraManager* manager);
camera_status_t ACameraManager_getCameraIdList(ACameraManager* manager, ACameraIdList** cameraIdList);
void ACameraManager_deleteCameraIdList(ACameraIdList* cameraIdList);
camera_status_t ACameraManager_getCameraCharacteristics(ACameraManager* manager, const char* cameraId,
                                                        ACameraMetadata** characteristics);
camera_status_t ACameraManager_openCamera(ACameraManager* manager, const char* cameraId,
                                          ACameraDevice_StateCallbacks* callback, ACameraDevice** device);
camera_status_t ACameraMetadata_getConstEntry(const ACameraMetadata* metadata, unsigned tag,
                                              ACameraMetadata_const_entry* entry);
void ACameraMetadata_free(ACameraMetadata* metadata);
camera_status_t ACameraDevice_close(ACameraDevice* device);
camera_status_t ACameraDevice_createCaptureRequest(const ACameraDevice* device, ACameraDevice_request_template templateId,
                                                   ACaptureRequest** request);
camera_status_t ACameraDevice_createCaptureSession(ACameraDevice* device, const ACaptureSessionOutputContainer* outputs,
                                                   const ACameraCaptureSession_stateCallbacks* callbacks,
                                                   ACameraCaptureSession** session);
void ACaptureRequest_free(ACaptureRequest* request);
camera_status_t ACaptureRequest_addTarget(ACaptureRequest* request, const ACameraOutputTarget* output);
camera_status_t ACameraOutputTarget_create(ANativeWindow* window, ACameraOutputTarget** output);
void ACameraOutputTarget_free(ACameraOutputTarget* output);
camera_status_t ACaptureSessionOutputContainer_create(ACaptureSessionOutputContainer** container);
void ACaptureSessionOutputContainer_free(ACaptureSessionOutputContainer* container);
camera_status_t ACaptureSessionOutputContainer_add(ACaptureSessionOutputContainer* container,
                                                   const ACaptureSessionOutput* output);
camera_status_t ACaptureSessionOutput_create(ANativeWindow* anw, ACaptureSessionOutput** output);
void ACaptureSessionOutput_free(ACaptureSessionOutput* output);
camera_status_t ACaptureRequest_setEntry_float(ACaptureRequest* request, unsigned tag, unsigned count,
                                               const float* data);
camera_status_t ACameraCaptureSession_setRepeatingRequest(ACameraCaptureSession* session,
                                                          ACameraCaptureSession_captureCallbacks* callbacks,
                                                          int numRequests, ACaptureRequest** requests,
                                                          int* captureSequenceId);
void ACameraCaptureSession_close(ACameraCaptureSession* session);
}

namespace maicord {

inline constexpr int kCameraOk = 0;
inline constexpr int kCameraTemplateRecord = 3;
inline constexpr int kCameraTemplatePreview = 1;
inline constexpr unsigned kCameraLensFacing = 0x80005;        // byte
inline constexpr unsigned kCameraSensorOrientation = 0xE000E; // int32, degrees clockwise
inline constexpr unsigned kCameraStreamConfigurations = 0xD000A; // int32[n * 4]: format, width, height, input
inline constexpr unsigned kCameraControlZoomRatioRange = 0x1002E; // float[2]: min, max (Android 11+)
inline constexpr unsigned kCameraControlZoomRatio = 0x1002F;      // float (Android 11+)
inline constexpr int kCameraLensFacingFront = 0;

} // namespace maicord
