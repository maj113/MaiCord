#pragma once

// The NDK's image decoder and bitmap functions (libjnigraphics.so: <android/imagedecoder.h>, <android/bitmap.h>), as the
// NDK declares them: what an uploaded photo's conversion uses (src/platform/desktop/android/upload_image.cpp, neither
// needs Java) and the media sheet's reads of a thumbnail Bitmap's pixels (src/app/android/media_sheet.cpp).
// Every import is in src/core/android/imports.txt; tools/check_android_abi.py compares these declarations
// with the NDK's: exactly, but by calling convention where one names AndroidBitmapInfo, which it compares field by
// field; the constants by value.

#include "maicord/sys/android/jni.hpp"

extern "C" {

typedef struct AImageDecoder AImageDecoder;
typedef struct AImageDecoderHeaderInfo AImageDecoderHeaderInfo;

struct AndroidBitmapInfo {
    unsigned width;
    unsigned height;
    unsigned stride;
    int format;
    unsigned flags;
};
typedef bool (*AndroidBitmap_CompressWriteFunc)(void* userContext, const void* data, __SIZE_TYPE__ size);

int AImageDecoder_createFromFd(int fd, AImageDecoder** outDecoder);
void AImageDecoder_delete(AImageDecoder* decoder);
const AImageDecoderHeaderInfo* AImageDecoder_getHeaderInfo(const AImageDecoder* decoder);
int AImageDecoderHeaderInfo_getWidth(const AImageDecoderHeaderInfo* info);
int AImageDecoderHeaderInfo_getHeight(const AImageDecoderHeaderInfo* info);
int AImageDecoderHeaderInfo_getDataSpace(const AImageDecoderHeaderInfo* info);
int AImageDecoder_computeSampledSize(const AImageDecoder* decoder, int sampleSize, int* width, int* height);
int AImageDecoder_setTargetSize(AImageDecoder* decoder, int width, int height);
int AImageDecoder_setDataSpace(AImageDecoder* decoder, int dataspace);
__SIZE_TYPE__ AImageDecoder_getMinimumStride(AImageDecoder* decoder);
int AImageDecoder_decodeImage(AImageDecoder* decoder, void* pixels, __SIZE_TYPE__ stride, __SIZE_TYPE__ size);
int AndroidBitmap_compress(const AndroidBitmapInfo* info, int dataspace, const void* pixels, int format, int quality,
                           void* userContext, AndroidBitmap_CompressWriteFunc fn);
int AndroidBitmap_getInfo(JNIEnv* env, jobject jbitmap, AndroidBitmapInfo* info);
int AndroidBitmap_lockPixels(JNIEnv* env, jobject jbitmap, void** addrPtr);
int AndroidBitmap_unlockPixels(JNIEnv* env, jobject jbitmap);

} // extern "C"

namespace maicord {

inline constexpr int kImageDecoderSuccess = 0;
inline constexpr int kBitmapFormatRgba8888 = 1;
inline constexpr unsigned kBitmapFlagsAlphaPremultiplied = 0;
inline constexpr int kBitmapCompressJpeg = 0;
inline constexpr int kBitmapResultSuccess = 0;
inline constexpr int kDataSpaceUnknown = 0;
inline constexpr int kDataSpaceSrgb = 142671872;

} // namespace maicord
