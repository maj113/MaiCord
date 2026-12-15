#include "maicord/app/media/local_preview_thumbnail.hpp"
#include "maicord/core/byte_order.hpp"
#include "maicord/core/hash.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/media/compression/deflate.hpp"
#include "maicord/media/image/png_stream.hpp"
#include "maicord/media/image/jpeg.hpp"
#include "maicord/media/image/webp_thumbnail.hpp"
#include "maicord/core/crc32.hpp"
#include "../../../src/media/image/png_common.hpp"
#include "../../support/media_fixture.hpp"
#include "../../support/psnr.hpp"
#include "../../fixtures/webp_fixture.hpp"
#include "../../fixtures/jpeg_cmyk_fixture.hpp"
#include "../../fixtures/jpeg_reference_fixture.hpp"
#include "../../fixtures/jpeg_thumbnail_fixture.hpp"

// Thumbnails of received and attached images: windowed inflate with its Adler-32 check, large PNGs stream through
// two scanlines and refuse corrupt chunks, lossy WebP within 48 dB of libwebp, and JPEG thumbnails exact.
namespace maicord {
namespace {
using Check = void (*)(bool, const char*) noexcept;

struct Bits {
    u8* out;
    u32 capacity, count, bits;
    u64 accumulator;
    void put(u32 value, u32 length) noexcept {
        accumulator |= static_cast<u64>(value) << bits;
        bits += length;
        while (bits >= 8 && count < capacity) {
            out[count++] = static_cast<u8>(accumulator);
            accumulator >>= 8;
            bits -= 8;
        }
    }
    void huffman(u32 code, u32 length) noexcept {
        u32 reversed = 0;
        for (u32 i = 0; i < length; ++i) reversed |= ((code >> i) & 1u) << (length - 1u - i);
        put(reversed, length);
    }
    void symbol(u32 value) noexcept {
        if (value <= 143) huffman(0x30 + value, 8);
        else if (value <= 255) huffman(0x190 + value - 144, 9);
        else if (value <= 279) huffman(value - 256, 7);
        else huffman(0xC0 + value - 280, 8);
    }
    void flush() noexcept {
        if (bits) put(0, 8 - bits);
    }
};
constexpr u16 kLengthBase[29]{3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115,
                              131, 163, 195, 227, 258};
constexpr u8 kLengthExtra[29]{0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
constexpr u16 kDistanceBase[30]{1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769,
                                1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
constexpr u8 kDistanceExtra[30]{0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12,
                                13, 13};
u32 build_matches_stream(u8* expected, u32 total, u8* zlib, u32 capacity) noexcept {
    Bits w{zlib + 2, capacity - 6, 0, 0, 0};
    zlib[0] = 0x78;
    zlib[1] = 0x01;
    w.put(1, 1); // final
    w.put(1, 2); // fixed Huffman
    u32 seed = 12345, pos = 0;
    const auto random = [&]() noexcept { return (seed = seed * 1103515245u + 12345u) >> 16; };
    while (pos < 40000) {
        expected[pos] = static_cast<u8>(random());
        w.symbol(expected[pos++]);
    }
    constexpr u32 distances[]{1, 3, 300, 4096, 32768, 20000, 31999};
    constexpr u32 lengths[]{3, 17, 258, 130, 258, 66};
    for (u32 n = 0; pos + 300 < total; ++n) {
        const u32 distance = distances[n % 7], length = lengths[n % 6];
        for (u32 i = 0; i < length; ++i, ++pos) expected[pos] = expected[pos - distance];
        u32 code = 0;
        while (code + 1 < 29 && kLengthBase[code + 1] <= length) ++code;
        w.symbol(257 + code);
        w.put(length - kLengthBase[code], kLengthExtra[code]);
        u32 dcode = 0;
        while (dcode + 1 < 30 && kDistanceBase[dcode + 1] <= distance) ++dcode;
        w.huffman(dcode, 5);
        w.put(distance - kDistanceBase[dcode], kDistanceExtra[dcode]);
        if (n % 5 == 0)
            for (u32 i = 0; i < 5; ++i) {
                expected[pos] = static_cast<u8>(random());
                w.symbol(expected[pos++]);
            }
    }
    w.symbol(256);
    w.flush();
    const u32 checksum = png_fixture_adler32({expected, pos});
    byte_store_be32(zlib + 2 + w.count, checksum);
    return 2 + w.count + 4;
}
struct Collect {
    u8* data;
    u32 count, capacity, calls;
    bool refuse;
};
bool collect(void* context, ConstSlice<u8> bytes) noexcept {
    auto& c = *static_cast<Collect*>(context);
    ++c.calls;
    if (c.refuse || bytes.count > c.capacity - c.count) return false;
    copy_bytes(c.data + c.count, bytes.data, bytes.count);
    c.count += bytes.count;
    return true;
}

void test_windowed_inflate(Check check) noexcept {
    static u8 expected[400u * 1024u], zlib[400u * 1024u], direct[400u * 1024u], streamed[400u * 1024u];
    static u8 window[kZlibWindowedMinimumBytes];
    const u32 zlib_bytes = build_matches_stream(expected, 380u * 1024u, zlib, sizeof(zlib));
    u32 total = 0;
    DeflateWorkspace workspace{};
    const DeflateInputSpan span{zlib, zlib_bytes};
    const auto reference = zlib_inflate({&span, 1}, {direct, sizeof(direct)}, ~0u, &workspace);
    total = reference.output_bytes;
    Collect sink{streamed, 0, sizeof(streamed), 0, false};
    const auto windowed = zlib_inflate_windowed({&span, 1}, {window, sizeof(window)}, ~0u, collect, &sink, &workspace);
    bool same = reference.ok() && windowed.ok() && total > 2 * sizeof(window) && sink.count == total &&
                windowed.output_bytes == total && sink.calls > 2;
    for (u32 i = 0; same && i < total; ++i) same = streamed[i] == direct[i] && direct[i] == expected[i];
    check(same, "windowed inflate streams 380 KiB with 32 KiB back-references through a 128 KiB window");
    zlib[zlib_bytes - 1] ^= 1u;
    sink = {streamed, 0, sizeof(streamed), 0, false};
    const auto corrupt = zlib_inflate_windowed({&span, 1}, {window, sizeof(window)}, ~0u, collect, &sink, &workspace);
    zlib[zlib_bytes - 1] ^= 1u;
    sink = {streamed, 0, sizeof(streamed), 0, true};
    const auto refused = zlib_inflate_windowed({&span, 1}, {window, sizeof(window)}, ~0u, collect, &sink, &workspace);
    const auto small = zlib_inflate_windowed({&span, 1}, {window, sizeof(window) / 2}, ~0u, collect, &sink, &workspace);
    check(corrupt.error == ZlibInflateError::checksum && refused.error == ZlibInflateError::stream_failed &&
              small.error == ZlibInflateError::invalid_input,
          "windowed inflate verifies Adler-32, honours a refusing sink and requires the full window");
}

struct ThumbRows {
    const PngImage* image;
    LocalThumbnailSink* sink;
    u8* rgba;
};
bool thumb_row(void* context, u32, const u8* row) noexcept {
    auto& r = *static_cast<ThumbRows*>(context);
    return local_thumbnail_png_row(*r.image, row, r.rgba) && local_thumbnail_push_row(r.sink, r.rgba);
}
u32 rgba_at(const u8* rgba, u32 width, u32 x, u32 y) noexcept {
    const u8* p = rgba + (static_cast<usize>(y) * width + x) * 4u;
    return static_cast<u32>(p[0]) | static_cast<u32>(p[1]) << 8 | static_cast<u32>(p[2]) << 16 |
           static_cast<u32>(p[3]) << 24;
}
// Rewrites the IDAT data into pieces of at most piece bytes.
u32 rechunk_idat(const u8* png, u32 bytes, u32 piece, u8* out, u32 capacity) noexcept {
    u32 used = 8, cursor = 8;
    copy_bytes(out, png, 8);
    static u8 idat[128u * 1024u];
    u32 idat_bytes = 0;
    bool written = false;
    while (cursor + 12 <= bytes) {
        const u32 length = byte_load_be32(png + cursor);
        const u8* type = png + cursor + 4;
        const bool is_idat = type[0] == 'I' && type[1] == 'D' && type[2] == 'A' && type[3] == 'T';
        if (is_idat) {
            copy_bytes(idat + idat_bytes, type + 4, length);
            idat_bytes += length;
        } else {
            if (idat_bytes && !written) {
                for (u32 at = 0; at < idat_bytes; at += piece) {
                    const u32 n = minimum(piece, idat_bytes - at);
                    if (used + 12 + n > capacity) return 0;
                    byte_store_be32(out + used, n);
                    copy_bytes(out + used + 4, "IDAT", 4);
                    copy_bytes(out + used + 8, idat + at, n);
                    byte_store_be32(out + used + 8 + n, crc32_extend(0, out + used + 4, n + 4));
                    used += 12 + n;
                }
                written = true;
            }
            if (used + 12 + length > capacity) return 0;
            copy_bytes(out + used, png + cursor, 12 + length);
            used += 12 + length;
        }
        cursor += 12 + length;
    }
    return used;
}

void test_png_streaming(Check check) noexcept {
    static u8 png[96u * 1024u], zlib[96u * 1024u], chunked[160u * 1024u];
    static u8 output[kLocalPreviewThumbnailExtent * kLocalPreviewThumbnailExtent * 4u];
    static u32 sums[(kLocalPreviewThumbnailExtent + 1) * 5];
    static u8 row[2600u * 4u], window[kPngStreamWindowBytes], rows[2u * (2600u * 4u + 1u)];
    static DeflateInputSpan spans[256];
    PngFixtureResult fixture{};
    const bool built = build_rgba8_png_fixture(2600, 6, {png, sizeof(png)}, {zlib, sizeof(zlib)}, &fixture,
                                               [](u32 x, u32, u32, u32) noexcept -> u32 {
                                                   return x < 1300 ? 0xFF0000FFu : 0xFFFF0000u;
                                               });
    PngImage legacy{};
    const bool legacy_rejects = built && png_parse({png, fixture.encoded_bytes}, &legacy).error == PngError::dimensions;
    const auto decode = [&](ConstSlice<u8> encoded, LocalThumbnailSink* sink) noexcept {
        PngImage image{};
        PngStreamLayout layout{};
        DeflateWorkspace workspace{};
        if (!png_stream_parse(encoded, &image, &layout).ok() || layout.idat_chunks > 256 ||
            !local_thumbnail_begin(sink, image.width, image.height, kLocalPreviewThumbnailExtent,
                                   {output, sizeof(output)}, {sums, sizeof(sums) / 4}))
            return false;
        ThumbRows context{&image, sink, row};
        return png_stream_decode(encoded, image, layout, {spans, 256}, {window, sizeof(window)},
                                 {rows, layout.row_buffer_bytes}, thumb_row, &context, &workspace)
                   .ok() &&
               local_thumbnail_complete(*sink);
    };
    LocalThumbnailSink sink{};
    const bool wide = built && decode({png, fixture.encoded_bytes}, &sink);
    check(legacy_rejects && wide && sink.width == 372 && sink.height == 1 &&
              rgba_at(output, sink.width, 10, 0) == 0xFF0000FFu && rgba_at(output, sink.width, 360, 0) == 0xFFFF0000u,
          "PNGs wider than 2048 px stream into a 400 px thumbnail through two scanlines");
    const u32 chunked_bytes = built ? rechunk_idat(png, fixture.encoded_bytes, 512, chunked, sizeof(chunked)) : 0;
    const bool many_rejected = chunked_bytes && !png_parse({chunked, chunked_bytes}, &legacy).ok();
    LocalThumbnailSink chunked_sink{};
    const bool many = chunked_bytes && decode({chunked, chunked_bytes}, &chunked_sink);
    check(many_rejected && many && chunked_sink.width == 372 && rgba_at(output, 372, 10, 0) == 0xFF0000FFu,
          "PNGs with more than 64 IDAT chunks decode for thumbnails");
    // A corrupted IDAT fails the CRC; a filter byte outside 0..4 fails the row.
    chunked[chunked_bytes - 20] ^= 0x40u;
    PngImage image{};
    PngStreamLayout layout{};
    const bool crc = png_stream_parse({chunked, chunked_bytes}, &image, &layout).error == PngError::chunk_crc;
    static u8 bad_filter[96u * 1024u];
    bool filter_rejected = false;
    if (built) {
        copy_bytes(bad_filter, png, fixture.encoded_bytes);
        // The fixture stores one IDAT whose deflate data is a stored block:
        // zlib header (2) + block header (5), then the first filter byte.
        u32 at = 8;
        while (at + 12 <= fixture.encoded_bytes && !(bad_filter[at + 4] == 'I' && bad_filter[at + 7] == 'T'))
            at += 12 + byte_load_be32(bad_filter + at);
        const u32 length = byte_load_be32(bad_filter + at);
        bad_filter[at + 8 + 7] = 9;
        byte_store_be32(bad_filter + at + 8 + length - 4, png_fixture_adler32({bad_filter + at + 8 + 7, length - 11}));
        byte_store_be32(bad_filter + at + 8 + length, crc32_extend(0, bad_filter + at + 4, length + 4));
        LocalThumbnailSink bad_sink{};
        filter_rejected = !decode({bad_filter, fixture.encoded_bytes}, &bad_sink);
    }
    check(crc && filter_rejected, "corrupt PNG chunks and invalid scanline filters keep the file icon");
    static u8 apng[16u * 1024u], apng_zlib[16u * 1024u];
    ApngFixtureResult animated{};
    LocalThumbnailSink apng_sink{};
    const bool apng_ok = build_rgba8_apng_default_fixture({apng, sizeof(apng)}, {apng_zlib, sizeof(apng_zlib)}, &animated) &&
                         decode({apng, animated.encoded_bytes}, &apng_sink);
    check(apng_ok, "APNG thumbnails decode the default image");
}

struct WebpCollect {
    u8* rgba; // when set, every row is kept here
    u32 rows, width;
    u32 first, later; // first pixel of row 0 and row 8
    u8 alpha[64];
    LocalThumbnailSink* sink;
};
u8 g_webp_rows[33 * 24 * 4];
bool webp_row(void* context, u32 y, const u8* rgba) noexcept {
    auto& c = *static_cast<WebpCollect*>(context);
    if (c.rgba) copy_bytes(c.rgba + y * c.width * 4u, rgba, c.width * 4u);
    if (y == 0) c.first = rgba_at(rgba, c.width, 0, 0);
    if (y == 8) c.later = rgba_at(rgba, c.width, c.width - 1, 0);
    if (y < 1)
        for (u32 x = 0; x < 64 && x < c.width; ++x)
            c.alpha[x] = rgba[x * 4 + 3];
    ++c.rows;
    return !c.sink || local_thumbnail_push_row(c.sink, rgba);
}
// A keyframe whose partitions are all zero bytes decodes deterministically:
// every macroblock is B_PRED with DC subblocks, chroma DC and no residual.
u32 build_zero_webp(u8* out, u32 width, u32 height, bool alpha, u8 alpha_filter, const u8* alpha_plane) noexcept {
    constexpr u32 first_partition = 48u * 1024u, tokens = 64u * 1024u;
    const u32 vp8_bytes = 10 + first_partition + tokens;
    u32 at = 12;
    copy_bytes(out, "RIFF", 4);
    copy_bytes(out + 8, "WEBP", 4);
    if (alpha) {
        copy_bytes(out + at, "VP8X", 4);
        byte_store_le32(out + at + 4, 10);
        clear_bytes(out + at + 8, 10);
        out[at + 8] = 0x10;
        const u32 w = width - 1, h = height - 1;
        out[at + 12] = static_cast<u8>(w); out[at + 13] = static_cast<u8>(w >> 8); out[at + 14] = static_cast<u8>(w >> 16);
        out[at + 15] = static_cast<u8>(h); out[at + 16] = static_cast<u8>(h >> 8); out[at + 17] = static_cast<u8>(h >> 16);
        at += 18;
        const u32 alpha_bytes = 1 + width * height;
        copy_bytes(out + at, "ALPH", 4);
        byte_store_le32(out + at + 4, alpha_bytes);
        out[at + 8] = static_cast<u8>(alpha_filter << 2);
        copy_bytes(out + at + 9, alpha_plane, width * height);
        at += 8 + alpha_bytes + (alpha_bytes & 1u);
    }
    copy_bytes(out + at, "VP8 ", 4);
    byte_store_le32(out + at + 4, vp8_bytes);
    u8* frame = out + at + 8;
    const u32 tag = 0u | (0u << 1) | (1u << 4) | (first_partition << 5);
    frame[0] = static_cast<u8>(tag);
    frame[1] = static_cast<u8>(tag >> 8);
    frame[2] = static_cast<u8>(tag >> 16);
    frame[3] = 0x9D; frame[4] = 0x01; frame[5] = 0x2A;
    frame[6] = static_cast<u8>(width); frame[7] = static_cast<u8>(width >> 8);
    frame[8] = static_cast<u8>(height); frame[9] = static_cast<u8>(height >> 8);
    clear_bytes(frame + 10, first_partition + tokens);
    at += 8 + vp8_bytes;
    byte_store_le32(out + 4, at - 8);
    return at;
}

void test_webp_thumbnails(Check check) noexcept {
    static u8 workspace_storage[8u * 1024u * 1024u];
    u8* workspace = reinterpret_cast<u8*>((reinterpret_cast<usize>(workspace_storage) + 15u) & ~static_cast<usize>(15));
    const u32 workspace_capacity = sizeof(workspace_storage) - 16;
    // Against libwebp: reconstruction, loop filter and fancy upsampling.
    WebpThumbnailLayout layout{};
    WebpCollect collected{g_webp_rows, 0, 32, 0, 0, {}, nullptr};
    const bool parsed = webp_thumbnail_parse({kWebpLossy32x24, sizeof(kWebpLossy32x24)}, &layout) ==
                        WebpThumbnailError::none;
    const bool decoded = parsed && layout.workspace_bytes <= workspace_capacity &&
                         webp_thumbnail_decode(layout, {workspace, workspace_capacity}, webp_row, &collected) ==
                             WebpThumbnailError::none;
    check(decoded && layout.width == 32 && layout.height == 24 && collected.rows == 24 &&
              psnr_db(g_webp_rows, kWebpLossy32x24Rgba, sizeof(kWebpLossy32x24Rgba)) >= 48,
          "the CPU WebP path reaches 48 dB against libwebp's RGBA for a multi-macroblock lossy frame");
    // Odd width and height: the upsampler's edge column and row cases.
    collected = {g_webp_rows, 0, 33, 0, 0, {}, nullptr};
    const bool odd_decoded =
        webp_thumbnail_parse({kWebpLossy33x19, sizeof(kWebpLossy33x19)}, &layout) == WebpThumbnailError::none &&
        layout.width == 33 && layout.height == 19 && layout.workspace_bytes <= workspace_capacity &&
        webp_thumbnail_decode(layout, {workspace, workspace_capacity}, webp_row, &collected) ==
            WebpThumbnailError::none;
    check(odd_decoded && collected.rows == 19 &&
              psnr_db(g_webp_rows, kWebpLossy33x19Rgba, sizeof(kWebpLossy33x19Rgba)) >= 48,
          "the CPU WebP path reaches 48 dB against libwebp's RGBA for an odd-sized lossy frame");

    // A 1104 x 600 frame (beyond the 512 px GPU path) streams row by row.
    static u8 large[256u * 1024u];
    const u32 large_bytes = build_zero_webp(large, 1104, 600, false, 0, nullptr);
    static u8 output[kLocalPreviewThumbnailExtent * kLocalPreviewThumbnailExtent * 4u];
    static u32 sums[(kLocalPreviewThumbnailExtent + 1) * 5];
    LocalThumbnailSink sink{};
    collected = {nullptr, 0, 1104, 0, 0, {}, &sink};
    const bool large_parsed = webp_thumbnail_parse({large, large_bytes}, &layout) == WebpThumbnailError::none &&
                              layout.width == 1104 && layout.height == 600 &&
                              layout.workspace_bytes < 2u * 1024u * 1024u;
    const bool large_decoded =
        large_parsed &&
        local_thumbnail_begin(&sink, 1104, 600, kLocalPreviewThumbnailExtent, {output, sizeof(output)},
                              {sums, sizeof(sums) / 4}) &&
        webp_thumbnail_decode(layout, {workspace, workspace_capacity}, webp_row, &collected) == WebpThumbnailError::none;
    // DC prediction from the 127/129 borders gives luma 128 in the first
    // subblock row and 129 below it: RGB 130 and 132 after conversion.
    check(large_decoded && collected.rows == 600 && collected.first == 0xFF828282u &&
              collected.later == 0xFF848484u && local_thumbnail_complete(sink) && sink.width == 368 &&
              sink.height == 200 && rgba_at(output, 368, 200, 150) == 0xFF848484u,
          "lossy WebPs wider than 512 px decode on the CPU with a few rows of memory");

    // Uncompressed ALPH with the horizontal filter is reconstructed per row.
    static u8 alpha_plane[48u * 32u];
    for (u32 y = 0; y < 32; ++y)
        for (u32 x = 0; x < 48; ++x) {
            // Filtered deltas for alpha(x, y) = x * 5: row 0 predicts from the
            // left, later rows' first pixel from above.
            alpha_plane[y * 48 + x] = static_cast<u8>(x == 0 ? 0 : 5);
        }
    const u32 alpha_bytes = build_zero_webp(large, 48, 32, true, 1, alpha_plane);
    collected = {nullptr, 0, 48, 0, 0, {}, nullptr};
    bool alpha_ok = webp_thumbnail_parse({large, alpha_bytes}, &layout) == WebpThumbnailError::none &&
                    layout.alpha.data && layout.alpha_filter == 1 &&
                    webp_thumbnail_decode(layout, {workspace, workspace_capacity}, webp_row, &collected) ==
                        WebpThumbnailError::none;
    for (u32 x = 0; alpha_ok && x < 48; ++x) alpha_ok = collected.alpha[x] == static_cast<u8>(x * 5);
    check(alpha_ok && collected.rows == 32, "uncompressed WebP alpha planes are unfiltered row by row");

    static u8 lossless[64];
    copy_bytes(lossless, "RIFF\x1c\x00\x00\x00WEBPVP8L\x10\x00\x00\x00", 20);
    clear_bytes(lossless + 20, 16);
    const auto lossless_error = webp_thumbnail_parse({lossless, 36}, &layout);
    const u32 compressed = build_zero_webp(large, 48, 32, true, 0, alpha_plane);
    large[12 + 18 + 8] = 1; // ALPH compression 1: VP8L-coded alpha
    const auto alpha_error = webp_thumbnail_parse({large, compressed}, &layout);
    const bool alpha_chunk = layout.alpha_chunk.data == large + 12 + 18 + 8 && !layout.alpha.data;
    const auto truncated = webp_thumbnail_parse({large, 16}, &layout);
    check(lossless_error == WebpThumbnailError::unsupported_lossless && alpha_error == WebpThumbnailError::none &&
              alpha_chunk && truncated == WebpThumbnailError::container,
          "lossless and truncated WebPs are refused; a compressed alpha plane is left to the caller");
}

// The per-component sample stepping and the colour conversion of every JPEG
// colour transform, hashed over whole rows (frozen from the integer IDCT and conversion).
struct JpegHash {
    u64 hash;
    u32 width;
};
bool jpeg_hash_row(void* context, u32, const u8* rgba) noexcept {
    auto* hash = static_cast<JpegHash*>(context);
    hash->hash = hash64_bytes(hash->hash, rgba, hash->width * 4u);
    return true;
}
u64 jpeg_thumbnail_hash(const u8* encoded, u32 bytes, u32 extent) noexcept {
    static JpegWorkspace workspace;
    alignas(16) static u8 scratch[64u * 1024u];
    u8 row[128]{};
    JpegImage image{};
    JpegThumbnailLayout layout{};
    if (!jpeg_thumbnail_parse({encoded, bytes}, extent, &image, &workspace, &layout).ok() ||
        layout.coefficient_bytes + layout.plane_bytes > sizeof(scratch) || layout.width * 4u > sizeof(row))
        return 0;
    JpegHash hash{kHash64Seed, layout.width};
    return jpeg_thumbnail_decode_rows({encoded, bytes}, image, layout, {scratch, sizeof(scratch)}, {row, sizeof(row)},
                                      jpeg_hash_row, &hash)
                   .ok()
               ? hash.hash
               : 0;
}

void test_jpeg_thumbnail_conversion(Check check) noexcept {
    check(jpeg_thumbnail_hash(kJpeg422Odd, sizeof(kJpeg422Odd), 1000) == kJpeg422OddRgbaFnv1a &&
              jpeg_thumbnail_hash(kJpeg422Odd, sizeof(kJpeg422Odd), 1) == kJpeg422OddDcRgbaFnv1a &&
              jpeg_thumbnail_hash(kJpegGrayOdd, sizeof(kJpegGrayOdd), 1000) == kJpegGrayOddRgbaFnv1a &&
              jpeg_thumbnail_hash(kJpegProgressive420Odd, sizeof(kJpegProgressive420Odd), 1000) ==
                  kJpegProgressive420OddRgbaFnv1a,
          "JPEG thumbnails of odd-sized 4:2:2, gray and progressive 4:2:0 images keep their exact RGBA");
    check(jpeg_thumbnail_hash(kJpeg420Reference, sizeof(kJpeg420Reference), 1000) == kJpeg420ReferenceThumbnailFnv1a &&
              jpeg_thumbnail_hash(kJpegCmykAdobeReference, sizeof(kJpegCmykAdobeReference), 1000) ==
                  kJpegCmykAdobeThumbnailFnv1a &&
              jpeg_thumbnail_hash(kJpegYcckProgressiveReference, sizeof(kJpegYcckProgressiveReference), 1000) ==
                  kJpegYcckProgressiveThumbnailFnv1a,
          "JPEG thumbnails of 4:2:0, CMYK and YCCK images keep their exact RGBA");
}

} // namespace

void test_composer_thumbnails(void (*check)(bool, const char*) noexcept) noexcept {
    test_windowed_inflate(check);
    test_png_streaming(check);
    test_webp_thumbnails(check);
    test_jpeg_thumbnail_conversion(check);
}

} // namespace maicord
