// The call's camera on Android (camera_capture.hpp): Camera2 through the NDK. One capture session draws each picture into
// two outputs: the camera encoder's input window, published on the capture target, and an image reader whose newest
// image the renderer samples as the self-view (an external texture over its hardware buffer, as the video decoders'
// pictures are). The record template keeps the camera at its steady 30 fps. A new encoder window (or none) makes the
// session again with the outputs there are; the device stays open.
//
// The pictures keep the sensor's orientation: camera_orientation turns the sensor's mounting and the display's rotation
// into clockwise quarter turns, as libwebrtc's Camera2Session does (the back camera counts the display's rotation the
// other way), and the stream sends them in the video orientation extension.
//
// Zoom is Camera2's CONTROL_ZOOM_RATIO within the camera's CONTROL_ZOOM_RATIO_RANGE (Android 11 and later), set on the
// repeating request, as Discord's own client (phoenix) zooms: both outputs show the zoomed picture.
//
// Scan QR Code (CameraSink::luma) adds a third output, a CPU-read YUV reader whose listener hands the newest
// picture's luma plane to the sink on the reader's own thread, one at a time (acquireLatestImage drops the pictures that
// came meanwhile), and asks for the preview template's continuous autofocus.
#include "maicord/core/android/permission.hpp"
#include "maicord/core/log.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "maicord/core/time.hpp"
#include "maicord/gpu/api.hpp"
#include "maicord/gpu/video_planes.hpp"
#include "maicord/platform/capture/camera_capture.hpp"
#include "maicord/sys/android/camera.hpp"
#include "maicord/sys/android/media.hpp"

