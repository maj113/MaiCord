#pragma once

// Discord mobile's conversion of a photo it uploads (Android 358200: UploadUtils' _processImageOrFileUpload,
// MediaManagerModule.resolveToMediaFilePath, its media resolver and the Compressor library it bundles), as far as it
// is pure; upload_image.cpp converts. A JPEG, HEIC, HEIF or DNG photo is encoded again as a JPEG, at a quality by its
// pixel count (upload_image_quality); a JPEG that does not get smaller goes as it was. With Data Saving Mode on a
// cellular network the quality is 30, a PNG is converted too, and the stored picture is first sampled down by a power
// of 2 (upload_image_sample); the sampled PNG goes through the Compressor's format step, which encodes it as a JPEG of
// quality 100. A WebP, a GIF and every other file go as they are. The host tests run this
// (tests/app/android_intents.cpp).

#include "maicord/core/byte_order.hpp"
#include "maicord/core/slice.hpp"

#include "content_name.hpp"

namespace maicord {

enum class UploadImageFormat : u8 { other, jpeg, png, heif, dng };

struct UploadImagePlan {
    bool convert;
    // Sampled down first (upload_image_sample).
    bool sample;
    // The original goes when the conversion is not smaller.
    bool keep_smaller;
    // The JPEG quality, or 0 for the quality of the pixel count (upload_image_quality).
    u8 quality;
};

// By the extension of the name, in any case.
inline UploadImageFormat upload_image_format(ConstSlice<wchar_t> name) noexcept {
    u32 dot = name.count;
    while (dot && name.data[dot - 1] != L'.') --dot;
    if (!dot) return UploadImageFormat::other;
    auto is = [&](const char* extension) noexcept {
        u32 i = 0;
        for (; extension[i]; ++i) {
            if (dot + i >= name.count) return false;
            wchar_t c = name.data[dot + i];
            if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c + (L'a' - L'A'));
            if (c != static_cast<wchar_t>(extension[i])) return false;
        }
        return dot + i == name.count;
    };
    if (is("jpg") || is("jpeg")) return UploadImageFormat::jpeg;
    if (is("heic") || is("heif")) return UploadImageFormat::heif;
    if (is("dng")) return UploadImageFormat::dng;
    return is("png") ? UploadImageFormat::png : UploadImageFormat::other;
}

// `low`: Data Saving Mode is on and the network is cellular.
inline UploadImagePlan upload_image_plan(UploadImageFormat format, bool low) noexcept {
    switch (format) {
    case UploadImageFormat::jpeg:
    case UploadImageFormat::heif:
    case UploadImageFormat::dng:
        return {true, low, format == UploadImageFormat::jpeg && !low, static_cast<u8>(low ? 30 : 0)};
    case UploadImageFormat::png: return {low, low, false, static_cast<u8>(low ? 100 : 0)};
    default: return {};
    }
}

// The plan's quality, or Discord's adaptive one: by the pixel count against 1280x720, 1920x1080, 2560x1440 and
// 3840x2160.
inline u8 upload_image_quality(UploadImagePlan plan, u32 width, u32 height) noexcept {
    if (plan.quality) return plan.quality;
    const u64 pixels = static_cast<u64>(width) * height;
    return pixels <= 921'600 ? 80 : pixels <= 2'073'600 ? 70 : pixels <= 3'686'400 ? 60 : pixels <= 8'294'400 ? 50 : 40;
}

// Discord's sample of the stored picture: Android's calculateInSampleSize with a requested width of 612 and height of
// 816, which keeps both sides at or above them.
inline u32 upload_image_sample(u32 width, u32 height) noexcept {
    u32 sample = 1;
    if (height > 816 || width > 612) {
        const u32 half_height = height / 2, half_width = width / 2;
        while (half_height / sample >= 816 && half_width / sample >= 612) sample *= 2;
    }
    return sample;
}

// Whether the TIFF structure at `tiff` (the size of the rest of the head) orients its first directory's picture with
// its sides swapped: Orientation (274) of 5 to 8.
inline bool upload_image_tiff_quarter_turned(const u8* tiff, u32 bytes) noexcept {
    if (bytes < 8) return false;
    const bool little = tiff[0] == 'I' && tiff[1] == 'I';
    if (!little && !(tiff[0] == 'M' && tiff[1] == 'M')) return false;
    auto load16 = [&](u32 at) noexcept { return little ? byte_load_le16(tiff + at) : byte_load_be16(tiff + at); };
    const u32 directory = little ? byte_load_le32(tiff + 4) : byte_load_be32(tiff + 4);
    if (directory > bytes - 2) return false;
    const u32 entries = load16(directory);
    for (u32 i = 0; i < entries && directory + 2 + (i + 1) * 12 <= bytes; ++i) {
        const u32 entry = directory + 2 + i * 12;
        if (load16(entry) == 274) return load16(entry + 8) >= 5 && load16(entry + 8) <= 8;
    }
    return false;
}

// Whether the picture is shown a quarter turn from how it is stored, from the start of its file: the Exif orientation
// of a JPEG, the HEIF rotation property (irot) or the orientation of a DNG's first directory. Discord samples the
// stored size, while the decoder reports the shown one.
inline bool upload_image_quarter_turned(UploadImageFormat format, ConstSlice<u8> head) noexcept {
    const u8* bytes = head.data;
    switch (format) {
    case UploadImageFormat::jpeg:
        // The segments after SOI, up to the first scan or the end of the head; Exif is an APP1 of "Exif\0\0".
        for (u32 at = 2; head.count >= 4 && at + 4 <= head.count && bytes[at] == 0xFF;) {
            const u8 marker = bytes[at + 1];
            const u32 length = byte_load_be16(bytes + at + 2);
            if (marker == 0xDA || length < 2) return false;
            if (marker == 0xE1 && length >= 8 && at + 10 <= head.count && bytes[at + 4] == 'E' && bytes[at + 5] == 'x' &&
                bytes[at + 6] == 'i' && bytes[at + 7] == 'f' && !bytes[at + 8] && !bytes[at + 9]) {
                const u32 end = at + 2 + length < head.count ? at + 2 + length : head.count;
                return upload_image_tiff_quarter_turned(bytes + at + 10, end - (at + 10));
            }
            at += 2 + length;
        }
        return false;
    case UploadImageFormat::heif:
        // A 9-byte box: its size, "irot", and the angle in quarter turns in the low 2 bits.
        for (u32 i = 0; i + 9 <= head.count; ++i)
            if (byte_load_be32(bytes + i) == 9 && bytes[i + 4] == 'i' && bytes[i + 5] == 'r' && bytes[i + 6] == 'o' &&
                bytes[i + 7] == 't')
                return (bytes[i + 8] & 1) != 0;
        return false;
    case UploadImageFormat::dng: return upload_image_tiff_quarter_turned(bytes, head.count);
    default: return false;
    }
}

// The converted file's name, as Discord names it: the name up to its last dot, then ".jpg". Its length, 0 if it does
// not fit.
inline u32 upload_image_name(ConstSlice<wchar_t> name, wchar_t (&output)[kAndroidContentNameUnits]) noexcept {
    return android_content_renamed(name, L".jpg", output);
}

} // namespace maicord
