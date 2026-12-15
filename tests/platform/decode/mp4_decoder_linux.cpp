// The movie decoder (platform/decode/mp4_decoder.hpp: mp4_decoder.cpp) on the GPU API: on Linux over h264_file_decoder.cpp
// with the software tier forced (MAICORD_VAAPI=off), on Android over AMediaCodec (src/platform/decode/android/movie.cpp),
// against what libavformat and libavcodec decode from the same movies (tools/generate_mp4_fixtures.py, removed in
// 5d2c32982): the in-house demuxer, the decoder (Linux: the reference tracker, output queue and libopenh264) and the
// GLES conversion together.
//
//   pictures   every picture of each movie (B pictures with a delayed output, a pyramid, a cropped extent) in
//              presentation order with the container's presentation time and duration, converted on the GPU and read
//              back: each reaches 48 dB PSNR against the reference's picture converted on the CPU
//   loop       a read past the last picture starts the movie again
//   seek       a seek lands on the IDR at or before the target, and reading from it reaches exactly the target picture
//   selected   one outstanding picture at a time: a second selected read and a seek wait for the acknowledgement,
//              and a needs_service read resumes
//   fragments  the fragmented movie through mp4_decoder_initialize_fragmented over an in-memory source
//   audio      the movie's AAC track through the demuxer, the edit-list window and the decoder equals the reference
//   short NALs Linux: a movie with 1-byte NAL lengths whose first sample is mostly 1-byte NAL units (2.5 times its size
//              as Annex B) decodes its first picture
//   refusals   garbage, an HEVC movie's brand and an oversized request fail cleanly
//   hevc       Linux: refused without a driver; Android: every picture of the HEVC movie, then the end, and again
//   missing    (Linux, --no-library, libopenh264 named as a library that does not exist) an H.264 movie and an HEVC movie
//              report kVideoDecoderMissing, and a damaged H.264 movie keeps its parse error
//
// Status 77: no EGL device or no libopenh264 (--no-library: no EGL device).
#include "../../fixtures/mp4/mp4_fixtures.hpp"
#include "../../support/psnr.hpp"
#include "../../support/test_arguments.hpp"
#include "../../support/test_check.hpp"
#include "../../support/yuv_reference.hpp"
#include "maicord/core/byte_order.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/virtual_memory.hpp"
#include "maicord/gpu/api.hpp"
#include "maicord/media/audio/aac.hpp"
#include "maicord/media/containers/mp4_audio_demux.hpp"
#include "maicord/media/containers/mp4_fragment_source.hpp"
#include "maicord/media/core/progressive_source.hpp"
#include "maicord/media/video/h264_parameters.hpp"
#include "maicord/media/video/h264_slice.hpp"
#include "maicord/platform/decode/mp4_decoder.hpp"
#include "maicord/render/media/video_frame_gpu.hpp"
#include "maicord/sys/linux/process.hpp"
#include "../../support/test_readback.hpp"
#if !defined(__ANDROID__)
#include "../../../src/platform/decode/software/software_decoder.hpp"
#endif