namespace maicord {
namespace {

constexpr u32 kPreviewImages = 3;
constexpr u32 kPlanes = 6; // the reader's buffers and a few more after a switch
constexpr int kFormatPrivate = 0x22;
constexpr u32 kLumaImages = 3; // the one the sink reads, the newest, and one the camera fills
constexpr u64 kRotationCheckMs = 250;
constexpr const char* kCameraPermission = "android.permission.CAMERA";

struct Plane {
    u64 id;
    GpuTexture* texture;
    GpuSrv* view;
};

} // namespace

struct CameraCapture {
    CameraSink sink;
    CaptureTarget* target;
    GpuDevice* gpu;
    CameraFacing facing;
    ACameraDevice_StateCallbacks callbacks; // the device's, for as long as it is open
    // Under the target's lock: the device, the session and its outputs.
    ACameraManager* manager;
    ACameraDevice* device;
    ACameraCaptureSession* session;
    ACaptureRequest* request;
    ACaptureSessionOutputContainer* outputs;
    ACaptureSessionOutput* output[3];
    ACameraOutputTarget* output_target[3];
    ANativeWindow* window; // the encoder's, when the session draws into it
    AImageReader* reader;
    ANativeWindow* preview_window;
    AImageReader* luma_reader; // Scan QR Code's
    ANativeWindow* luma_window;
    SRWLOCK luma_lock; // held while the sink reads a picture
    u32 width, height, luma_width, luma_height;
    int sensor_orientation;
    float zoom_min, zoom_max, zoom; // the open camera's range and the zoom in use (1 without zoom)
    bool front, waiting, ended;
    // The renderer's thread: the image the self-view holds and the planes of the reader's buffers.
    AImage* image;
    u8 image_plane;
    Plane planes[kPlanes];
    u32 sequence;
    // Any thread.
    volatile u8 quarters;
    volatile u64 quarters_checked_ms;
};

namespace {

SRWLOCK g_lock; // the capture waiting for the permission, and the device callbacks' end
CameraCapture* g_waiting;

void ended(CameraCapture* c, CaptureEnd reason) noexcept {
    AcquireSRWLockExclusive(&g_lock);
    const bool first = !c->ended;
    c->ended = true;
    ReleaseSRWLockExclusive(&g_lock);
    if (first) c->sink.ended(c->sink.context, reason);
}

void on_disconnected(void* context, ACameraDevice*) {
    log_write(LogLevel::info, "camera", "disconnected");
    ended(static_cast<CameraCapture*>(context), CaptureEnd::closed);
}
void on_error(void* context, ACameraDevice*, int error) {
    log_u64(LogLevel::warning, "camera", "device_error", static_cast<u64>(error));
    ended(static_cast<CameraCapture*>(context), error == 1 || error == 2 ? CaptureEnd::closed : CaptureEnd::failed);
}
void on_session(void*, ACameraCaptureSession*) {}

// Under the target's lock: the session goes, and with it every output.
void close_session(CameraCapture* c) noexcept {
    if (c->session) ACameraCaptureSession_close(c->session);
    if (c->request) ACaptureRequest_free(c->request);
    for (u32 i = 0; i < 3; ++i) {
        if (c->output_target[i]) ACameraOutputTarget_free(c->output_target[i]);
        if (c->output[i]) ACaptureSessionOutput_free(c->output[i]);
        c->output_target[i] = nullptr;
        c->output[i] = nullptr;
    }
    if (c->outputs) ACaptureSessionOutputContainer_free(c->outputs);
    c->session = nullptr;
    c->request = nullptr;
    c->outputs = nullptr;
}

// Under the target's lock: a session drawing into the self-view and, when there is one, the encoder's window.
void make_session(CameraCapture* c, ANativeWindow* window) noexcept {
    close_session(c);
    c->window = window;
    if (!c->device || c->ended) return;
    static const ACameraCaptureSession_stateCallbacks kCallbacks{nullptr, on_session, on_session, on_session};
    ANativeWindow* const windows[3]{c->preview_window, window, c->luma_window};
    bool ok = ACaptureSessionOutputContainer_create(&c->outputs) == kCameraOk &&
              ACameraDevice_createCaptureRequest(c->device, c->sink.luma ? kCameraTemplatePreview : kCameraTemplateRecord,
                                                 &c->request) == kCameraOk;
    for (u32 i = 0; ok && i < 3; ++i)
        ok = !windows[i] || (ACaptureSessionOutput_create(windows[i], &c->output[i]) == kCameraOk &&
             ACaptureSessionOutputContainer_add(c->outputs, c->output[i]) == kCameraOk &&
             ACameraOutputTarget_create(windows[i], &c->output_target[i]) == kCameraOk &&
             ACaptureRequest_addTarget(c->request, c->output_target[i]) == kCameraOk);
    ok = ok && ACameraDevice_createCaptureSession(c->device, c->outputs, &kCallbacks, &c->session) == kCameraOk &&
         (c->zoom_max <= c->zoom_min ||
          ACaptureRequest_setEntry_float(c->request, kCameraControlZoomRatio, 1, &c->zoom) == kCameraOk) &&
         ACameraCaptureSession_setRepeatingRequest(c->session, nullptr, 1, &c->request, nullptr) == kCameraOk;
    if (!ok) {
        log_write(LogLevel::warning, "camera", "session_refused");
        close_session(c);
    }
}

void retarget(void* producer, ANativeWindow* window, u32, u32) noexcept {
    auto* c = static_cast<CameraCapture*>(producer);
    if (window != c->window || !c->session) make_session(c, window);
}

// Opening, switching and closing happen once per call or switch: compiled for size.
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)

// The id of the first camera facing `facing` (any camera when none does), with its mounting and the extent it draws
// at; false without a camera. `id` holds the id's bytes.
bool find(CameraCapture* c, CameraFacing facing, char* id, u32 capacity) noexcept {
    ACameraIdList* list = nullptr;
    if (ACameraManager_getCameraIdList(c->manager, &list) != kCameraOk || !list) return false;
    int chosen = -1;
    for (int pass = 0; pass < 2 && chosen < 0; ++pass)
        for (int i = 0; i < list->numCameras && chosen < 0; ++i) {
            ACameraMetadata* metadata = nullptr;
            if (ACameraManager_getCameraCharacteristics(c->manager, list->cameraIds[i], &metadata) != kCameraOk)
                continue;
            ACameraMetadata_const_entry entry{};
            const bool front = ACameraMetadata_getConstEntry(metadata, kCameraLensFacing, &entry) == kCameraOk &&
                               entry.count && *static_cast<const u8*>(entry.data) == kCameraLensFacingFront;
            if (pass || front == (facing == CameraFacing::front)) {
                chosen = i;
                c->front = front;
                c->sensor_orientation = ACameraMetadata_getConstEntry(metadata, kCameraSensorOrientation, &entry) ==
                                                    kCameraOk && entry.count
                                            ? *static_cast<const i32*>(entry.data)
                                            : 0;
                // Its zoom (Android 11 and later); none where the range is missing or one factor.
                c->zoom_min = c->zoom_max = c->zoom = 1;
                if (ACameraMetadata_getConstEntry(metadata, kCameraControlZoomRatioRange, &entry) == kCameraOk &&
                    entry.count >= 2) {
                    const float* range = static_cast<const float*>(entry.data);
                    if (range[0] > 0 && range[0] <= 1 && range[1] > range[0]) {
                        c->zoom_min = range[0];
                        c->zoom_max = range[1];
                    }
                }
                // 1280x720 where the camera draws it into a surface (and as YUV for Scan QR Code), else 640x480
                // (every camera has VGA).
                bool hd = false, luma_hd = false;
                if (ACameraMetadata_getConstEntry(metadata, kCameraStreamConfigurations, &entry) == kCameraOk)
                    for (u32 n = 0; n + 3 < entry.count; n += 4) {
                        const i32* v = static_cast<const i32*>(entry.data) + n;
                        const bool output_720p = v[1] == 1280 && v[2] == 720 && !v[3];
                        hd = hd || (v[0] == kFormatPrivate && output_720p);
                        luma_hd = luma_hd || (v[0] == kImageFormatYuv420 && output_720p);
                    }
                c->width = hd ? 1280 : 640;
                c->height = hd ? 720 : 480;
                c->luma_width = luma_hd ? 1280 : 640;
                c->luma_height = luma_hd ? 720 : 480;
            }
            ACameraMetadata_free(metadata);
        }
    u32 bytes = 0;
    if (chosen >= 0)
        for (const char* text = list->cameraIds[chosen]; text[bytes] && bytes + 1 < capacity; ++bytes)
            id[bytes] = text[bytes];
    id[bytes] = 0;
    ACameraManager_deleteCameraIdList(list);
    return chosen >= 0;
}

// The reader's thread: the newest picture's luma plane to the sink, unless the capture has ended.
void on_luma(void* context, AImageReader* reader) {
    auto* c = static_cast<CameraCapture*>(context);
    AcquireSRWLockExclusive(&c->luma_lock);
    AImage* image = nullptr;
    if (!__atomic_load_n(&c->ended, __ATOMIC_ACQUIRE) && AImageReader_acquireLatestImage(reader, &image) == kMediaOk &&
        image) {
        __UINT8_TYPE__* data = nullptr;
        int bytes = 0, stride = 0;
        if (AImage_getPlaneData(image, 0, &data, &bytes) == kMediaOk &&
            AImage_getPlaneRowStride(image, 0, &stride) == kMediaOk && data && stride >= static_cast<int>(c->luma_width) &&
            static_cast<u64>(stride) * (c->luma_height - 1) + c->luma_width <= static_cast<u64>(bytes))
            c->sink.luma(c->sink.context, data, c->luma_width, c->luma_height, static_cast<u32>(stride));
        AImage_delete(image);
    }
    ReleaseSRWLockExclusive(&c->luma_lock);
}

void release_plane(Plane* plane) noexcept {
    gpu_release(plane->view);
    gpu_release(plane->texture);
    *plane = {};
}

// The renderer's thread: the held image back to the reader behind the read fence, and (all) the planes.
void release_preview(CameraCapture* c, bool planes) noexcept {
    if (c->image)
        AImage_deleteAsync(c->image, gpu_video_plane_take_read_fence(c->planes[c->image_plane].texture));
    c->image = nullptr;
    for (u32 i = 0; planes && i < kPlanes; ++i) release_plane(&c->planes[i]);
}

// Under the target's lock: the device of `facing` and its self-view reader; the session follows the encoder's window.
bool open(CameraCapture* c, CameraFacing facing) noexcept {
    c->callbacks = {c, on_disconnected, on_error, nullptr};
    char id[64];
    if (!find(c, facing, id, sizeof(id))) return false;
    c->facing = c->front ? CameraFacing::front : CameraFacing::back;
    if (c->reader) AImageReader_delete(c->reader);
    c->reader = nullptr;
    c->preview_window = nullptr;
    if (c->sink.luma && !c->luma_reader) {
        AImageReader_ImageListener listener{c, on_luma};
        if (AImageReader_newWithUsage(static_cast<int>(c->luma_width), static_cast<int>(c->luma_height),
                                      kImageFormatYuv420, kHardwareBufferCpuReadOften, kLumaImages,
                                      &c->luma_reader) != kMediaOk ||
            AImageReader_getWindow(c->luma_reader, &c->luma_window) != kMediaOk ||
            AImageReader_setImageListener(c->luma_reader, &listener) != kMediaOk)
            return false;
    }
    const bool ok = AImageReader_newWithUsage(static_cast<int>(c->width), static_cast<int>(c->height), kFormatPrivate,
                                              kHardwareBufferGpuSampled, kPreviewImages, &c->reader) == kMediaOk &&
                    AImageReader_getWindow(c->reader, &c->preview_window) == kMediaOk &&
                    ACameraManager_openCamera(c->manager, id, &c->callbacks, &c->device) == kCameraOk;
    __atomic_store_n(&c->quarters_checked_ms, 0, __ATOMIC_RELEASE);
    log_write(ok ? LogLevel::info : LogLevel::warning, "camera", ok ? "opened" : "open_refused");
    return ok;
}

void close_device(CameraCapture* c) noexcept {
    close_session(c);
    if (c->device) ACameraDevice_close(c->device);
    c->device = nullptr;
}

// The camera opens (on the permission's answer too) and draws into the encoder's window from then on.
void begin(CameraCapture* c) noexcept {
    AcquireSRWLockExclusive(&c->target->lock);
    const bool ok = open(c, c->facing);
    ReleaseSRWLockExclusive(&c->target->lock);
    if (!ok) {
        ended(c, CaptureEnd::unsupported);
        return;
    }
    c->sink.extent(c->sink.context, c->width, c->height);
    capture_target_attach(c->target, c, retarget);
}

#pragma clang attribute pop

} // namespace

