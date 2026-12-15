#include "maicord/platform/decode/h264_gpu_decoder.hpp"
#include "maicord/platform/decode/hevc_gpu_decoder.hpp"
#include "maicord/platform/decode/mp4_decoder.hpp"

#include "../h264_gpu_configuration.hpp"
#include "codec.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "maicord/core/win32_error.hpp"
#include "maicord/media/containers/hevc_mp4_demux.hpp"
#include "maicord/media/containers/mp4_fragment_source.hpp"
#include "maicord/media/video/h264_output_queue.hpp"
#include "maicord/media/video/hevc.hpp"
#include "maicord/media/video/video_display.hpp"

// The movie decoders of the Android build (h264_gpu_decoder.hpp and hevc_gpu_decoder.hpp, driven by
// ../mp4_decoder.cpp): the container side is the other systems' (the demuxer or the fragment source gives access
// units with their times; ../h264_movie_shared.inc seeks, rewinds and describes H.264 movies), and an AMediaCodec
// session (codec.hpp) decodes. The decoder reorders the pictures itself and returns each with the presentation time
// of its unit, so a movie needs no reference tracking or output queue here: a unit goes in as Annex B (the
// parameter sets of the movie's avcC or hvcC first after every start and seek), and a picture comes out in
// presentation order with the time and duration its unit had. The picture last returned is the lease, and its slot
// is not reused before the read after the next.

