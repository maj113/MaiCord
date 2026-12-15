#include "maicord/media/containers/ogg_opus.hpp"
#include "maicord/media/video/encoded_video_limits.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/byte_order.hpp"
#include "maicord/core/crc32.hpp"
#include "maicord/core/intrinsics.hpp"
#include "maicord/sys/simd.hpp"

namespace maicord {
namespace {
// RFC 3533 section 6 is the IEEE CRC-32 unreflected and without the inversions: with each byte's bits reversed it is
// the reflected CRC crc32_extend computes, whose state is the checksum bit-reversed.
__m128i reverse_bits(__m128i bytes) noexcept {
    const __m128i reversed = _mm_setr_epi8(0x00, -0x80, 0x40, -0x40, 0x20, -0x60, 0x60, -0x20, 0x10, -0x70, 0x50, -0x30,
                                           0x30, -0x50, 0x70, -0x10);
    const __m128i nibble = _mm_set1_epi8(0x0F);
    return _mm_or_si128(_mm_shuffle_epi8(reversed, _mm_and_si128(bytes, nibble)),
                        _mm_shuffle_epi8(_mm_srli_epi16(reversed, 4), _mm_and_si128(_mm_srli_epi16(bytes, 4), nibble)));
}
struct Page {
    u32 offset{}, body{}, end{}, segments{}, serial{}, sequence{};
    u64 granule{};
    u8 flags{};
};
OggOpusError page(ConstSlice<u8> source, u32 offset, Page* out, bool verify_crc,
                  u32 validated_end = 0) noexcept {
    if (offset > source.count || source.count - offset < 27) return OggOpusError::truncated;
    const auto* p = source.data + offset;
    if (!bytes_equal(p, "OggS", 4)) return OggOpusError::malformed;
    if (p[4]) return OggOpusError::unsupported;
    if (p[5] & ~u8{7}) return OggOpusError::malformed;
    const u32 segments = p[26];
    if (source.count - offset - 27 < segments) return OggOpusError::truncated;
    const u32 body = offset + 27 + segments;
    u32 bytes = 0;
    if (validated_end) {
        bytes = validated_end - body;
    } else {
        for (u32 i = 0; i < segments; ++i) bytes += p[27 + i];
    }
    if (bytes > source.count - body) return OggOpusError::truncated;
    if (verify_crc) {
        if (ogg_page_checksum({p, 27 + segments + bytes}) != byte_load_le32(p + 22))
            return OggOpusError::checksum;
    }
    *out = {offset,
            body,
            body + bytes,
            segments,
            byte_load_le32(p + 14),
            byte_load_le32(p + 18),
            byte_load_le64(p + 6),
            p[5]};
    return OggOpusError::none;
}
// RFC 6716 section 3: duration plus bounded CBR/VBR frame-length validation.
bool frame_size(const u8* bytes, u32 end, u32* at, u32* size) noexcept {
    if (*at >= end) return false;
    const u32 first = bytes[(*at)++];
    if (first < 252) {
        *size = first;
        return true;
    }
    if (*at >= end) return false;
    *size = first + 4u * bytes[(*at)++];
    return true;
}
// packet_frames reads only the first kPacketFramesPrefix bytes of a packet: the TOC and control bytes, at most 242
// padding length bytes (each 255 adds 254 bytes of padding, which a packet of at most kOggOpusMaximumPacketBytes
// holds at most 241 times) and 47 frame lengths of at most 2 bytes.
inline constexpr u32 kPacketFramesPrefix = 2 + 242 + 47 * 2;
static_assert(254u * 242u > kOggOpusMaximumPacketBytes);
// `bytes` holds the first minimum(count, kPacketFramesPrefix) bytes of a packet of `count` bytes.
bool packet_frames(const u8* bytes, u32 count, u32* frames) noexcept {
    if (!count || count > kOggOpusMaximumPacketBytes) return false;
    const u32 toc = bytes[0], config = toc >> 3, code = toc & 3;
    const u32 per_frame = config >= 16        ? (120u << (config & 3))
                          : config >= 12      ? (480u << (config & 1))
                          : (config & 3) == 3 ? 2880u
                                              : (480u << (config & 3));
    u32 at = 1, frame_count = code == 0 ? 1 : 2, end = count;
    if (code == 3) {
        if (at >= end) return false;
        const u32 control = bytes[at++];
        frame_count = control & 63;
        if (!frame_count || frame_count > 48 || per_frame * frame_count > 5760) return false;
        if (control & 64) {
            u32 padding = 0, byte = 255;
            while (byte == 255) {
                if (at >= end) return false;
                byte = bytes[at++];
                const u32 added = byte == 255 ? 254 : byte;
                if (added > end - at || padding > end - at - added) return false;
                padding += added;
            }
            if (padding > end - at) return false;
            end -= padding;
        }
        if (control & 128) {
            u32 used = 0;
            for (u32 i = 1; i < frame_count; ++i) {
                u32 size = 0;
                if (!frame_size(bytes, end, &at, &size) || size > 1275 || used > end - at ||
                    size > end - at - used)
                    return false;
                used += size;
            }
            if (used > end - at || end - at - used > 1275) return false;
        } else if ((end - at) % frame_count || (end - at) / frame_count > 1275) return false;
    } else if (code == 2) {
        u32 first = 0;
        if (!frame_size(bytes, end, &at, &first) || first > 1275 || first > end - at || end - at - first > 1275)
            return false;
    } else if ((end - at) % frame_count || (end - at) / frame_count > 1275) return false;
    if (per_frame * frame_count > 5760) return false;
    *frames = per_frame * frame_count;
    return true;
}
OggOpusError head(ConstSlice<u8> bytes, OggOpusDemuxer* d) noexcept {
    if (bytes.count < 19 || !bytes_equal(bytes.data, "OpusHead", 8)) return OggOpusError::malformed;
    if (bytes[8] >= 16 || bytes[18]) return OggOpusError::unsupported;
    if (!bytes[9] || bytes[9] > 2) return OggOpusError::unsupported;
    if (bytes[8] == 1 && bytes.count != 19) return OggOpusError::malformed;
    d->channels = bytes[9];
    d->pre_skip = byte_load_le16(bytes.data + 10);
    const u16 gain = byte_load_le16(bytes.data + 16);
    d->output_gain_q8 =
        static_cast<i16>(gain < 32768 ? static_cast<i32>(gain) : static_cast<i32>(gain) - 65536);
    return OggOpusError::none;
}
// OpusTags (RFC 7845 section 5.2), read as its bytes arrive: the packet can span pages. RFC 7845 permits trailing
// binary metadata and padding after the comments.
struct TagsReader {
    enum : u8 { magic, vendor, count, comment, done, refused };
    u8 field[8];
    u8 have;
    u8 phase;
    u32 skip;      // bytes of the vendor string or of a comment still to pass
    u32 remaining; // comments whose length is still to read
    void read(const u8* data, u32 bytes) noexcept {
        while (bytes && phase != refused && (phase != done || skip)) {
            if (skip) {
                const u32 passed = minimum(skip, bytes);
                skip -= passed;
                data += passed;
                bytes -= passed;
                continue;
            }
            field[have++] = *data++;
            --bytes;
            if (have < (phase == magic ? 8u : 4u)) continue;
            have = 0;
            const u32 value = byte_load_le32(field);
            if (phase == magic) phase = bytes_equal(field, "OpusTags", 8) ? vendor : refused;
            else if (phase == vendor) skip = value, phase = count;
            else if (phase == count) remaining = value, phase = value ? comment : done;
            else skip = value, phase = --remaining ? comment : done;
        }
    }
    // The packet read so far holds the vendor string and every comment.
    bool valid() const noexcept { return phase == done && !skip; }
};
OggOpusError read_packet(const OggOpusDemuxer& d, OggOpusCursor* cursor, Slice<u8> scratch,
                         ConstSlice<u8>* bytes) noexcept {
    u32 first = 0, length = 0;
    bool fragmented = false;
    while (cursor->page_offset < d.encoded.count) {
        Page p{};
        // The source was validated in full and remains immutable, and only this demuxer writes the cursor: reuse the
        // end of the page it cached, while checking the page's header each time.
        const auto error = page(d.encoded, cursor->page_offset, &p, false, cursor->page_end);
        if (error != OggOpusError::none) return error;
        if (p.serial != d.serial) return OggOpusError::malformed;
        cursor->page_end = p.end;
        if (!cursor->segment_index) cursor->data_offset = p.body;
        if (!length) first = cursor->data_offset;
        for (; cursor->segment_index < p.segments; ++cursor->segment_index) {
            const u32 lace = d.encoded[p.offset + 27 + cursor->segment_index];
            if (lace > p.end - cursor->data_offset) return OggOpusError::malformed;
            if (lace > kOggOpusMaximumPacketBytes - length) return OggOpusError::capacity;
            if (fragmented && (!scratch.data || length + lace > scratch.count))
                return OggOpusError::capacity;
            if (fragmented) copy_bytes(scratch.data + length, d.encoded.data + cursor->data_offset, lace);
            length += lace;
            cursor->data_offset += lace;
            if (lace < 255) {
                ++cursor->segment_index;
                *bytes = {fragmented ? scratch.data : d.encoded.data + first, length};
                return OggOpusError::none;
            }
        }
        if (length && !fragmented) {
            if (!scratch.data || length > scratch.count) return OggOpusError::capacity;
            copy_bytes(scratch.data, d.encoded.data + first, length);
            fragmented = true;
        }
        cursor->page_offset = p.end;
        cursor->page_end = 0;
        cursor->segment_index = 0;
        cursor->data_offset = 0;
    }
    return length ? OggOpusError::truncated : OggOpusError::end_of_stream;
}
} // namespace

u32 ogg_page_checksum(ConstSlice<u8> page) noexcept {
    u8 block[256];
    u32 crc = ~0u;
    for (u32 at = 0; at < page.count; at += sizeof(block)) {
        const u32 bytes = minimum(page.count - at, u32{sizeof(block)});
        copy_bytes(block, page.data + at, bytes);
        for (u32 i = 22; !at && i < 26 && i < bytes; ++i) block[i] = 0;
        for (u32 i = 0; i < bytes; i += 16) {
            auto* lane = reinterpret_cast<__m128i_u*>(block + i);
            _mm_storeu_si128(lane, reverse_bits(_mm_loadu_si128(lane)));
        }
        crc = crc32_extend(crc, block, bytes);
    }
    return byte_swap(static_cast<u32>(_mm_cvtsi128_si32(reverse_bits(_mm_cvtsi32_si128(static_cast<int>(~crc))))));
}

OggOpusError ogg_opus_demux_initialize(OggOpusDemuxer* out, ConstSlice<u8> encoded, u32 scratch_bytes,
                                       OggOpusCancelled cancelled, void* context) noexcept {
    if (!encoded.count || encoded.count > kMediaMaximumEncodedVideoBytes)
        return OggOpusError::invalid_input;
    OggOpusDemuxer d{};
    d.encoded = encoded;
    u32 offset = 0, sequence = 0, stage = 0, packet_start = 0, packet_bytes = 0;
    u64 previous_granule = 0;
    bool pending = false, fragmented = false, audio_granule = false, ended = false;
    // The tags are read as their bytes arrive. An audio packet that spans pages keeps only the bytes packet_frames
    // reads; the head never spans pages. The packet's bytes on this page start at `chunk`: read_chunk passes them, up
    // to `end`, to the one that reads them.
    TagsReader tags{};
    u8 prefix[kPacketFramesPrefix];
    u32 chunk = 0;
    const auto read_chunk = [&](u32 end) noexcept {
        const u32 before = packet_bytes - (end - chunk);
        if (stage == 1) tags.read(encoded.data + chunk, end - chunk);
        else if (stage == 2 && before < kPacketFramesPrefix)
            copy_bytes(prefix + before, encoded.data + chunk,
                       minimum(end - chunk, kPacketFramesPrefix - before));
    };
    while (offset < encoded.count) {
        if (cancelled && cancelled(context)) return OggOpusError::cancelled;
        Page p{};
        const auto error = page(encoded, offset, &p, true);
        if (error != OggOpusError::none) return error;
        if (!offset) {
            d.serial = p.serial;
            if (p.flags != 2 || p.sequence) return OggOpusError::malformed;
        } else if (p.serial != d.serial || (p.flags & 2)) return OggOpusError::unsupported;
        if (p.sequence != sequence++) return OggOpusError::malformed;
        if (((p.flags & 1) != 0) != pending) return OggOpusError::malformed;
        if (pending && !fragmented) {
            if (packet_bytes > scratch_bytes) return OggOpusError::capacity;
            fragmented = true;
        }
        u32 data = p.body, completed = 0, audio_completed = 0;
        chunk = data;
        for (u32 i = 0; i < p.segments; ++i) {
            const u32 lace = encoded[p.offset + 27 + i];
            if (!pending) packet_start = chunk = data;
            if (lace > kOggOpusMaximumPacketBytes - packet_bytes) return OggOpusError::capacity;
            if (fragmented && packet_bytes + lace > scratch_bytes) return OggOpusError::capacity;
            packet_bytes += lace;
            data += lace;
            pending = lace == 255;
            if (pending) continue;
            if (stage == 1 || fragmented) read_chunk(data);
            const u8* const bytes = fragmented ? prefix : encoded.data + packet_start;
            ++completed;
            if (!stage) {
                if (offset || i + 1 != p.segments || completed != 1 || p.granule)
                    return OggOpusError::malformed;
                const auto parsed = head({bytes, packet_bytes}, &d);
                if (parsed != OggOpusError::none) return parsed;
                stage = 1;
            } else if (stage == 1) {
                if (!tags.valid() || i + 1 != p.segments || p.granule || (p.flags & 4))
                    return OggOpusError::malformed;
                stage = 2;
                d.first_audio_offset = p.end;
            } else {
                u32 frames = 0;
                if (!packet_frames(bytes, packet_bytes, &frames)) return OggOpusError::malformed;
                d.decoded_frames += frames;
                ++d.packet_count;
                ++audio_completed;
            }
            packet_bytes = 0;
            fragmented = false;
        }
        if (pending) read_chunk(data);
        if (!completed && p.granule != ~u64{0}) {
            // An empty terminal page can close an already completed stream.
            if (!(p.flags & 4) || pending || !audio_granule || p.granule != previous_granule)
                return OggOpusError::malformed;
        }
        if (audio_completed) {
            if (p.granule > 0x7fffffffffffffffull) return OggOpusError::malformed;
            if (!audio_granule) {
                if (p.granule < d.decoded_frames && !(p.flags & 4)) return OggOpusError::malformed;
                d.granule_origin = p.granule >= d.decoded_frames ? p.granule - d.decoded_frames : 0;
                audio_granule = true;
            }
            if (d.decoded_frames > 0x7fffffffffffffffull - d.granule_origin) return OggOpusError::malformed;
            const u64 expected = d.granule_origin + d.decoded_frames;
            if (p.flags & 4) {
                if (p.granule < previous_granule || p.granule > expected) return OggOpusError::malformed;
            } else if (p.granule != expected) return OggOpusError::malformed;
            previous_granule = p.granule;
        }
        if (p.flags & 4) {
            if (stage != 2 || pending || !audio_granule) return OggOpusError::truncated;
            if (p.end != encoded.count) return OggOpusError::unsupported;
            ended = true;
        }
        offset = p.end;
    }
    if (!ended || stage != 2 || pending || !audio_granule) return OggOpusError::truncated;
    if (previous_granule < d.granule_origin || previous_granule - d.granule_origin < d.pre_skip)
        return OggOpusError::malformed;
    d.total_frames = previous_granule - d.granule_origin - d.pre_skip;
    d.ready = true;
    d.cursor.page_offset = d.first_audio_offset;
    *out = d;
    return OggOpusError::none;
}
OggOpusPacket ogg_opus_demux_next(OggOpusDemuxer* d, Slice<u8> scratch) noexcept {
    OggOpusPacket packet{};
    if (!d->ready) {
        packet.error = OggOpusError::invalid_input;
        return packet;
    }
    if (d->cursor.packet_index >= d->packet_count) {
        packet.error = OggOpusError::end_of_stream;
        return packet;
    }
    auto cursor = d->cursor;
    packet.error = read_packet(*d, &cursor, scratch, &packet.bytes);
    if (!packet.ok()) return packet;
    if (!packet_frames(packet.bytes.data, packet.bytes.count, &packet.duration_frames)) {
        reset_value(&packet);
        packet.error = OggOpusError::malformed;
        return packet;
    }
    packet.decoded_first_frame = cursor.decoded_frame;
    packet.packet_index = cursor.packet_index;
    const u64 end = cursor.decoded_frame + packet.duration_frames;
    const u64 keep_first = maximum(cursor.decoded_frame, u64{d->pre_skip});
    const u64 keep_end = minimum(end, u64{d->pre_skip} + d->total_frames);
    packet.trim_front_frames =
        static_cast<u32>(minimum<u64>(packet.duration_frames, keep_first - cursor.decoded_frame));
    packet.trim_back_frames =
        static_cast<u32>(end - maximum(keep_end, cursor.decoded_frame + packet.trim_front_frames));
    cursor.decoded_frame = end;
    ++cursor.packet_index;
    d->cursor = cursor;
    return packet;
}
void ogg_opus_demux_reset(OggOpusDemuxer* d) noexcept {
    if (d && d->ready) {
        reset_value(&d->cursor);
        d->cursor.page_offset = d->first_audio_offset;
    }
}
OggOpusError ogg_opus_demux_seek(OggOpusDemuxer* d, u64 target, Slice<u8> scratch, OggOpusCancelled cancelled,
                                 void* context) noexcept {
    if (!d->ready || target > d->total_frames) return OggOpusError::invalid_input;
    auto candidate = *d;
    ogg_opus_demux_reset(&candidate);
    const u64 wanted = target < kOggOpusSeekPrerollFrames ? 0 : u64{d->pre_skip} + target - kOggOpusSeekPrerollFrames;
    auto selected = candidate.cursor;
    while (candidate.cursor.packet_index < candidate.packet_count) {
        if (cancelled && cancelled(context)) return OggOpusError::cancelled;
        const auto before = candidate.cursor;
        const auto packet = ogg_opus_demux_next(&candidate, scratch);
        if (!packet.ok()) return packet.error;
        if (packet.decoded_first_frame > wanted) break;
        selected = before;
        if (candidate.cursor.decoded_frame > wanted) break;
    }
    d->cursor = selected;
    return OggOpusError::none;
}
} // namespace maicord