u32 camera_count() noexcept {
    ACameraManager* manager = ACameraManager_create();
    ACameraIdList* list = nullptr;
    u32 count = 0;
    if (manager && ACameraManager_getCameraIdList(manager, &list) == kCameraOk && list) {
        count = static_cast<u32>(list->numCameras);
        ACameraManager_deleteCameraIdList(list);
    }
    if (manager) ACameraManager_delete(manager);
    return count;
}

CameraCapture* camera_start(const CameraOptions& options, const CameraSink& sink) noexcept {
    if (!options.target || !options.device) return nullptr;
    auto* c = commit_pages<CameraCapture>();
    if (!c) return nullptr;
    c->sink = sink;
    c->target = options.target;
    c->gpu = options.device;
    c->facing = options.facing;
    c->manager = ACameraManager_create();
    if (!c->manager) {
        pages_release(c, sizeof(CameraCapture));
        return nullptr;
    }
    // A process without Java (a shell executable) has no runtime permission to ask for: the camera service decides.
    JniScope jni;
    if (android_permission_granted(jni, kCameraPermission)) {
        begin(c);
        return c;
    }
    // Asked for at the first use, while the activity is in front (MainActivity.onRequestPermissionsResult, code 3).
    AcquireSRWLockExclusive(&g_lock);
    g_waiting = c;
    c->waiting = true;
    ReleaseSRWLockExclusive(&g_lock);
    android_permission_request(jni, &kCameraPermission, 1, 3);
    log_write(LogLevel::info, "camera", "permission_asked");
    return c;
}