namespace maicord {
namespace {

// Units in the decoder at once are far fewer: a DPB is at most 16 pictures.
constexpr u32 kUnitMetaCount = 64;
constexpr u32 kPictureWaitMs = 20;
// A decoder that owes a picture this long, with nothing to give it, has failed.
constexpr u32 kStallMs = 2000;

// A unit in the decoder: its time in the movie, its duration, the time it went in with (the movie's time past each
// loop the feed wrapped) and the loop it belongs to.
struct Meta {
    i64 presentation_time_us;
    u64 duration_us;
    i64 queued_us;
    u32 loop;
};

struct State {
    // ../h264_movie_shared.inc reads these (H.264 movies).
    H264GpuPicture picture;
    Mp4Demuxer demux;
    Mp4FragmentSource* fragmented;
    i64 first_presentation;
    H264OutputQueue output; // leased only: the slot of the picture last returned, 255 when acknowledged
    VideoDisplayExtent display;
    H264FragmentSeek seek;
    HevcConfiguration hevc; // HEVC movies
    GpuDevice* device;
    CodecSession* session;
    GpuVideoFrame frame;
    usize allocation;
    Meta meta[kUnitMetaCount];
    u32 units, pictures; // queued and returned since the last start or seek
    u64 duration_us;  // of the picture last returned
    u8 last_slot;     // the slot of the picture last returned, kept from the next picture too
    u32 width, height; // the decoder's configuration
    bool is_hevc, end_queued;
    // A whole movie loops without an end of stream (wrap_feed): after its last unit the feed goes on with its first
    // (a sync sample) at times past the movie's span, so the codec, its reader and their buffers stay. fed_loop is the
    // loop the feed is in, read_loop the one reads return; a picture of a later loop that comes out first is held
    // (early) and ends the read loop's stream, and a rewind to the start then takes it (reset_decoding).
    u32 fed_loop, read_loop, fed_in_loop;
    i64 wrap_offset_us, queued_end_us; // the feed's time offset; the latest end of a unit's time as it went in
    CodecPicture early;
    bool early_held;
};

void put_start_code(u8* out, u32* at) noexcept {
    out[(*at)++] = 0;
    out[(*at)++] = 0;
    out[(*at)++] = 0;
    out[(*at)++] = 1;
}

bool put_nal(u8* out, u32 capacity, u32* at, const u8* nal, u32 bytes) noexcept {
    if (bytes > capacity - *at || capacity - *at - bytes < 4) return false;
    put_start_code(out, at);
    copy_bytes(out + *at, nal, bytes);
    *at += bytes;
    return true;
}

u32 load_big_endian(const u8* at, u32 bytes) noexcept {
    u32 value = 0;
    for (u32 i = 0; i < bytes; ++i) value = (value << 8) | at[i];
    return value;
}

// The parameter sets of an avcC (SPS then PPS) or hvcC (its arrays: VPS, SPS, PPS, SEI) as Annex B NAL units.
bool put_parameter_sets(ConstSlice<u8> record, bool hevc, u8* out, u32 capacity, u32* at) noexcept {
    const u8* data = record.data;
    if (hevc ? record.count < 23 : record.count < 7 || data[0] != 1) return false;
    u32 offset = hevc ? 23 : 5;
    const u32 groups = hevc ? data[22] : 2;
    for (u32 group = 0; group < groups; ++group) {
        if (offset + (hevc ? 3u : 1u) > record.count) return false;
        const u32 count = hevc ? load_big_endian(data + offset + 1, 2) : group ? data[offset] : (data[offset] & 31u);
        offset += hevc ? 3 : 1;
        for (u32 i = 0; i < count; ++i) {
            if (record.count - offset < 2) return false;
            const u32 length = load_big_endian(data + offset, 2);
            offset += 2;
            if (length > record.count - offset || !put_nal(out, capacity, at, data + offset, length))
                return false;
            offset += length;
        }
    }
    return true;
}

// The unit as Annex B into the decoder's input buffer: its NAL units behind start codes instead of length prefixes,
// after the parameter sets when the unit is the first since a start or seek. 0 when it does not fit or parse.
u32 write_unit(State* s, ConstSlice<u8> unit, u8* out, u32 capacity) noexcept {
    u32 at = 0;
    if (!s->units && !put_parameter_sets(s->is_hevc ? hevc_demux_hvcc(s->demux) : mp4_demux_avcc(s->demux), s->is_hevc,
                                         out, capacity, &at))
        return 0;
    const u32 length_bytes = s->is_hevc ? s->demux.nal_length_bytes : s->picture.length_bytes;
    if (length_bytes < 1 || length_bytes > 4) return 0;
    for (u32 offset = 0; offset < unit.count;) {
        if (unit.count - offset < length_bytes) return 0;
        const u32 length = load_big_endian(unit.data + offset, length_bytes);
        offset += length_bytes;
        if (length > unit.count - offset || !put_nal(out, capacity, &at, unit.data + offset, length))
            return 0;
        offset += length;
    }
    return at;
}

// A decoder that took the end of the stream is made again rather than flushed: some never output again after that
// flush (the emulator's HEVC decoder; ExoPlayer works around the same in device decoders, codecNeedsEosFlushWorkaround).
// A looping movie never queues it (wrap_feed): a rewind to the start goes on with the next loop already in the decoder.
inline void reset_decoding(State* s) noexcept {
    if (!s->end_queued && s->fed_loop > s->read_loop && s->demux.sample_index == 0 && !s->fragmented &&
        mp4_demux_seek_sample(&s->demux, s->fed_in_loop) == Mp4DemuxError::none) {
        ++s->read_loop;
        return;
    }
    if (s->end_queued) {
        codec_session_destroy(s->session);
        s->session = codec_session_create(s->device, s->is_hevc ? GpuStreamCodec::h265 : GpuStreamCodec::h264,
                                          s->width, s->height, false);
    } else if (s->session) {
        codec_session_flush(s->session);
    }
    s->units = s->pictures = 0;
    s->end_queued = false;
    s->last_slot = 255;
    s->fed_loop = s->read_loop = s->fed_in_loop = 0;
    s->wrap_offset_us = s->queued_end_us = 0;
    s->early_held = false;
}

// The unit a picture came from, by the time it went in with; null for none still known.
const Meta* picture_meta(const State& s, i64 queued_us) noexcept {
    for (u32 i = 0; i < minimum(s.units, kUnitMetaCount); ++i)
        if (s.meta[i].queued_us == queued_us) return &s.meta[i];
    return nullptr;
}

// After the movie's last unit: the feed starts the movie again past every time already in the decoder, as the next
// loop. False when the movie cannot loop so (a fragmented source, a first sample that is no sync sample, or a loop
// without a unit): it ends with an end of stream.
bool wrap_feed(State* s) noexcept {
    if (s->fragmented || !s->fed_in_loop) return false;
    Mp4Demuxer start;
    copy_value(&start, s->demux);
    mp4_demux_reset(&start);
    Mp4Demuxer peek;
    copy_value(&peek, start);
    const Mp4AccessUnit first = start.ready ? mp4_demux_next(&peek) : Mp4AccessUnit{};
    if (!first.ok() || !first.sync) return false;
    copy_value(&s->demux, start);
    s->wrap_offset_us = s->queued_end_us - first.presentation_time_us_signed;
    ++s->fed_loop;
    s->fed_in_loop = 0;
    return true;
}

Mp4DecodedFrame output_frame(State* s, const CodecPicture& picture) noexcept {
    const CodecPlanes planes = codec_session_planes(*s->session, picture.slot);
    s->output.leased = s->last_slot = picture.slot;
    ++s->pictures;
    // The unit that carried the picture: among those queued since the last start or seek.
    const Meta* meta = picture_meta(*s, picture.timestamp_us);
    if (meta) s->duration_us = meta->duration_us;
    s->frame.texture = planes.texture;
    s->frame.luma = s->frame.chroma = planes.view;
    s->frame.subresource = picture.slot;
    s->frame.crop_x = picture.crop_x;
    s->frame.crop_y = picture.crop_y;
    s->frame.width = picture.width;
    s->frame.height = picture.height;
    Mp4DecodedFrame decoded{};
    decoded.gpu = &s->frame;
    decoded.width = picture.width;
    decoded.height = picture.height;
    decoded.display_width = s->display.width;
    decoded.display_height = s->display.height;
    decoded.duration_us = decoded.source_duration_us = s->duration_us;
    decoded.presentation_time_us = meta ? meta->presentation_time_us : picture.timestamp_us;
    return decoded;
}

// One read of either codec: the next picture, after as many units as the decoder needs (at most `budget` when it is
// not 0).
Mp4DecodedFrame read_movie(H264GpuDecoder* probe, u32 budget) noexcept {
    Mp4DecodedFrame frame{};
    frame.error = Mp4DecodeError::invalid_input;
    auto* s = static_cast<State*>(probe->state);
    if (!s || !s->session || (budget && s->output.leased != 255)) return frame;
    s->seek.pending = false;
    s->output.leased = 255; // The caller has enqueued its copy before requesting another frame.
    // The next loop's first picture, held at the end of the last loop, once a rewind took the read to it.
    if (s->early_held) {
        const Meta* meta = picture_meta(*s, s->early.timestamp_us);
        if (!meta || meta->loop != s->read_loop) {
            frame.error = Mp4DecodeError::end_of_stream;
            return frame;
        }
        s->early_held = false;
        probe->status = S_OK;
        return output_frame(s, s->early);
    }
    const u32 held = s->last_slot < kCodecSlots ? 1u << s->last_slot : 0u;
    u32 submissions = 0, waited = 0;
    for (;;) {
        CodecPicture picture;
        CodecOutput output = codec_session_picture(s->session, held, 0, &picture);
        if (output == CodecOutput::none && !s->end_queued) {
            Mp4Demuxer next;
            Mp4AccessUnit unit;
            if (s->fragmented) {
                unit.error = mp4_fragment_source_unit(s->fragmented, &unit);
            } else {
                copy_value(&next, s->demux);
                unit = mp4_demux_next(&next);
            }
            // The end of a movie a read may loop: its start goes in next (wrap_feed), with no end of stream.
            if (unit.error == Mp4DemuxError::end_of_stream && wrap_feed(s)) continue;
            if (unit.error == Mp4DemuxError::data_pending ||
                (unit.ok() && !s->fragmented && !mp4_demux_available(s->demux, unit.bytes))) {
                frame.error = Mp4DecodeError::data_pending;
                return frame;
            }
            if (unit.error != Mp4DemuxError::end_of_stream) {
                if (!unit.ok()) {
                    probe->parse_error = H264Error::malformed;
                    probe->status = E_INVALIDARG;
                    frame.error = Mp4DecodeError::stream;
                    return frame;
                }
                if (budget && submissions >= budget) {
                    frame.error = Mp4DecodeError::needs_service;
                    return frame;
                }
            }
            u32 capacity = 0;
            if (u8* input = codec_session_input(s->session, &capacity, 0)) {
                if (unit.error == Mp4DemuxError::end_of_stream) {
                    s->end_queued = true;
                    if (!codec_session_queue(s->session, 0, 0, true)) output = CodecOutput::failed;
                } else {
                    const u32 bytes = write_unit(s, unit.bytes, input, capacity);
                    if (!bytes) {
                        probe->parse_error = H264Error::malformed;
                        probe->status = E_INVALIDARG;
                        frame.error = Mp4DecodeError::stream;
                        return frame;
                    }
                    const i64 queued = unit.presentation_time_us_signed + s->wrap_offset_us;
                    s->meta[s->units % kUnitMetaCount] = {unit.presentation_time_us_signed, unit.duration_us, queued,
                                                          s->fed_loop};
                    // A unit of no duration still ends after it starts: the next loop's times stay apart.
                    const i64 end = queued + static_cast<i64>(unit.duration_us ? unit.duration_us : 1);
                    if (end > s->queued_end_us) s->queued_end_us = end;
                    if (!codec_session_queue(s->session, bytes, queued)) output = CodecOutput::failed;
                    ++s->units;
                    ++s->fed_in_loop;
                    ++submissions;
                    if (s->fragmented) {
                        if (!mp4_fragment_source_commit(s->fragmented)) {
                            probe->status = E_UNEXPECTED;
                            frame.error = Mp4DecodeError::stream;
                            return frame;
                        }
                        ++s->demux.sample_index;
                    } else {
                        copy_value(&s->demux, next);
                    }
                }
                if (output == CodecOutput::none) continue;
            }
        }
        // Every unit's picture is out: the end, whether or not the decoder marks it (the emulator's HEVC decoder never
        // does).
        if (output == CodecOutput::none && s->end_queued && s->pictures >= s->units)
            output = CodecOutput::ended;
        // Nothing to give the decoder (its input is full, or the movie is all in): wait for its next picture.
        if (output == CodecOutput::none) {
            output = codec_session_picture(s->session, held, kPictureWaitMs, &picture);
            waited += kPictureWaitMs;
            if (output == CodecOutput::none && waited < kStallMs) continue;
        }
        if (output == CodecOutput::picture) {
            const Meta* meta = picture_meta(*s, picture.timestamp_us);
            const u32 loop = meta ? meta->loop : s->read_loop;
            // A picture of a loop the reads left (a rewind before its end): dropped.
            if (loop < s->read_loop) continue;
            // The next loop's first picture: the read loop has ended, and the picture waits for the rewind.
            if (loop > s->read_loop) {
                s->early = picture;
                s->early_held = true;
                frame.error = Mp4DecodeError::end_of_stream;
                return frame;
            }
            probe->status = S_OK;
            return output_frame(s, picture);
        }
        if (output == CodecOutput::ended) {
            frame.error = Mp4DecodeError::end_of_stream;
            return frame;
        }
        probe->status = E_FAIL;
        frame.error = Mp4DecodeError::sample;
        return frame;
    }
}

void release_movie(H264GpuDecoder* probe) noexcept {
    if (auto* s = static_cast<State*>(probe->state)) {
        codec_session_destroy(s->session);
        pages_release(s, s->allocation);
    }
    reset_value(probe);
}

// Releases a refused movie and keeps the reason in the probe: `status`, the parse error and the demux error. False.
bool refuse(H264GpuDecoder* probe, i32 status) noexcept {
    const H264Error parse_error = probe->parse_error;
    const Mp4DemuxError demux_error = probe->demux_error;
    release_movie(probe);
    probe->status = status;
    probe->parse_error = parse_error;
    probe->demux_error = demux_error;
    return false;
}

// The decoder of a movie whose container and first picture were accepted; false (with the reason in probe->status)
// when the device has no decoder for it or the decoder refuses it.
bool open_session(H264GpuDecoder* probe, State* s, GpuDevice* device, GpuStreamCodec codec, u32 width,
                  u32 height) noexcept {
    s->device = device;
    s->last_slot = 255;
    s->width = width;
    s->height = height;
    s->session = codec_session_create(device, codec, width, height, false);
    // The CDD requires an H.264 decoder of every Android device: one that does not open refuses the movie.
    if (!s->session)
        return refuse(probe, codec == GpuStreamCodec::h264 ? DXGI_ERROR_UNSUPPORTED : kVideoDecoderMissing);
    probe->status = S_OK;
    s->frame = {nullptr, 0, 0, 0, width, height, false, false, s->demux.rotation, {}};
    return true;
}

} // namespace

void h264_gpu_decoder_release(H264GpuDecoder* probe) noexcept { release_movie(probe); }

#include "../h264_movie_shared.inc"

namespace {

bool initialize_decoder(H264GpuDecoder* probe, ConstSlice<u8> encoded, GpuDevice* device,
                        Mp4SourceAvailability availability, Mp4FragmentSource* fragmented) noexcept {
    usize allocation = 0;
    State* s = open_movie(probe, encoded, availability, fragmented, &allocation);
    if (!s) return false;
    s->allocation = allocation;
    if (probe->parse_error != H264Error::none) return refuse(probe, E_INVALIDARG);
    return open_session(probe, s, device, GpuStreamCodec::h264, s->picture.sps.width, s->picture.sps.height);
}

} // namespace

Mp4DecodedFrame h264_gpu_decoder_read(H264GpuDecoder* probe, u32 max_submissions) noexcept {
    return read_movie(probe, max_submissions);
}

// The decoder runs beside the calling thread and is waited for inside a read: no device backpressure is reported.
bool h264_gpu_decoder_busy(const H264GpuDecoder&) noexcept { return false; }

bool h264_gpu_decoder_wait(H264GpuDecoder*, u32) noexcept { return true; }

bool hevc_gpu_decoder_initialize(H264GpuDecoder* handle, ConstSlice<u8> encoded, GpuDevice* device,
                                 Mp4SourceAvailability availability) noexcept {
    // A progressive source is borrowed in place; its owner outlives release.
    const bool borrowed = availability.available != nullptr;
    constexpr u32 offset = (sizeof(State) + 15u) & ~15u;
    const usize allocation = usize{offset} + (borrowed ? 0 : encoded.count);
    auto* s = static_cast<State*>(commit_pages(allocation));
    if (!s) {
        handle->status = E_OUTOFMEMORY;
        return false;
    }
    handle->state = s;
    s->allocation = allocation;
    s->is_hevc = true;
    s->output.leased = 255;
    const u8* owned = encoded.data;
    if (!borrowed) {
        copy_bytes(reinterpret_cast<u8*>(s) + offset, encoded.data, encoded.count);
        owned = reinterpret_cast<u8*>(s) + offset;
    }
    handle->demux_error = hevc_demux_initialize(&s->demux, {owned, encoded.count}, availability);
    HevcError error = handle->demux_error == Mp4DemuxError::none ? HevcError::none : HevcError::malformed;
    if (error == HevcError::none) {
        Mp4Demuxer cursor;
        copy_value(&cursor, s->demux);
        const Mp4AccessUnit unit = mp4_demux_next_ready(&cursor);
        u8 pps{};
        error = unit.ok() ? hevc_picture_parameter_id(unit.bytes, s->demux.nal_length_bytes, &pps)
                          : HevcError::malformed;
        if (error == HevcError::none)
            error = hevc_select_parameters(hevc_demux_hvcc(s->demux), pps, &s->hevc);
        HevcPicture picture;
        if (error == HevcError::none) error = hevc_parse_picture(unit.bytes, s->hevc, &picture);
        if (error == HevcError::none && !picture.irap) error = HevcError::unsupported;
    }
    const auto& a = s->hevc.sps;
    s->display = video_display_rotated(video_display_extent(a.width, a.height, a.sar_width, a.sar_height),
                                       s->demux.rotation);
    // HEVC Main only, as on the other systems (the shared parsers refuse Main 10).
    if (error == HevcError::none && (a.profile != 1 || !s->display.width || !gpu_video_frame_visible_valid(a.width, a.height)))
        error = HevcError::unsupported;
    handle->parse_error = static_cast<H264Error>(static_cast<u8>(error));
    if (error != HevcError::none) return refuse(handle, E_INVALIDARG);
    return open_session(handle, s, device, GpuStreamCodec::h265, a.width, a.height);
}

Mp4DecodedFrame hevc_gpu_decoder_read(H264GpuDecoder* handle, u32 max_submissions) noexcept {
    return read_movie(handle, max_submissions);
}

void hevc_gpu_decoder_release(H264GpuDecoder* handle) noexcept { release_movie(handle); }

#include "../hevc_movie_shared.inc"

Mp4DemuxError hevc_gpu_decoder_seek(H264GpuDecoder* handle, i64 target, Mp4SeekPoint* point) noexcept {
    auto* s = static_cast<State*>(handle->state);
    if (!s || s->output.leased != 255) return Mp4DemuxError::invalid_input;
    Mp4Demuxer next;
    copy_value(&next, s->demux);
    Mp4SeekPoint selected{};
    const Mp4DemuxError result = hevc_demux_seek_sync(&next, target, &selected);
    if (result != Mp4DemuxError::none) return result;
    copy_value(&s->demux, next);
    reset_decoding(s);
    handle->status = S_OK;
    handle->parse_error = H264Error::none;
    *point = selected;
    return result;
}

bool hevc_gpu_decoder_seek_start(H264GpuDecoder* handle) noexcept {
    auto* s = static_cast<State*>(handle->state);
    if (!s || s->output.leased != 255) return false;
    Mp4Demuxer cursor;
    copy_value(&cursor, s->demux);
    mp4_demux_reset(&cursor);
    if (!cursor.ready) return false;
    copy_value(&s->demux, cursor);
    reset_decoding(s);
    handle->status = S_OK;
    handle->parse_error = H264Error::none;
    return true;
}

bool hevc_gpu_decoder_wait(H264GpuDecoder* handle, u32) noexcept { return handle->state != nullptr; }

} // namespace maicord
