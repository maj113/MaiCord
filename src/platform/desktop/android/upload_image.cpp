// upload_image.hpp: Discord mobile's conversion of an uploaded photo, with the NDK's image decoder and JPEG encoder.
#include "upload_image.hpp"

#include "maicord/core/android/jni_scope.hpp"
#include "maicord/core/heap.hpp"
#include "maicord/sys/android/graphics.hpp"
#include "maicord/sys/linux/calls.hpp"

#include "upload_image_plan.hpp"

namespace maicord {
namespace {

// What the orientation is read from: the start of the file, which holds a JPEG's Exif, a HEIF's properties and a
// DNG's first directory.
constexpr u32 kHeadBytes = 64 * 1024;
// NetworkCapabilities' transports.
constexpr jint kTransportCellular = 0;
constexpr jint kTransportWifi = 1;
constexpr jint kTransportBluetooth = 2;

struct Output {
    int fd;
    u64 bytes;
};

bool write_output(void* context, const void* data, __SIZE_TYPE__ size) noexcept {
    auto* output = static_cast<Output*>(context);
    const u8* bytes = static_cast<const u8*>(data);
    while (size) {
        const long written = sys_write(output->fd, bytes, size);
        if (written == -kErrorInterrupted) continue;
        if (syscall_failed(written) || !written) return false;
        bytes += written;
        size -= static_cast<usize>(written);
        output->bytes += static_cast<u64>(written);
    }
    return true;
}

// Whether the file at `fd` shows its picture a quarter turn from how it is stored.
bool quarter_turned(int fd, UploadImageFormat format) noexcept {
    u8* head = static_cast<u8*>(heap_allocate(kHeadBytes));
    if (!head) return false;
    const long read = sys_pread(fd, head, kHeadBytes, 0);
    const bool turned = !syscall_failed(read) && upload_image_quarter_turned(format, {head, static_cast<u32>(read)});
    heap_free(head);
    return turned;
}

// The picture of `decoder` (the file at `fd`) as a JPEG in `output`.
bool encode(AImageDecoder* decoder, int fd, UploadImageFormat format, UploadImagePlan plan, Output* output) noexcept {
    const AImageDecoderHeaderInfo* header = AImageDecoder_getHeaderInfo(decoder);
    const int width = AImageDecoderHeaderInfo_getWidth(header), height = AImageDecoderHeaderInfo_getHeight(header);
    if (width <= 0 || height <= 0) return false;
    int target_width = width, target_height = height;
    if (plan.sample) {
        const bool turned = quarter_turned(fd, format);
        const u32 sample = upload_image_sample(static_cast<u32>(turned ? height : width),
                                               static_cast<u32>(turned ? width : height));
        if (sample > 1 &&
            (AImageDecoder_computeSampledSize(decoder, static_cast<int>(sample), &target_width, &target_height) !=
                 kImageDecoderSuccess ||
             AImageDecoder_setTargetSize(decoder, target_width, target_height) != kImageDecoderSuccess))
            return false;
    }
    // The picture's own colour space, or sRGB where its profile names none the encoder knows.
    int dataspace = AImageDecoderHeaderInfo_getDataSpace(header);
    if (dataspace == kDataSpaceUnknown) {
        dataspace = kDataSpaceSrgb;
        if (AImageDecoder_setDataSpace(decoder, dataspace) != kImageDecoderSuccess) return false;
    }
    const usize stride = AImageDecoder_getMinimumStride(decoder);
    const usize size = stride * static_cast<usize>(target_height);
    void* pixels = heap_allocate(size);
    if (!pixels) return false;
    const AndroidBitmapInfo info{static_cast<unsigned>(target_width), static_cast<unsigned>(target_height),
                                 static_cast<unsigned>(stride), kBitmapFormatRgba8888, kBitmapFlagsAlphaPremultiplied};
    const bool encoded = AImageDecoder_decodeImage(decoder, pixels, stride, size) == kImageDecoderSuccess &&
                         AndroidBitmap_compress(&info, dataspace, pixels, kBitmapCompressJpeg,
                                                upload_image_quality(plan, static_cast<u32>(width),
                                                                     static_cast<u32>(height)),
                                                output, write_output) == kBitmapResultSuccess;
    heap_free(pixels);
    return encoded && output->bytes;
}

} // namespace

void android_upload_image_convert(AndroidContent* item, bool low) noexcept {
    const UploadImageFormat format = upload_image_format({item->name, item->name_units});
    const UploadImagePlan plan = upload_image_plan(format, low);
    wchar_t name[kAndroidContentNameUnits];
    const u32 name_units = plan.convert ? upload_image_name({item->name, item->name_units}, name) : 0;
    if (!name_units || item->fd < 0) return;
    AImageDecoder* decoder = nullptr;
    if (AImageDecoder_createFromFd(item->fd, &decoder) != kImageDecoderSuccess) return;
    const long memory = sys_memfd_create("maicord-upload", kMemfdCloseOnExec);
    Output output{static_cast<int>(memory), 0};
    const bool encoded = !syscall_failed(memory) && encode(decoder, item->fd, format, plan, &output);
    AImageDecoder_delete(decoder);
    // Discord keeps a JPEG that does not get smaller; any other photo goes converted.
    if (!encoded || (plan.keep_smaller && item->bytes <= output.bytes)) {
        if (!syscall_failed(memory)) sys_close(output.fd);
        return;
    }
    sys_close(item->fd);
    item->fd = output.fd;
    item->bytes = output.bytes;
    for (u32 i = 0; i < name_units; ++i) item->name[i] = name[i];
    item->name_units = name_units;
}

bool android_network_cellular() noexcept {
    JniScope jni;
    jobject manager = jni_system_service(jni, "connectivity");
    constexpr char kManager[] = "android/net/ConnectivityManager";
    jobject network = jni.call<jobject>(manager, kManager, "getActiveNetwork", "()Landroid/net/Network;");
    jobject capabilities = jni.call<jobject>(manager, kManager, "getNetworkCapabilities",
                                             "(Landroid/net/Network;)Landroid/net/NetworkCapabilities;", network);
    auto has = [&](jint transport) noexcept {
        return jni.call<jboolean>(capabilities, "android/net/NetworkCapabilities", "hasTransport", "(I)Z", transport) !=
               0;
    };
    return capabilities && !has(kTransportBluetooth) && !has(kTransportWifi) && has(kTransportCellular) && jni.ok();
}

} // namespace maicord