void camera_android_permission_answered() noexcept {
    AcquireSRWLockExclusive(&g_lock);
    CameraCapture* c = g_waiting;
    g_waiting = nullptr;
    if (c) c->waiting = false;
    ReleaseSRWLockExclusive(&g_lock);
    if (!c) return;
    JniScope jni;
    if (android_permission_granted(jni, kCameraPermission)) begin(c);
    else ended(c, CaptureEnd::denied);
}

void camera_stop(CameraCapture* c) noexcept {
    if (!c) return;
    AcquireSRWLockExclusive(&g_lock);
    if (g_waiting == c) g_waiting = nullptr;
    c->ended = true; // no callback after this returns
    ReleaseSRWLockExclusive(&g_lock);
    capture_target_detach(c->target);
    AcquireSRWLockExclusive(&c->target->lock);
    close_device(c);
    ReleaseSRWLockExclusive(&c->target->lock);
    release_preview(c, true);
    if (c->reader) AImageReader_delete(c->reader);
    if (c->luma_reader) {
        // A picture the sink is reading finishes first; the listener sees the end after that.
        AcquireSRWLockExclusive(&c->luma_lock);
        ReleaseSRWLockExclusive(&c->luma_lock);
        AImageReader_delete(c->luma_reader);
    }
    ACameraManager_delete(c->manager);
    pages_release(c, sizeof(CameraCapture));
}

bool camera_switch(CameraCapture* c) noexcept {
    const CameraFacing other = c->facing == CameraFacing::front ? CameraFacing::back : CameraFacing::front;
    AcquireSRWLockExclusive(&c->target->lock);
    bool ok = !c->ended && c->device;
    if (ok) {
        close_device(c);
        ok = open(c, other);
        if (ok) make_session(c, c->target->window);
    }
    ReleaseSRWLockExclusive(&c->target->lock);
    if (!ok) {
        ended(c, CaptureEnd::failed);
        return false;
    }
    c->sink.extent(c->sink.context, c->width, c->height);
    return c->facing == other;
}

