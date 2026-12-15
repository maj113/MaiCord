#pragma once

// The NDK media interface of the video decoders (libmediandk.so: <media/NdkMediaCodec.h>, <media/NdkMediaFormat.h>,
// <media/NdkImageReader.h>, <media/NdkImage.h>, <media/NdkMediaExtractor.h>, <media/NdkMediaMuxer.h>;
// libnativewindow.so: <android/hardware_buffer.h>), as the NDK declares it. A decoder renders into an image reader's
// window, and the renderer samples each image's hardware buffer as an external texture; Scan QR Code's camera reads the
// luma plane of a CPU-read reader's images; an uploaded video's transcode reads its file with an extractor and writes
// the new one with a muxer. Every import is in
// src/core/android/imports.txt; tools/check_android_abi.py compares these declarations with the NDK's: exactly, but
// by calling convention where one names media_status_t (the NDK's enum, here its int) or one of the structures, which
// it compares field by field; the constants by value.

#include "maicord/sys/android/native_activity.hpp"

extern "C" {

typedef struct AMediaCodec AMediaCodec;
typedef struct AMediaFormat AMediaFormat;
typedef struct AMediaCrypto AMediaCrypto;
typedef struct AImageReader AImageReader;
typedef struct AImage AImage;
typedef struct AHardwareBuffer AHardwareBuffer;
typedef struct AMediaExtractor AMediaExtractor;
typedef struct AMediaMuxer AMediaMuxer;
typedef int media_status_t;
typedef int OutputFormat;

struct AMediaCodecBufferInfo {
    int offset;
    int size;
    __INT64_TYPE__ presentationTimeUs;
    unsigned flags;
};
struct AImageCropRect {
    int left;
    int top;
    int right;
    int bottom;
};
typedef void (*AImageReader_ImageCallback)(void* context, AImageReader* reader);
struct AImageReader_ImageListener {
    void* context;
    AImageReader_ImageCallback onImageAvailable;
};
struct AHardwareBuffer_Desc {
    unsigned width;
    unsigned height;
    unsigned layers;
    unsigned format;
    __UINT64_TYPE__ usage;
    unsigned stride;
    unsigned rfu0;
    __UINT64_TYPE__ rfu1;
};

AMediaCodec* AMediaCodec_createCodecByName(const char* name);
AMediaCodec* AMediaCodec_createDecoderByType(const char* mime_type);
media_status_t AMediaCodec_getName(AMediaCodec* codec, char** out_name);
void AMediaCodec_releaseName(AMediaCodec* codec, char* name);
media_status_t AMediaCodec_configure(AMediaCodec* codec, const AMediaFormat* format, ANativeWindow* surface,
                                     AMediaCrypto* crypto, unsigned flags);
media_status_t AMediaCodec_start(AMediaCodec* codec);
media_status_t AMediaCodec_flush(AMediaCodec* codec);
media_status_t AMediaCodec_delete(AMediaCodec* codec);
long AMediaCodec_dequeueInputBuffer(AMediaCodec* codec, __INT64_TYPE__ timeoutUs);
unsigned char* AMediaCodec_getInputBuffer(AMediaCodec* codec, __SIZE_TYPE__ idx, __SIZE_TYPE__* out_size);
media_status_t AMediaCodec_queueInputBuffer(AMediaCodec* codec, __SIZE_TYPE__ idx, long offset, __SIZE_TYPE__ size,
                                            __UINT64_TYPE__ time, unsigned flags);
long AMediaCodec_dequeueOutputBuffer(AMediaCodec* codec, AMediaCodecBufferInfo* info, __INT64_TYPE__ timeoutUs);
media_status_t AMediaCodec_releaseOutputBuffer(AMediaCodec* codec, __SIZE_TYPE__ idx, bool render);
AMediaFormat* AMediaCodec_getOutputFormat(AMediaCodec* codec);
AMediaCodec* AMediaCodec_createEncoderByType(const char* mime_type);
unsigned char* AMediaCodec_getOutputBuffer(AMediaCodec* codec, __SIZE_TYPE__ idx, __SIZE_TYPE__* out_size);
media_status_t AMediaCodec_createInputSurface(AMediaCodec* mData, ANativeWindow** surface);
media_status_t AMediaCodec_setParameters(AMediaCodec* mData, const AMediaFormat* params);

AMediaFormat* AMediaFormat_new();
media_status_t AMediaFormat_delete(AMediaFormat* format);
void AMediaFormat_setInt32(AMediaFormat* format, const char* name, int value);
void AMediaFormat_setInt64(AMediaFormat* format, const char* name, __INT64_TYPE__ value);
void AMediaFormat_setFloat(AMediaFormat* format, const char* name, float value);
void AMediaFormat_setString(AMediaFormat* format, const char* name, const char* value);
bool AMediaFormat_getInt32(AMediaFormat* format, const char* name, int* out);
bool AMediaFormat_getInt64(AMediaFormat* format, const char* name, __INT64_TYPE__* out);
bool AMediaFormat_getFloat(AMediaFormat* format, const char* name, float* out);
bool AMediaFormat_getString(AMediaFormat* format, const char* name, const char** out);
bool AMediaFormat_getBuffer(AMediaFormat* format, const char* name, void** data, __SIZE_TYPE__* size);
bool AMediaFormat_getRect(AMediaFormat* format, const char* name, int* left, int* top, int* right, int* bottom);
AMediaFormat* AMediaCodec_getInputFormat(AMediaCodec* codec);

AMediaExtractor* AMediaExtractor_new();
media_status_t AMediaExtractor_delete(AMediaExtractor* extractor);
media_status_t AMediaExtractor_setDataSourceFd(AMediaExtractor* extractor, int fd, __INT64_TYPE__ offset,
                                               __INT64_TYPE__ length);
__SIZE_TYPE__ AMediaExtractor_getTrackCount(AMediaExtractor* extractor);
AMediaFormat* AMediaExtractor_getTrackFormat(AMediaExtractor* extractor, __SIZE_TYPE__ idx);
media_status_t AMediaExtractor_selectTrack(AMediaExtractor* extractor, __SIZE_TYPE__ idx);
long AMediaExtractor_readSampleData(AMediaExtractor* extractor, __UINT8_TYPE__* buffer, __SIZE_TYPE__ capacity);
__INT64_TYPE__ AMediaExtractor_getSampleTime(AMediaExtractor* extractor);
unsigned AMediaExtractor_getSampleFlags(AMediaExtractor* extractor);
bool AMediaExtractor_advance(AMediaExtractor* extractor);

AMediaMuxer* AMediaMuxer_new(int fd, OutputFormat format);
media_status_t AMediaMuxer_delete(AMediaMuxer* muxer);
media_status_t AMediaMuxer_setOrientationHint(AMediaMuxer* muxer, int degrees);
long AMediaMuxer_addTrack(AMediaMuxer* muxer, const AMediaFormat* format);
media_status_t AMediaMuxer_start(AMediaMuxer* muxer);
media_status_t AMediaMuxer_stop(AMediaMuxer* muxer);
media_status_t AMediaMuxer_writeSampleData(AMediaMuxer* muxer, __SIZE_TYPE__ trackIdx, const __UINT8_TYPE__* data,
                                           const AMediaCodecBufferInfo* info);

media_status_t AImageReader_newWithUsage(int width, int height, int format, __UINT64_TYPE__ usage, int maxImages,
                                         AImageReader** reader);
void AImageReader_delete(AImageReader* reader);
media_status_t AImageReader_getWindow(AImageReader* reader, ANativeWindow** window);
media_status_t AImageReader_acquireNextImage(AImageReader* reader, AImage** image);
media_status_t AImageReader_acquireLatestImage(AImageReader* reader, AImage** image);
media_status_t AImageReader_setImageListener(AImageReader* reader, AImageReader_ImageListener* listener);
void AImage_delete(AImage* image);
void AImage_deleteAsync(AImage* image, int releaseFenceFd);
media_status_t AImage_getCropRect(const AImage* image, AImageCropRect* rect);
media_status_t AImage_getHardwareBuffer(const AImage* image, AHardwareBuffer** buffer);
media_status_t AImage_getPlaneData(const AImage* image, int planeIdx, __UINT8_TYPE__** data, int* dataLength);
media_status_t AImage_getPlaneRowStride(const AImage* image, int planeIdx, int* rowStride);

void AHardwareBuffer_describe(const AHardwareBuffer* buffer, AHardwareBuffer_Desc* outDesc);
int AHardwareBuffer_getId(const AHardwareBuffer* buffer, __UINT64_TYPE__* outId);
int AHardwareBuffer_allocate(const AHardwareBuffer_Desc* desc, AHardwareBuffer** outBuffer);
void AHardwareBuffer_release(AHardwareBuffer* buffer);

// <android/native_window.h>, <android/native_window_jni.h>: a codec's input window and the Java Surface of one, and
// the CPU's drawing into a window (the encoder test's pictures).
struct ARect {
    int left;
    int top;
    int right;
    int bottom;
};
struct ANativeWindow_Buffer {
    int width;
    int height;
    int stride;
    int format;
    void* bits;
    unsigned reserved[6];
};
void ANativeWindow_release(ANativeWindow* window);
jobject ANativeWindow_toSurface(JNIEnv* env, ANativeWindow* window);
int ANativeWindow_setBuffersGeometry(ANativeWindow* window, int width, int height, int format);
int ANativeWindow_lock(ANativeWindow* window, ANativeWindow_Buffer* outBuffer, ARect* inOutDirtyBounds);
int ANativeWindow_unlockAndPost(ANativeWindow* window);

// <android/surface_control.h>: the window buffers the OpenGL ES surface presents itself (src/gpu/gles/surface.cpp), on
// a surface control under the activity's window. ASurfaceTransactionTransparency is the NDK's enum (an int8_t).
typedef struct ASurfaceControl ASurfaceControl;
typedef struct ASurfaceTransaction ASurfaceTransaction;
typedef struct ASurfaceTransactionStats ASurfaceTransactionStats;
typedef __INT8_TYPE__ ASurfaceTransactionTransparency;
typedef void (*ASurfaceTransaction_OnComplete)(void* context, ASurfaceTransactionStats* stats);
ASurfaceControl* ASurfaceControl_createFromWindow(ANativeWindow* parent, const char* debug_name);
void ASurfaceControl_acquire(ASurfaceControl* surface_control);
void ASurfaceControl_release(ASurfaceControl* surface_control);
ASurfaceTransaction* ASurfaceTransaction_create();
void ASurfaceTransaction_delete(ASurfaceTransaction* transaction);
void ASurfaceTransaction_apply(ASurfaceTransaction* transaction);
int ASurfaceTransactionStats_getPreviousReleaseFenceFd(ASurfaceTransactionStats* surface_transaction_stats,
                                                       ASurfaceControl* surface_control);
void ASurfaceTransaction_setOnComplete(ASurfaceTransaction* transaction, void* context,
                                       ASurfaceTransaction_OnComplete func);
// API 31: called when SurfaceFlinger latches the transaction (the stats carry no release fences yet).
void ASurfaceTransaction_setOnCommit(ASurfaceTransaction* transaction, void* context,
                                     ASurfaceTransaction_OnComplete func);
void ASurfaceTransaction_reparent(ASurfaceTransaction* transaction, ASurfaceControl* surface_control,
                                  ASurfaceControl* new_parent);
void ASurfaceTransaction_setBuffer(ASurfaceTransaction* transaction, ASurfaceControl* surface_control,
                                   AHardwareBuffer* buffer, int acquire_fence_fd);
void ASurfaceTransaction_setPosition(ASurfaceTransaction* transaction, ASurfaceControl* surface_control, int x, int y);
void ASurfaceTransaction_setBufferTransparency(ASurfaceTransaction* t, ASurfaceControl* c, ASurfaceTransactionTransparency v);
void ASurfaceTransaction_setDamageRegion(ASurfaceTransaction* t, ASurfaceControl* c, const ARect* rects, unsigned count);
}