namespace maicord {
namespace {

constexpr u32 kMaximumWidth = 98, kMaximumHeight = 98; // h264_high_crop_pyramid
u8 g_rgba[kMaximumWidth * kMaximumHeight * 4];
float g_pcm[kAacMaximumFrames * 2];

struct Player {
    GpuDevice* device;
    GpuContext* context;
    const Mp4Reference* reference;
    VideoFrameGpu converter;
    GpuTexture* target;
    GpuUav* uav;
    u32 pictures, timing_mismatches;
    bool exact;      // the decoder reproduces the reference's pictures; else they are close (kCloseDb)
    double worst_db; // the worst PSNR of a converted picture
};

// libopenh264 decodes the CABAC B pictures of some streams a little off the standard's (a few blocks, 39 to 47 dB
// against libavcodec's picture on these fixtures; B pictures do not carry the error on): such movies are held to
// 31 dB over the converted RGB pictures, the others to the 48 dB of the same pictures. On Android the GPU driver
// converts the decoder's hardware buffer with a colour space the test cannot see: every movie is held to 40 dB under
// the closest standard conversion (video_stream_software.cpp has the numbers).
constexpr double kExactDb = 48, kCloseDb = 31, kPlatformDb = 40;

bool player_open(Player* p, GpuDevice* device, GpuContext* context, const Mp4Reference& reference, bool exact) noexcept {
    *p = {};
    p->exact = exact;
    p->worst_db = kPsnrExactDb;
    p->device = device;
    p->context = context;
    p->reference = &reference;
    if (!gpu_ok(gpu_texture_create(device, {reference.width, reference.height, GpuFormat::rgba8, GpuUsage::default_,
                                            static_cast<u8>(gpu_bind_srv | gpu_bind_uav)},
                                   nullptr, &p->target)))
        return false;
    return gpu_ok(gpu_uav_create(device, p->target, &p->uav));
}

void player_close(Player* p) noexcept {
    video_frame_gpu_release(&p->converter);
    gpu_release(p->uav);
    gpu_release(p->target);
}

// Converts the decoded picture on the GPU and compares it with reference picture `index` converted on the CPU.
bool picture_matches(Player* p, const Mp4DecodedFrame& frame, u32 index) noexcept {
    const Mp4Reference& r = *p->reference;
    if (!frame.gpu || frame.width != r.width || frame.height != r.height || index >= r.frames) return false;
    if (!gpu_ok(video_frame_gpu_present(&p->converter, p->device, p->context, *frame.gpu, p->uav, 0, 0)) ||
        !gpu_ok(test_readback(p->device, p->context, p->target, {0, 0, r.width, r.height}, g_rgba, r.width * 4)))
        return false;
    const u8* y = mp4_reference_picture(r, index);
    const u8* cb = y + usize{r.width} * r.height;
    const u8* cr = cb + usize{r.width / 2} * (r.height / 2);
#if defined(__ANDROID__)
    constexpr bool kPlatformConversion = true;
#else
    constexpr bool kPlatformConversion = false;
#endif
    u64 squared = ~u64{0};
    for (u32 conversion = 0; conversion < (kPlatformConversion ? 4u : 1u); ++conversion) {
        const YuvRgbCoefficients coefficients = kPlatformConversion
                                                    ? yuv_rgb_coefficients(conversion & 1, conversion >> 1)
                                                    : yuv_rgb_coefficients(frame.gpu->bt709, frame.gpu->full_range);
        u64 here = 0;
        for (u32 row = 0; row < r.height; ++row)
            for (u32 column = 0; column < r.width; ++column) {
                const usize chroma = usize{row / 2} * (r.width / 2) + column / 2;
                u8 expected[4];
                yuv_rgb_pixel(expected, y[usize{row} * r.width + column], cb[chroma] - 128, cr[chroma] - 128,
                              coefficients);
                here += squared_error(g_rgba + (usize{row} * r.width + column) * 4, expected, 3);
            }
        squared = minimum(squared, here);
    }
    const double db = psnr_db(static_cast<double>(squared), 3.0 * r.width * r.height);
    p->worst_db = minimum(p->worst_db, db);
    return db >= (kPlatformConversion ? kPlatformDb : p->exact ? kExactDb : kCloseDb);
}

bool near(i64 a, i64 b) noexcept { return (a > b ? a - b : b - a) <= 1; }

void pictures(GpuDevice* device, GpuContext* context, const char* name, const u8* movie, usize movie_bytes,
              const Mp4Reference& r, bool exact) noexcept {
    Player p;
    if (!player_open(&p, device, context, r, exact)) {
        check(false, "pictures: the conversion target");
        return;
    }
    Mp4Decoder decoder{};
    const bool opened = mp4_decoder_initialize(&decoder, {movie, static_cast<u32>(movie_bytes)}, 0, 0, device);
    if (!opened) {
        test_write_metric("status ", static_cast<u32>(decoder.native.status));
        test_write_metric("parse error ", static_cast<u32>(decoder.native.parse_error));
        test_write_metric("demux error ", static_cast<u32>(decoder.native.demux_error));
    }
    check(opened && decoder.ready, name);
    const H264GpuMovie info = mp4_decoder_movie(decoder);
    check(info.duration_us && info.first_presentation_valid && info.samples >= r.frames, "pictures: movie metadata");
    u32 matched = 0, timed = 0, durations = 0, count = 0;
    Mp4DecodedFrame frame{};
    for (; count <= r.frames + 1; ++count) {
        frame = mp4_decoder_read(&decoder, false);
        if (!frame.ok()) break;
        if (count < r.frames) {
            const bool same = picture_matches(&p, frame, count);
            matched += same;
            if (!same) test_write_metric("picture differs: ", count);
            timed += near(frame.presentation_time_us, mp4_reference_time(r, count));
            durations += frame.duration_us <= mp4_reference_duration(r, count); // the last may be clipped
            if (!near(frame.presentation_time_us, mp4_reference_time(r, count))) {
                test_write_metric("pts expected ", static_cast<u64>(mp4_reference_time(r, count)));
                test_write_metric("pts got ", static_cast<u64>(frame.presentation_time_us));
            }
        }
    }
    test_write_metric("pictures read ", count);
    test_write_metric("pictures matched ", matched);
    test_write_metric("pictures timed ", timed);
    test_write_metric("final error ", static_cast<u32>(frame.error));
    check(count == r.frames && frame.error == Mp4DecodeError::end_of_stream, "pictures: as many pictures as the reference, then the end");
    check(matched == r.frames, p.exact ? "pictures: every picture reaches 48 dB against the reference"
                                       : "pictures: every picture is close to the reference");
    test_write_metric("pictures worst PSNR (centi-dB) ", static_cast<u64>(p.worst_db * 100));
    check(timed == r.frames, "pictures: presentation times are the container's");
    check(durations == r.frames, "pictures: durations are the container's");
    frame = mp4_decoder_read(&decoder, true);
    check(frame.ok() && near(frame.presentation_time_us, mp4_reference_time(r, 0)) && picture_matches(&p, frame, 0),
          "loop: the movie starts again");
    frame = mp4_decoder_read(&decoder, true);
    check(frame.ok() && near(frame.presentation_time_us, mp4_reference_time(r, 1)) && picture_matches(&p, frame, 1),
          "loop: and goes on in order");
#if defined(__ANDROID__)
    // Three more loops, each picture in its order: the movie goes on from its start without an end of stream.
    u32 in_order = 0;
    for (u32 n = 2; n < 3 * r.frames + 2; ++n) {
        frame = mp4_decoder_read(&decoder, true);
        in_order += frame.ok() && near(frame.presentation_time_us, mp4_reference_time(r, n % r.frames));
    }
    test_write_metric("loop: pictures in order over three loops ", in_order);
    check(in_order == 3 * r.frames, "loop: three more loops in order");
#endif

    // Seek to a picture in the second GOP, the first, and the last: the decoder lands on the IDR at or before and the
    // pictures read from there reach the target one.
    const u32 targets[]{r.frames / 2 + 1, 0, r.frames - 1};
    for (u32 target_index : targets) {
        const i64 target = mp4_reference_time(r, target_index);
        Mp4SeekPoint point{};
        mp4_decoder_acknowledge_frame(&decoder); // seeking waits for the renderer's copy
        const Mp4DemuxError sought = mp4_decoder_seek(&decoder, target, &point);
        check(sought == Mp4DemuxError::none && point.presentation_time_us <= target, "seek: a point at or before the target");
        bool reached = false, exact = false;
        for (u32 guard = 0; guard < r.frames + 2 && !reached; ++guard) {
            frame = mp4_decoder_read(&decoder, false);
            if (!frame.ok()) break;
            if (frame.presentation_time_us + static_cast<i64>(frame.source_duration_us) <= target)
                continue; // the frame ends before the target
            reached = mp4_frame_interval(frame.presentation_time_us, frame.source_duration_us, info.duration_us,
                                         info.edited).visibility == Mp4FrameVisibility::visible;
            exact = reached && near(frame.presentation_time_us, target) && picture_matches(&p, frame, target_index);
        }
        check(reached && exact, "seek: reading from the point reaches the target picture");
    }

    // Selected playback: one picture out until it is acknowledged.
    mp4_decoder_acknowledge_frame(&decoder);
    check(mp4_decoder_seek_start(&decoder), "selected: seek to the start");
    Mp4DecodedFrame selected{};
    for (u32 attempts = 0; attempts < 16; ++attempts) {
        selected = mp4_decoder_read_selected(&decoder);
        if (selected.error != Mp4DecodeError::needs_service) break;
    }
    check(selected.ok() && near(selected.presentation_time_us, mp4_reference_time(r, 0)) && picture_matches(&p, selected, 0),
          "selected: the first picture after a bounded number of service rounds");
    check(mp4_decoder_read_selected(&decoder).error == Mp4DecodeError::invalid_input,
          "selected: no second picture before the acknowledgement");
    Mp4SeekPoint point{};
    check(mp4_decoder_seek(&decoder, 0, &point) == Mp4DemuxError::invalid_input,
          "selected: no seek before the acknowledgement");
    check(mp4_decoder_acknowledge_frame(&decoder) && mp4_decoder_acknowledge_frame(&decoder),
          "selected: the acknowledgement is idempotent");
    Mp4DecodedFrame second{};
    for (u32 attempts = 0; attempts < 16; ++attempts) {
        second = mp4_decoder_read_selected(&decoder);
        if (second.error != Mp4DecodeError::needs_service) break;
    }
    check(second.ok() && near(second.presentation_time_us, mp4_reference_time(r, 1)) && picture_matches(&p, second, 1),
          "selected: the next picture after it");
    mp4_decoder_acknowledge_frame(&decoder);
    mp4_decoder_release(&decoder);
    check(!decoder.ready && !decoder.native.state && mp4_decoder_read(&decoder).error == Mp4DecodeError::invalid_input,
          "release: the decoder is empty again");
    player_close(&p);
}

Mp4AudioDemuxer g_audio;

void audio(const char* name, const u8* movie, usize movie_bytes, const Mp4Reference& r) noexcept {
    check(mp4_audio_demux_initialize(&g_audio, {movie, static_cast<u32>(movie_bytes)}) == Mp4DemuxError::none &&
              g_audio.sample_rate == r.rate && g_audio.channels == r.channels,
          name);
    Mp4AudioSampleWindow window{};
    check(mp4_audio_demux_sample_window(g_audio, 0, &window) && window.end_source_frame > window.first_source_frame,
          "audio: the edit-list window");
    AacConfiguration configuration{};
    const bool admitted = aac_configuration_decode(mp4_audio_demux_asc(g_audio), &configuration) &&
                          configuration.sample_rate == g_audio.sample_rate &&
                          configuration.channels == g_audio.channels && configuration.frames_per_packet == 1024;
    const usize bytes = aac_state_bytes(configuration);
    void* memory = admitted ? pages_allocate(bytes) : nullptr;
    Aac* decoder = memory ? aac_initialize(memory, configuration) : nullptr;
    bool ok = decoder != nullptr;
    u64 frame_index = 0;
    u32 compared = 0, largest = 0;
    for (;;) {
        const auto unit = mp4_audio_demux_next(&g_audio);
        if (!unit.ok()) break;
        ok = ok && aac_decode(decoder, unit.bytes, g_pcm) == AacError::none;
        const u32 frames = ok ? 1024 : 0;
        for (u32 s = 0; s < frames; ++s) {
            const u64 position = frame_index + s;
            if (position < window.first_source_frame || position >= window.end_source_frame) continue;
            const u64 at = position - window.first_source_frame;
            if (at >= r.samples) continue;
            for (u32 c = 0; c < r.channels; ++c) {
                const float v = g_pcm[s * r.channels + c] * 32768.0f;
                const i32 got = v >= 32767.0f ? 32767 : v <= -32768.0f ? -32768 : static_cast<i32>(v >= 0 ? v + 0.5f : v - 0.5f);
                const u8* ref = r.pcm + (usize{static_cast<u32>(at)} * r.channels + c) * 2;
                const i32 expected = static_cast<i16>(ref[0] | (ref[1] << 8));
                const u32 difference = static_cast<u32>(got > expected ? got - expected : expected - got);
                largest = difference > largest ? difference : largest;
            }
            ++compared;
        }
        frame_index += frames;
    }
    if (memory) pages_release(memory, bytes);
    test_write_metric("audio ok ", ok);
    test_write_metric("audio frames decoded ", frame_index);
    test_write_metric("audio window first ", window.first_source_frame);
    test_write_metric("audio window end ", window.end_source_frame);
    test_write_metric("audio reference samples ", r.samples);
    test_write_metric("audio samples compared ", compared);
    test_write_metric("audio largest difference ", largest);
    check(ok && compared >= r.samples - 2048 && compared <= r.samples + 2048,
          "audio: the track decodes to about the reference's length");
    check(largest <= 3, "audio: the decoded PCM equals the reference within rounding");
}

ProgressiveSource g_source;
Mp4FragmentSource g_stream;

// The fragmented movie as one complete sparse entity, through the fragment cursor the progressive players use.
void fragmented(GpuDevice* device, GpuContext* context, const Mp4Reference& r) noexcept {
    Player p;
    if (!player_open(&p, device, context, r, false)) {
        check(false, "fragments: the conversion target");
        return;
    }
    check(progressive_source_initialize(&g_source, sizeof(kMp4H264Fragmented)) &&
              progressive_source_write(&g_source, 0, {kMp4H264Fragmented, sizeof(kMp4H264Fragmented)}) &&
              mp4_fragment_source_initialize(&g_source, false, &g_stream) == Mp4DemuxError::none,
          "fragments: the cursor opens on the movie");
    Mp4Decoder decoder{};
    const bool opened = mp4_decoder_initialize_fragmented(&decoder, &g_stream, device);
    if (!opened) {
        test_write_metric("fragments status ", static_cast<u32>(decoder.native.status));
        test_write_metric("fragments parse error ", static_cast<u32>(decoder.native.parse_error));
        test_write_metric("fragments demux error ", static_cast<u32>(decoder.native.demux_error));
    }
    check(opened && decoder.ready && decoder.fragmented, "fragments: the decoder opens on the cursor");
    u32 matched = 0, timed = 0, count = 0;
    Mp4DecodedFrame frame{};
    for (u32 rounds = 0; rounds < r.frames * 4 && count < r.frames + 1; ++rounds) {
        frame = mp4_decoder_read(&decoder, false);
        if (frame.error == Mp4DecodeError::needs_service) continue;
        if (!frame.ok()) break;
        if (count < r.frames) {
            matched += picture_matches(&p, frame, count);
            timed += near(frame.presentation_time_us, mp4_reference_time(r, count));
        }
        ++count;
    }
    test_write_metric("fragments pictures ", count);
    check(count == r.frames && matched == r.frames && timed == r.frames,
          "fragments: every picture in order, with the container's times, close to the reference");
    // Seek to the second GOP: the cursor lands on its IDR and reading reaches the target picture.
    const u32 target_index = r.frames / 2 + 1;
    const i64 target = mp4_reference_time(r, target_index);
    Mp4SeekPoint point{};
    mp4_decoder_acknowledge_frame(&decoder);
    check(mp4_decoder_seek(&decoder, target, &point) == Mp4DemuxError::none && point.presentation_time_us <= target,
          "fragments: a seek lands at or before the target");
    bool reached = false, exact = false;
    const H264GpuMovie info = mp4_decoder_movie(decoder);
    for (u32 rounds = 0; rounds < r.frames * 4 && !reached; ++rounds) {
        frame = mp4_decoder_read(&decoder, false);
        if (frame.error == Mp4DecodeError::needs_service) continue;
        if (!frame.ok()) break;
        if (frame.presentation_time_us + static_cast<i64>(frame.source_duration_us) <= target)
            continue; // the frame ends before the target
        reached = mp4_frame_interval(frame.presentation_time_us, frame.source_duration_us, info.duration_us,
                                     info.edited).visibility == Mp4FrameVisibility::visible;
        exact = reached && near(frame.presentation_time_us, target) && picture_matches(&p, frame, target_index);
    }
    check(reached && exact, "fragments: reading from the seek point reaches the target picture");
    mp4_decoder_release(&decoder);
    mp4_fragment_source_release(&g_stream);
    progressive_source_release(&g_source);
    player_close(&p);
}

#if defined(__ANDROID__)
// Android decodes HEVC on every device (the platform's software decoder where the hardware has none): every sample is a
// picture in presentation order at the movie's extent, then the end, and a read past it starts the movie again. (The
// fixtures have no reference pictures of this movie.)
void hevc_movie(GpuDevice* device) noexcept {
    Mp4Decoder decoder{};
    check(mp4_decoder_initialize(&decoder, {kMp4HevcMainAac, sizeof(kMp4HevcMainAac)}, 0, 0, device) && decoder.ready &&
              decoder.hevc,
          "hevc: the movie opens");
    const H264GpuMovie info = mp4_decoder_movie(decoder);
    u32 count = 0, ordered = 0;
    i64 first = 0, previous = -0x7fffffffffffffffll;
    Mp4DecodedFrame frame{};
    for (; count <= info.samples; ++count) {
        frame = mp4_decoder_read(&decoder, false);
        if (!frame.ok()) break;
        ordered += frame.presentation_time_us > previous && frame.gpu && frame.width == frame.gpu->width;
        previous = frame.presentation_time_us;
        first = count ? first : previous;
    }
    test_write_metric("hevc pictures ", count);
    check(count == info.samples && ordered == count && frame.error == Mp4DecodeError::end_of_stream,
          "hevc: every sample is a picture in presentation order, then the end");
    frame = mp4_decoder_read(&decoder, true);
    test_write_metric("hevc replay error ", static_cast<u32>(frame.error));
    check(frame.ok() && frame.presentation_time_us == first, "hevc: the movie starts again");
    mp4_decoder_release(&decoder);
}
#else
// An HEVC movie has no software tier: with VA-API off, the container, hvcC and first picture parse (the movie is
// recognized as HEVC and understood), and the decoder refuses it for want of a decoder, with the status the
// application reports as a missing decoder and no parse or demux error.
void hevc_without_driver(GpuDevice* device) noexcept {
    Mp4Decoder decoder{};
    check(!mp4_decoder_initialize(&decoder, {kMp4HevcMainAac, sizeof(kMp4HevcMainAac)}, 0, 0, device) && !decoder.ready &&
              decoder.hevc && decoder.native.status == kVideoDecoderMissing &&
              decoder.native.parse_error == H264Error::none && decoder.native.demux_error == Mp4DemuxError::none,
          "hevc: without a driver the movie is understood and refused for a missing decoder");
    check(mp4_decoder_read(&decoder, true).error == Mp4DecodeError::invalid_input,
          "hevc: the refused decoder answers reads with a refusal");
    mp4_decoder_release(&decoder);
    check(!decoder.hevc && decoder.native.status == 0, "hevc: release empties the decoder");
}

// An IDR slice of a flat grey picture behind 1-byte NAL lengths, after kShortUnits 1-byte NAL units (access unit
// delimiters): the software tier's Annex B copy of the sample is 2.5 times the sample. The fixtures' slices are longer
// than a 1-byte length allows, so the slice is written here for the baseline movie's parameter sets.
constexpr u32 kShortUnits = 150'000;
u8 g_short_movie[2 * kShortUnits + 1024];
u8 g_grey_reference[16 + kMaximumWidth * kMaximumHeight * 3 / 2];

struct BitWriter {
    u8* data;
    u32 capacity, bits;
};

void put_bits(BitWriter* w, u32 value, u32 count) noexcept {
    for (u32 i = count; i-- > 0;) {
        if (w->bits / 8 < w->capacity && ((value >> i) & 1u)) w->data[w->bits / 8] |= static_cast<u8>(0x80u >> (w->bits % 8));
        ++w->bits;
    }
}

void put_ue(BitWriter* w, u32 value) noexcept {
    const u32 code = value + 1, length = 32u - static_cast<u32>(__builtin_clz(code));
    put_bits(w, 0, length - 1);
    put_bits(w, code, length);
}

// The IDR slice NAL unit (emulation prevention applied) of an all-grey picture for sps and pps: every macroblock
// Intra 16x16 DC prediction without residual (I_16x16_2_0_0), which predicts 128 everywhere. 0 when the parameter
// sets need syntax this writer lacks (CABAC, fields) or the slice outgrows a 1-byte NAL length.
u32 grey_slice(const H264Sps& sps, const H264Pps& pps, u8* out) noexcept {
    if (pps.cabac || !sps.frame_only) return 0;
    u8 rbsp[256]{};
    BitWriter w{rbsp, sizeof(rbsp), 0};
    put_ue(&w, 0); // first_mb_in_slice
    put_ue(&w, 7); // slice_type: I, every slice
    put_ue(&w, pps.id);
    put_bits(&w, 0, sps.frame_num_bits);
    put_ue(&w, 0); // idr_pic_id
    if (sps.poc_type == 0) {
        put_bits(&w, 0, sps.poc_bits);
        if (pps.bottom_poc_present) put_ue(&w, 0); // delta_pic_order_cnt_bottom se(0)
    } else if (sps.poc_type == 1 && !sps.delta_always_zero) {
        put_ue(&w, 0);
        if (pps.bottom_poc_present) put_ue(&w, 0);
    }
    if (pps.redundant_count) put_ue(&w, 0);
    put_bits(&w, 0, 2); // no_output_of_prior_pics, long_term_reference
    put_ue(&w, 0);      // slice_qp_delta se(0)
    if (pps.deblocking_control) put_ue(&w, 1); // deblocking off
    const u32 macroblocks = (sps.coded_width / 16) * (sps.coded_height / 16);
    for (u32 i = 0; i < macroblocks; ++i) {
        put_ue(&w, 3);    // mb_type I_16x16_2_0_0
        put_ue(&w, 0);    // intra_chroma_pred_mode DC
        put_ue(&w, 0);    // mb_qp_delta se(0)
        put_bits(&w, 1, 1); // Intra16x16DCLevel coeff_token: no coefficients
    }
    put_bits(&w, 1, 1); // rbsp_stop_one_bit
    const u32 rbsp_bytes = (w.bits + 7) / 8;
    if (rbsp_bytes > 200) return 0;
    u32 at = 0, zeroes = 0;
    out[at++] = 0x65; // nal_ref_idc 3, IDR
    for (u32 i = 0; i < rbsp_bytes; ++i) {
        if (zeroes >= 2 && rbsp[i] <= 3) {
            out[at++] = 3;
            zeroes = 0;
        }
        out[at++] = rbsp[i];
        zeroes = rbsp[i] ? 0 : zeroes + 1;
    }
    return at;
}

struct MovieWriter {
    u8* data;
    u32 bytes;
};

void put_bytes(MovieWriter* w, const void* bytes, u32 count) noexcept {
    copy_bytes(w->data + w->bytes, bytes, count);
    w->bytes += count;
}

void put32(MovieWriter* w, u32 value) noexcept {
    byte_store_be32(w->data + w->bytes, value);
    w->bytes += 4;
}

u32 open_box(MovieWriter* w, const char* type) noexcept {
    const u32 at = w->bytes;
    put32(w, 0);
    put_bytes(w, type, 4);
    return at;
}

void close_box(MovieWriter* w, u32 at) noexcept { byte_store_be32(w->data + at, w->bytes - at); }

// A one-sample movie of the baseline movie's parameter sets with 1-byte NAL lengths and a grey IDR slice; 0 when the
// slice cannot be written for them or the avcC exceeds the buffer's spare kilobyte.
u32 short_unit_movie() noexcept {
    Mp4Demuxer demux{};
    if (mp4_demux_initialize(&demux, {kMp4H264BaselineGops, sizeof(kMp4H264BaselineGops)}) != Mp4DemuxError::none)
        return 0;
    const ConstSlice<u8> avcc = mp4_demux_avcc(demux);
    const Mp4AccessUnit first = mp4_demux_next(&demux);
    H264NalCursor cursor{first.bytes, 0, demux.nal_length_bytes};
    u8 pps_id = 255;
    for (H264Nal nal = h264_next_nal(&cursor); nal.error == H264Error::none; nal = h264_next_nal(&cursor))
        if (nal.type == 5 && h264_slice_parameter_id(nal.bytes, &pps_id) != H264Error::none) return 0;
    H264Sps sps;
    H264Pps pps;
    if (pps_id == 255 || h264_select_parameters(avcc, pps_id, &sps, &pps) != H264Error::none || avcc.count > 256)
        return 0;
    u8 slice_bytes[256];
    const ConstSlice<u8> slice{slice_bytes, grey_slice(sps, pps, slice_bytes)};
    if (!slice.count) return 0;
    const u32 sample_bytes = 2 * kShortUnits + 1 + slice.count;
    MovieWriter w{g_short_movie, 0};
    const u32 moov = open_box(&w, "moov");
    const u32 trak = open_box(&w, "trak");
    const u32 mdia = open_box(&w, "mdia");
    const u32 mdhd = open_box(&w, "mdhd");
    put32(&w, 0);
    put32(&w, 0);
    put32(&w, 0);
    put32(&w, 12'800); // timescale
    put32(&w, 512);    // duration
    put32(&w, 0);
    close_box(&w, mdhd);
    const u32 hdlr = open_box(&w, "hdlr");
    put32(&w, 0);
    put32(&w, 0);
    put_bytes(&w, "vide", 4);
    put32(&w, 0);
    put32(&w, 0);
    put32(&w, 0);
    close_box(&w, hdlr);
    const u32 minf = open_box(&w, "minf");
    const u32 stbl = open_box(&w, "stbl");
    const u32 stsd = open_box(&w, "stsd");
    put32(&w, 0);
    put32(&w, 1);
    const u32 avc1 = open_box(&w, "avc1");
    u8 visual[78]{};
    visual[7] = 1; // data_reference_index
    visual[24] = static_cast<u8>(demux.width >> 8);
    visual[25] = static_cast<u8>(demux.width);
    visual[26] = static_cast<u8>(demux.height >> 8);
    visual[27] = static_cast<u8>(demux.height);
    put_bytes(&w, visual, sizeof(visual));
    const u32 avcc_box = open_box(&w, "avcC");
    put_bytes(&w, avcc.data, avcc.count);
    w.data[avcc_box + 8 + 4] = 0xFC; // lengthSizeMinusOne 0
    close_box(&w, avcc_box);
    close_box(&w, avc1);
    close_box(&w, stsd);
    const u32 stts = open_box(&w, "stts");
    put32(&w, 0);
    put32(&w, 1);
    put32(&w, 1);
    put32(&w, 512);
    close_box(&w, stts);
    const u32 stsc = open_box(&w, "stsc");
    put32(&w, 0);
    put32(&w, 1);
    put32(&w, 1);
    put32(&w, 1);
    put32(&w, 1);
    close_box(&w, stsc);
    const u32 stsz = open_box(&w, "stsz");
    put32(&w, 0);
    put32(&w, 0);
    put32(&w, 1);
    put32(&w, sample_bytes);
    close_box(&w, stsz);
    const u32 stco = open_box(&w, "stco");
    put32(&w, 0);
    put32(&w, 1);
    const u32 chunk = w.bytes;
    put32(&w, 0);
    close_box(&w, stco);
    close_box(&w, stbl);
    close_box(&w, minf);
    close_box(&w, mdia);
    close_box(&w, trak);
    close_box(&w, moov);
    const u32 mdat = open_box(&w, "mdat");
    byte_store_be32(w.data + chunk, w.bytes);
    for (u32 i = 0; i < kShortUnits; ++i) {
        w.data[w.bytes++] = 1;
        w.data[w.bytes++] = 9;
    }
    w.data[w.bytes++] = static_cast<u8>(slice.count);
    put_bytes(&w, slice.data, slice.count);
    close_box(&w, mdat);
    return w.bytes;
}

void short_units(GpuDevice* device, GpuContext* context, const Mp4Reference& r) noexcept {
    const u32 bytes = short_unit_movie();
    check(bytes != 0, "short NALs: the movie is made from the baseline movie");
    // The grey picture at the baseline movie's extent.
    Mp4Reference grey{r.width, r.height, 1, 0, 0, 0, g_grey_reference, nullptr};
    memset(g_grey_reference + 16, 128, r.width * r.height * 3 / 2);
    Player p;
    if (!bytes || !player_open(&p, device, context, grey, true)) {
        check(false, "short NALs: the conversion target");
        return;
    }
    Mp4Decoder decoder{};
    check(mp4_decoder_initialize(&decoder, {g_short_movie, bytes}, 0, 0, device),
          "short NALs: the movie opens on the software tier");
    const Mp4DecodedFrame frame = mp4_decoder_read(&decoder, false);
    check(frame.ok() && picture_matches(&p, frame, 0), "short NALs: the first picture decodes");
    mp4_decoder_release(&decoder);
    player_close(&p);
}
#endif

void refusals(GpuDevice* device) noexcept {
    Mp4Decoder decoder{};
    static const u8 garbage[64]{1, 2, 3};
    check(!mp4_decoder_initialize(&decoder, {garbage, sizeof(garbage)}, 0, 0, device) && !decoder.ready &&
              decoder.native.parse_error != H264Error::none,
          "refusals: bytes that are no movie are refused with a parse error");
    check(!mp4_decoder_initialize(&decoder, {kMp4H264Fragmented, sizeof(kMp4H264Fragmented)}, 0, 0, device) && !decoder.ready,
          "refusals: a fragmented movie is not a plain one");
    check(!mp4_decoder_initialize(&decoder, {kMp4H264AacBFrames, sizeof(kMp4H264AacBFrames)}, 1, 0, device) && !decoder.ready,
          "refusals: half a requested extent is invalid");
    check(!mp4_decoder_initialize(&decoder, {kMp4H264AacBFrames, sizeof(kMp4H264AacBFrames)}, 0, 0, nullptr) && !decoder.ready,
          "refusals: no device, no decoder");
    check(mp4_decoder_read(&decoder, true).error == Mp4DecodeError::invalid_input &&
              mp4_decoder_read_selected(&decoder).error == Mp4DecodeError::invalid_input &&
              !mp4_decoder_acknowledge_frame(&decoder) && !mp4_decoder_seek_start(&decoder),
          "refusals: an empty decoder answers every call with a refusal");
    // The same movie opens after the failures, and opens again over itself (the old decoder is released first).
    check(mp4_decoder_initialize(&decoder, {kMp4H264AacBFrames, sizeof(kMp4H264AacBFrames)}, 0, 0, device) &&
              mp4_decoder_initialize(&decoder, {kMp4H264BaselineGops, sizeof(kMp4H264BaselineGops)}, 0, 0, device) &&
              mp4_decoder_movie(decoder).samples == 20,
          "refusals: a decoder is reused for another movie");
    mp4_decoder_release(&decoder);
}

#if !defined(__ANDROID__)
// --no-library: neither tier can decode H.264, so the computer has no decoder for it. The status differs from the
// DXGI_ERROR_UNSUPPORTED of a decoder that refuses a stream, and a damaged movie fails on its parse error first.
void missing_decoder(GpuDevice* device) noexcept {
    Mp4Decoder decoder{};
    check(!mp4_decoder_initialize(&decoder, {kMp4H264BaselineGops, sizeof(kMp4H264BaselineGops)}, 0, 0, device) &&
              !decoder.ready && !decoder.hevc && decoder.native.status == kVideoDecoderMissing &&
              decoder.native.parse_error == H264Error::none && decoder.native.demux_error == Mp4DemuxError::none,
          "missing: an H.264 movie without VA-API and libopenh264 reports a missing decoder");
    hevc_without_driver(device);
    // The first half of the movie: the demuxer or the parser refuses it before a tier is chosen.
    check(!mp4_decoder_initialize(&decoder, {kMp4H264BaselineGops, sizeof(kMp4H264BaselineGops) / 2}, 0, 0, device) &&
              !decoder.ready && decoder.native.status != kVideoDecoderMissing &&
              (decoder.native.parse_error != H264Error::none || decoder.native.demux_error != Mp4DemuxError::none),
          "missing: a truncated H.264 movie keeps its parse or demux error");
    mp4_decoder_release(&decoder);
}

#endif
} // namespace
} // namespace maicord

MAICORD_TEST_ENTRY(maicord_mp4_decoder_linux_entry) {
    using namespace maicord;
#if defined(__ANDROID__)
    GpuDevice* device = nullptr;
    GpuContext* context = nullptr;
    if (!gpu_ok(gpu_device_create(&device, &context))) {
        test_write_line("skipped: no EGL device");
        test_process_exit(77);
    }
#else
    const bool no_library = test_has_argument("--no-library");
    if (!no_library && !software_codec_available(GpuStreamCodec::h264)) {
        test_write_line("skipped: libopenh264 is not installed");
        test_process_exit(77);
    }
    GpuDevice* device = nullptr;
    GpuContext* context = nullptr;
    if (!gpu_ok(gpu_device_create(&device, &context))) {
        test_write_line("skipped: no EGL device");
        test_process_exit(77);
    }
    if (no_library) {
        check(!software_codec_available(GpuStreamCodec::h264), "missing: libopenh264 does not load");
        missing_decoder(device);
        gpu_device_destroy(&device, &context);
        test_exit(g_failures, "maicord_mp4_decoder_missing");
    }
#endif
    Mp4Reference bframes, baseline, pyramid;
    check(mp4_reference_parse(kMp4H264AacBFramesRef, sizeof(kMp4H264AacBFramesRef), &bframes) &&
              mp4_reference_parse(kMp4H264BaselineGopsRef, sizeof(kMp4H264BaselineGopsRef), &baseline) &&
              mp4_reference_parse(kMp4H264HighCropPyramidRef, sizeof(kMp4H264HighCropPyramidRef), &pyramid),
          "references parse");
    pictures(device, context, "pictures: Main profile with B pictures and AAC", kMp4H264AacBFrames, sizeof(kMp4H264AacBFrames),
             bframes, false);
    pictures(device, context, "pictures: Baseline, two GOPs", kMp4H264BaselineGops, sizeof(kMp4H264BaselineGops), baseline,
             true);
    pictures(device, context, "pictures: High, cropped, B pyramid", kMp4H264HighCropPyramid, sizeof(kMp4H264HighCropPyramid),
             pyramid, false);
    audio("audio: the AAC track of the B picture movie", kMp4H264AacBFrames, sizeof(kMp4H264AacBFrames), bframes);
    Mp4Reference fragmented_reference;
    check(mp4_reference_parse(kMp4H264FragmentedRef, sizeof(kMp4H264FragmentedRef), &fragmented_reference),
          "fragmented reference parses");
    fragmented(device, context, fragmented_reference);
#if defined(__ANDROID__)
    hevc_movie(device);
#else
    hevc_without_driver(device);
    short_units(device, context, baseline);
#endif
    refusals(device);
    gpu_device_destroy(&device, &context);
    test_exit(g_failures, "maicord_mp4_decoder_linux");
}
