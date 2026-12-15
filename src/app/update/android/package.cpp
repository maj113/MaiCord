// maicord/app/update/package.hpp on Android: the package is the signed APK as one zstd frame,
// MaiCord-<X.Y.Z>[-dev.<N>]-android-arm64.apk.zst (the transfer is compressed; the APK keeps its library stored). The
// frame is read whole while its SHA-256 is taken and decoded in one pass into pages of the content size its header
// declares, so what is verified is exactly what is unpacked; the APK is written to the stage, read back and hashed
// again, and the package installer reads it through the descriptor held (install.cpp). Only the shared file, hash and
// zstd layers are used, so every host tests it (tests/app/update/apk.cpp).
#include "maicord/app/update/package.hpp"
#include "maicord/core/byte_order.hpp"
#include "maicord/core/decimal.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/virtual_memory.hpp"
#include "maicord/media/compression/zstd.hpp"
#include "maicord/os/file.hpp"
#include "maicord/platform/crypto/hash_stream.hpp"

namespace maicord {
namespace {

// The largest APK a frame may declare, the cap of the package itself (kUpdateDefaultArtifactCap).
constexpr u64 kApkMaximumBytes = 64ull << 20;
constexpr u32 kFrameMagic = 0xfd2fb528u;

#include "../linux/package_shared.inc"

UpdatePackageResult refused(UpdatePackageError error, DWORD native = 0) noexcept {
    Failure failure{};
    failure.fail(error, native);
    return failure.result;
}

// The content size a zstd frame's header declares (RFC 8878 3.1.1.1); 0 when the input does not start with a frame
// that declares one.
u64 frame_content_size(const u8* frame, u64 bytes) noexcept {
    if (bytes < 6 || byte_load_le32(frame) != kFrameMagic) return 0;
    const u32 descriptor = frame[4], flag = descriptor >> 6, single = (descriptor >> 5) & 1, dictionary = descriptor & 3;
    const u32 size_bytes = flag ? 1u << flag : single;
    const u32 at = 5 + (single ? 0 : 1) + (dictionary == 3 ? 4 : dictionary);
    if (!size_bytes || bytes < at + size_bytes) return 0;
    u64 size = 0;
    for (u32 i = 0; i < size_bytes; ++i) size |= static_cast<u64>(frame[at + i]) << (8 * i);
    return size_bytes == 2 ? size + 256 : size;
}

// A signed APK as apksigner writes it: a zip that starts with a local file header and ends with its central directory
// and the end record (no comment), the central directory right after the APK signing block (its magic closes it).
bool signed_apk(const u8* apk, u64 bytes) noexcept {
    constexpr u32 kEndBytes = 22, kMagicBytes = 16;
    if (bytes < 4 + kMagicBytes + kEndBytes || byte_load_le32(apk) != 0x04034b50) return false;
    const u8* end = apk + bytes - kEndBytes;
    const u64 central = byte_load_le32(end + 16), central_bytes = byte_load_le32(end + 12);
    return byte_load_le32(end) == 0x06054b50 && !byte_load_le16(end + 20) && central >= 4 + kMagicBytes &&
           central + central_bytes == bytes - kEndBytes && bytes_equal(apk + central - kMagicBytes, "APK Sig Block 42", kMagicBytes);
}

bool write_all(HANDLE file, const u8* data, u64 bytes) noexcept {
    for (u64 done = 0; done < bytes; ) {
        const u32 chunk = static_cast<u32>(minimum<u64>(bytes - done, kIoChunkBytes));
        u32 wrote = 0;
        if (!file_write(file, data + done, chunk, &wrote) || wrote != chunk) return false;
        done += wrote;
    }
    return true;
}

// The stage while it is made: the file is deleted through its handle on any failure.
struct Stage {
    HANDLE file = nullptr;
    Failure status;
    UpdatePackageResult abandon(UpdatePackageError error, DWORD native = 0) noexcept {
        status.fail(error, native);
        if (file && !file_mark_delete_on_close(file)) status.result.cleanup_error = thread_last_error();
        if (file && !file_close(file) && !status.result.cleanup_error) status.result.cleanup_error = thread_last_error();
        file = nullptr;
        return status.result;
    }
};

}

u32 update_artifact_name(u64 version, Slice<char> output) noexcept {
    const u64 sequence = version % 1000, base = version / 1000;
    if (!sequence || base / 1000000 >= 1000) return 0;
    char name[kUpdateArtifactNameCapacity];
    u32 used = 0;
    const auto add = [&](Utf8View text) noexcept { copy_bytes(name + used, text.data, text.bytes); used += text.bytes; };
    const auto number = [&](u64 value) noexcept { used += decimal_write(name + used, value); };
    add(utf8_literal("MaiCord-"));
    number(base / 1000000); add(utf8_literal(".")); number(base / 1000 % 1000); add(utf8_literal(".")); number(base % 1000);
    if (sequence != 999) { add(utf8_literal("-dev.")); number(sequence); }
    add(utf8_literal("-android-arm64.apk.zst"));
    if (!output.data || used > output.count) return 0;
    copy_bytes(output.data, name, used);
    return used;
}

UpdatePackageResult update_package_extract(const UpdateArtifact& source, ConstSlice<wchar_t> destination, UpdatePackage* output) noexcept {
    if (!destination.data || !destination.count || destination.count > kUpdateArtifactMaximumPathCharacters)
        return refused(UpdatePackageError::invalid_input);
    if (source.bytes < 6 || source.bytes > kApkMaximumBytes) return refused(UpdatePackageError::size);
    Failure failure{};

    Pages packed, storage;
    u8 digest[32]{};
    if (!regular_file(source.file, source.bytes, &failure)) return failure.result;
    if (!packed.allocate(source.bytes)) return refused(UpdatePackageError::read, ERROR_NOT_ENOUGH_MEMORY);
    if (!read_hashed(source.file, source.bytes, packed.data, digest, &failure)) return failure.result;
    if (!bytes_equal(digest, source.sha256, 32)) return refused(UpdatePackageError::digest);

    // 2. The APK, decoded in one pass into the size the frame declares; one frame and nothing after it.
    const u64 apk_bytes = frame_content_size(packed.data, source.bytes);
    if (!apk_bytes || apk_bytes > kApkMaximumBytes || !storage.allocate(apk_bytes + kZstdMessageSlackBytes))
        return refused(UpdatePackageError::archive);
    ZstdStreamDecoder decoder;
    ConstSlice<u8> apk{};
    const u32 room = static_cast<u32>(storage.bytes);
    const bool decoded = zstd_stream_initialize(&decoder, {storage.data, room}, room, nullptr, nullptr) &&
                         zstd_stream_decompress(&decoder, {packed.data, static_cast<u32>(source.bytes)},
                                                static_cast<u32>(apk_bytes), &apk).ok() &&
                         !decoder.in_frame && apk.count == apk_bytes;
    if (!decoded || !signed_apk(apk.data, apk_bytes)) return refused(UpdatePackageError::archive);
    packed.release();
    UpdatePackage candidate{};
    {
        HashStream hash = nullptr;
        i32 native = hash_stream_begin(&hash, HashAlgorithm::sha256);
        if (native >= 0 && (native = hash_stream_update(hash, apk.data, static_cast<u32>(apk_bytes))) >= 0)
            native = hash_stream_finish(hash, candidate.sha256, 32);
        if (hash) hash_stream_destroy(hash);
        if (native < 0) return refused(UpdatePackageError::hash);
    }

    wchar_t path[kUpdateArtifactMaximumPathCharacters + 1];
    copy_bytes(path, destination.data, destination.count * sizeof(wchar_t));
    path[destination.count] = 0;
    Stage stage{};
    const HANDLE writer = file_open(path, {FileAccess::read_write, FileCreate::create_new, kFileShareRead, kFileNoFollow | kFileDeletable});
    if (writer == INVALID_HANDLE_VALUE) return refused(UpdatePackageError::create, thread_last_error());
    stage.file = writer;
    if (!regular_file(writer, 0, &stage.status)) return stage.abandon(stage.status.result.error, stage.status.result.native_error);
    if (!write_all(writer, apk.data, apk_bytes)) return stage.abandon(UpdatePackageError::write, thread_last_error());
    if (!file_flush(writer)) return stage.abandon(UpdatePackageError::flush, thread_last_error());
    HANDLE sealed = nullptr;
    if (!file_duplicate_sealed(writer, &sealed)) return stage.abandon(UpdatePackageError::seal, thread_last_error());
    stage.file = sealed;
    if (!file_close(writer)) return stage.abandon(UpdatePackageError::seal, thread_last_error());
    Failure read{};
    if (!regular_file(sealed, apk_bytes, &read) || !read_hashed(sealed, apk_bytes, nullptr, digest, &read))
        return stage.abandon(read.result.error, read.result.native_error);
    if (!bytes_equal(digest, candidate.sha256, 32)) return stage.abandon(UpdatePackageError::digest);
    candidate.file = sealed;
    candidate.version = source.version;
    candidate.bytes = apk_bytes;
    *output = candidate;
    return {};
}

UpdatePackageResult update_package_release(UpdatePackage* package, bool discard) noexcept {
    if (package->file == INVALID_HANDLE_VALUE) return refused(UpdatePackageError::invalid_input);
    if (package->file && ((discard && !file_mark_delete_on_close(package->file)) || !file_close(package->file)))
        return refused(UpdatePackageError::release, thread_last_error());
    SecureZeroMemory(package, sizeof(*package));
    return {};
}

}