namespace maicord {

inline constexpr int kMediaOk = 0;
inline constexpr long kMediaCodecTryAgainLater = -1;
inline constexpr long kMediaCodecFormatChanged = -2;
inline constexpr long kMediaCodecBuffersChanged = -3;
inline constexpr unsigned kMediaCodecEndOfStream = 4;
inline constexpr unsigned kMediaCodecKeyFrame = 1;
inline constexpr unsigned kMediaCodecConfig = 2;
inline constexpr unsigned kMediaCodecConfigureEncode = 1;
inline constexpr int kImageFormatPrivate = 0x22;
inline constexpr __UINT64_TYPE__ kHardwareBufferGpuSampled = 1ull << 8;
inline constexpr int kImageFormatYuv420 = 0x23;
inline constexpr __UINT64_TYPE__ kHardwareBufferCpuReadOften = 3;
inline constexpr unsigned kHardwareBufferFormatRgba8 = 1;
inline constexpr __UINT64_TYPE__ kHardwareBufferGpuColorOutput = 1ull << 9;
inline constexpr __UINT64_TYPE__ kHardwareBufferComposerOverlay = 1ull << 11;
inline constexpr ASurfaceTransactionTransparency kSurfaceTransparencyOpaque = 2;
inline constexpr int kWindowFormatRgba8888 = 1;
inline constexpr int kWindowFormatRgb565 = 4;
inline constexpr int kMuxerOutputMpeg4 = 0;

} // namespace maicord