CameraFacing camera_facing(const CameraCapture* c) noexcept { return c->facing; }

CameraZoom camera_zoom(CameraCapture* c) noexcept {
    AcquireSRWLockShared(&c->target->lock);
    const CameraZoom zoom = c->device ? CameraZoom{c->zoom_min, c->zoom_max, c->zoom} : CameraZoom{1, 1, 1};
    ReleaseSRWLockShared(&c->target->lock);
    return zoom;
}

bool camera_set_zoom(CameraCapture* c, float ratio) noexcept {
    AcquireSRWLockExclusive(&c->target->lock);
    bool ok = c->device && !c->ended && c->zoom_max > c->zoom_min && ratio == ratio;
    if (ok) {
        c->zoom = ratio < c->zoom_min ? c->zoom_min : ratio > c->zoom_max ? c->zoom_max : ratio;
        // The running session takes it on its repeating request; a session made later starts with it.
        if (c->session && c->request)
            ok = ACaptureRequest_setEntry_float(c->request, kCameraControlZoomRatio, 1, &c->zoom) == kCameraOk &&
                 ACameraCaptureSession_setRepeatingRequest(c->session, nullptr, 1, &c->request, nullptr) == kCameraOk;
        if (!ok) log_write(LogLevel::warning, "camera", "zoom_refused");
    }
    ReleaseSRWLockExclusive(&c->target->lock);
    return ok;
}

u8 camera_orientation(CameraCapture* c) noexcept {
    const u64 now = clock_monotonic_milliseconds();
    if (now >= __atomic_load_n(&c->quarters_checked_ms, __ATOMIC_ACQUIRE) + kRotationCheckMs) {
        // Display.getRotation: Surface.ROTATION_0 to ROTATION_270, the screen's turn counter-clockwise from natural.
        JniScope jni;
        jobject display = jni.call<jobject>(jni_activity(), "android/content/Context", "getDisplay",
                                            "()Landroid/view/Display;");
        const i32 rotation = jni.call<jint>(display, "android/view/Display", "getRotation", "()I") * 90;
        const i32 turned = c->front ? rotation : 360 - rotation;
        __atomic_store_n(&c->quarters, static_cast<u8>((c->sensor_orientation + turned) % 360 / 90), __ATOMIC_RELEASE);
        __atomic_store_n(&c->quarters_checked_ms, now, __ATOMIC_RELEASE);
    }
    return __atomic_load_n(&c->quarters, __ATOMIC_ACQUIRE);
}

bool camera_preview(CameraCapture* c, GpuVideoFrame* frame, u32* sequence) noexcept {
    AImage* image = nullptr;
    AHardwareBuffer* buffer = nullptr;
    if (c->reader && AImageReader_acquireLatestImage(c->reader, &image) == kMediaOk && image &&
        AImage_getHardwareBuffer(image, &buffer) == kMediaOk && buffer) {
        AHardwareBuffer_Desc desc{};
        AHardwareBuffer_describe(buffer, &desc);
        __UINT64_TYPE__ id = 0;
        AHardwareBuffer_getId(buffer, &id);
        release_preview(c, false);
        u32 slot = kPlanes;
        for (u32 i = 0; i < kPlanes && slot == kPlanes; ++i)
            if (c->planes[i].texture && c->planes[i].id == id) slot = i;
        // A new buffer takes a free plane, else the oldest one (a switch brings new buffers).
        for (u32 i = 0; i < kPlanes && slot == kPlanes; ++i)
            if (!c->planes[i].texture) slot = i;
        if (slot == kPlanes) {
            slot = c->sequence % kPlanes;
            release_plane(&c->planes[slot]);
        }
        Plane& plane = c->planes[slot];
        if (!plane.texture && gpu_ok(gpu_video_plane_import_hardware_buffer(c->gpu, buffer, desc.width, desc.height,
                                                                            &plane.texture, &plane.view)))
            plane.id = id;
        if (plane.texture) {
            c->image = image;
            c->image_plane = static_cast<u8>(slot);
            ++c->sequence;
            image = nullptr;
        }
    }
    if (image) AImage_delete(image);
    if (!c->image) return false;
    const Plane& plane = c->planes[c->image_plane];
    gpu_retain(plane.texture);
    gpu_retain(plane.view);
    gpu_retain(plane.view);
    *frame = {};
    frame->texture = plane.texture;
    frame->width = c->width;
    frame->height = c->height;
    frame->rotation = camera_orientation(c);
    frame->luma = frame->chroma = plane.view;
    *sequence = c->sequence;
    return true;
}

} // namespace maicord
