// The in-house AAC decoder (src/media/audio/aac.cpp: AAC-LC, SBR, PS), which playback calls directly.
//
//   configuration the audio specific configs playback admits: AAC-LC, explicit and implicit SBR and PS, the output
//                 rate and channels against the container's, and the refused ones
//   conformance   each fixture of tools/generate_aac_fixtures.py compared with libavcodec's decoder, rounded to 16 bits
//                 (rounding alone gives a mean square error of 1/12 step squared). AAC-LC (libavcodec's `aac`
//                 encoder at several bitrates, mono and stereo, 44.1 and 48 kHz, short blocks, M/S, intensity stereo,
//                 noise substitution, TNS, escape codes): largest error at most 0.55 of a PCM16 step and mean square
//                 error at most 0.1 steps squared, a PSNR of about 100 dB at full scale. A 22.05 kHz AAC-LC stream
//                 with a plain configuration is implicit HE-AAC: its core upsampled through the QMF banks, held to the
//                 same bound. HE-AAC v1 and v2 (the FDK encoder, explicit and implicit signalling): largest error at
//                 most 4 steps and mean square error at most 0.3 steps squared, a PSNR floor of 95 dB
//   containers    the fixture's packets through the MP4 demuxer and through ADTS framing
//   pulse data    a frame built here, with a pulse, against the IMDCT written out as the standard's formula
//   robustness    corrupted and truncated frames: no crash, an error value or finite output, and a decoder that
//                 recovers: the frame after a rejected one decodes exactly as if it had been dropped
#include "../../fixtures/aac/aac_fixtures.hpp"
#include "../../support/test_output.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/virtual_memory.hpp"
#include "maicord/media/audio/aac.hpp"
#include "maicord/media/containers/mp4_audio_demux.hpp"
#include "maicord/media/containers/mpeg_ts_codec.hpp"

namespace maicord {

namespace {

u32 g_failures;

void check(bool valid, const char* label) noexcept {
    test_check(&g_failures, valid, label);
}

void metric(const char* label, u64 value) noexcept {
    test_write_metric(label, value);
}

// ---- Fixtures ----------------------------------------------------------------------------------------------------

u32 load32(const u8* at) noexcept {
    return at[0] | (u32{at[1]} << 8) | (u32{at[2]} << 16) | (u32{at[3]} << 24);
}

constexpr u32 kMaximumFrames = 8;

struct Fixture {
    const char* name;
    u32 rate, channels, asc_bytes, frames, samples; // samples: per channel and frame
    bool high_efficiency;
    AacConfiguration configuration;
    const u8* asc;
    const u8* frame[kMaximumFrames];
    u32 size[kMaximumFrames];
    const u8* oracle; // frames * samples * channels little endian int16
};

bool parse(const char* name, const u8* data, usize bytes, bool high_efficiency, Fixture* out) noexcept {
    if (bytes < 20 || load32(data) != 0x4341414du)
        return false;
    *out = {};
    out->name = name;
    out->high_efficiency = high_efficiency;
    out->rate = load32(data + 4);
    out->channels = load32(data + 8);
    out->asc_bytes = load32(data + 12);
    out->frames = load32(data + 16);
    if (out->frames > kMaximumFrames || out->asc_bytes > 16)
        return false;
    usize at = 20;
    out->asc = data + at;
    if (!aac_configuration_decode({out->asc, out->asc_bytes}, &out->configuration) ||
        out->configuration.sample_rate != out->rate || out->configuration.channels != out->channels)
        return false;
    out->samples = out->configuration.frames_per_packet;
    at += (out->asc_bytes + 3) & ~3u;
    for (u32 i = 0; i < out->frames; ++i) {
        out->size[i] = load32(data + at);
        out->frame[i] = data + at + 4;
        at += 4 + ((out->size[i] + 3) & ~3u);
    }
    out->oracle = data + at;
    return at + usize{out->frames} * out->samples * out->channels * 2 == bytes;
}

float oracle_sample(const Fixture& f, u32 index) noexcept {
    const u32 raw = f.oracle[index * 2] | (u32{f.oracle[index * 2 + 1]} << 8);
    return static_cast<float>(static_cast<i16>(static_cast<u16>(raw)));
}

struct Difference {
    float maximum;
    double square_sum;
    u32 count;
};

// Accumulates the difference of one frame's decoded float samples (channels interleaved) from the reference.
void compare(const Fixture& f, u32 frame, const float* pcm, Difference* diff) noexcept {
    const u32 samples = f.samples * f.channels;
    for (u32 i = 0; i < samples; ++i) {
        const float error = pcm[i] * 32768.0f - oracle_sample(f, frame * samples + i);
        const float magnitude = error < 0 ? -error : error;
        if (magnitude > diff->maximum)
            diff->maximum = magnitude;
        diff->square_sum += static_cast<double>(error) * error;
        ++diff->count;
    }
}

bool within_bounds(const Fixture& f, const Difference& d) noexcept {
    return d.count && d.maximum <= (f.high_efficiency ? 4.0f : 0.55f) &&
           d.square_sum / d.count <= (f.high_efficiency ? 0.3 : 0.1);
}

// A decoder for `configuration` on fresh pages; null on failure.
Aac* open(const AacConfiguration& configuration, usize* bytes) noexcept {
    *bytes = aac_state_bytes(configuration);
    void* memory = pages_allocate(*bytes);
    return memory ? aac_initialize(memory, configuration) : nullptr;
}

alignas(64) float g_pcm[2 * 2048 + 64];

Fixture g_fixtures[12];
u32 g_fixture_count;

void load_fixtures() noexcept {
    struct Entry {
        const char* name;
        const u8* data;
        usize bytes;
        bool high_efficiency;
    };
    const Entry entries[]{
        {"stereo44_128k", kAacStereo44, sizeof(kAacStereo44), false},
        {"mono44_64k", kAacMono44, sizeof(kAacMono44), false},
        {"stereo48_64k", kAacStereo48, sizeof(kAacStereo48), false},
        {"mono48_24k_noise", kAacMono48Noise, sizeof(kAacMono48Noise), false},
        {"stereo44_128k_transient", kAacStereo44Transient, sizeof(kAacStereo44Transient), false},
        {"stereo44_40k_joint", kAacStereo44Joint, sizeof(kAacStereo44Joint), false},
        {"stereo44_256k_loud", kAacStereo44Loud, sizeof(kAacStereo44Loud), false},
        {"mono22_32k", kAacMono22, sizeof(kAacMono22), false},
        {"he_stereo44_48k", kAacHeStereo44, sizeof(kAacHeStereo44), true},
        {"he_stereo48_32k_implicit", kAacHeStereo48Implicit, sizeof(kAacHeStereo48Implicit), true},
        {"ps_stereo44_24k", kAacPsStereo44, sizeof(kAacPsStereo44), true},
        {"ps_stereo32_16k_implicit", kAacPsStereo32Implicit, sizeof(kAacPsStereo32Implicit), true},
    };
    for (const auto& entry : entries) {
        if (parse(entry.name, entry.data, entry.bytes, entry.high_efficiency, &g_fixtures[g_fixture_count]))
            ++g_fixture_count;
        else
            check(false, "AAC fixture: the file parses");
    }
}

void conformance() noexcept {
    for (u32 index = 0; index < g_fixture_count; ++index) {
        const Fixture& f = g_fixtures[index];
        usize bytes = 0;
        Aac* decoder = open(f.configuration, &bytes);
        Difference diff{};
        bool ok = decoder != nullptr;
        for (u32 i = 0; i < f.frames && ok; ++i) {
            ok = aac_decode(decoder, {f.frame[i], f.size[i]}, g_pcm) == AacError::none;
            if (ok)
                compare(f, i, g_pcm, &diff);
        }
        if (decoder)
            pages_release(decoder, bytes);
        char label[96];
        u32 used = 0;
        for (const char* p = "AAC conformance: "; *p; ++p)
            label[used++] = *p;
        for (const char* p = f.name; *p && used + 40 < sizeof(label); ++p)
            label[used++] = *p;
        for (const char* p = " within its bound of the reference"; *p; ++p)
            label[used++] = *p;
        label[used] = 0;
        check(ok && within_bounds(f, diff), label);
        metric("  max error x1000 of a step: ", static_cast<u64>(diff.maximum * 1000.0f));
        metric("  mean square error x1e6: ", static_cast<u64>(diff.square_sum / (diff.count ? diff.count : 1) * 1e6));
    }
}

// ---- Configuration -------------------------------------------------------------------------------------------------

// What playback admits: a configuration the decoder covers whose output is the container's rate and channels.
bool admitted(ConstSlice<u8> asc, u32 rate, u32 channels) noexcept {
    AacConfiguration configuration{};
    return aac_configuration_decode(asc, &configuration) && configuration.sample_rate == rate &&
           configuration.channels == channels;
}

void configurations() noexcept {
    const u8 stereo44[]{0x12, 0x10}, mono48[]{0x11, 0x88}, absent_sbr[]{0x12, 0x10, 0x56, 0xe5, 0};
    check(admitted({stereo44, 2}, 44100, 2) && admitted({mono48, 2}, 48000, 1) && admitted({absent_sbr, 5}, 44100, 2),
          "AAC configuration: exact LC rates/channels and explicit absent-SBR extension admitted");
    const u8 he44[]{0x2b, 0x92, 0x08, 0}, he48mono[]{0x2b, 0x09, 0x88, 0}, ps44[]{0xeb, 0x8a, 0x08, 0};
    const u8 sync_he44[]{0x13, 0x90, 0x56, 0xe5, 0xa0};
    AacConfiguration c{};
    check(aac_configuration_decode({he44, 4}, &c) && c.core_sample_rate == 22050 && c.sample_rate == 44100 &&
              c.core_channels == 2 && c.channels == 2 && c.frames_per_packet == 2048 && c.sbr && !c.ps &&
              admitted({he44, 4}, 44100, 2) && admitted({sync_he44, 5}, 44100, 2) &&
              admitted({he48mono, 4}, 48000, 2),
          "AAC configuration: explicit SBR and sync SBR preserve the core clock while the PCM rate and packet frames "
          "double; a mono SBR core may carry PS and decodes to stereo");
    const u8 mono22[]{0x13, 0x88}, stereo24[]{0x13, 0x10}, absent22[]{0x13, 0x88, 0x56, 0xe5, 0}, mono32[]{0x12, 0x88};
    check(aac_configuration_decode({mono22, 2}, &c) && c.sbr && c.ps && c.core_sample_rate == 22050 &&
              c.sample_rate == 44100 && c.channels == 2 && c.frames_per_packet == 2048 &&
              admitted({stereo24, 2}, 48000, 2) && admitted({absent22, 5}, 22050, 1) && admitted({mono32, 2}, 32000, 1),
          "AAC configuration: plain AAC-LC at 24 kHz or less is implicit HE-AAC at twice the rate, a mono one stereo; "
          "signalled-absent SBR and higher rates stay AAC-LC");
    check(aac_configuration_decode({ps44, 4}, &c) && c.core_channels == 1 && c.channels == 2 && c.ps &&
              !admitted({ps44, 4}, 44100, 1) && !admitted({he44, 4}, 22050, 2),
          "AAC configuration: explicit PS has a mono core and stereo output, and the core's rate and channels are "
          "not the output's");
    const auto saved = c;
    const u8 he64[]{0x2a, 0x91, 0x08, 0}, single_rate_sbr[]{0x2b, 0x93, 0x88, 0};
    check(!aac_configuration_decode({he44, 3}, &c) && !aac_configuration_decode({he64, 4}, &c) &&
              !aac_configuration_decode({single_rate_sbr, 4}, &c) && bytes_equal(&saved, &c, sizeof(c)),
          "AAC configuration: truncated SBR, unsupported PCM rate and undeclared frame ratio refuse atomically");
    u8 bad[]{0x12, 0x10};
    check(!admitted({stereo44, 2}, 48000, 2) && !admitted({stereo44, 2}, 44100, 1) &&
              !admitted({stereo44, 1}, 44100, 2) && !admitted({}, 44100, 2),
          "AAC configuration: mismatched rate/channel and truncated config reject");
    bad[1] = 0x14;
    check(!admitted({bad, 2}, 44100, 2), "AAC configuration: 960-frame mode is not disguised as supported 1024 LC");
    bad[1] = 0x12;
    check(!admitted({bad, 2}, 44100, 2), "AAC configuration: core-coder dependency rejects");
    bad[1] = 0x11;
    check(!admitted({bad, 2}, 44100, 2), "AAC configuration: extensionFlag rejects");
    bad[0] = 0x2a;
    bad[1] = 0x10;
    check(!admitted({bad, 2}, 44100, 2), "AAC configuration: truncated explicit HE-AAC rejects");
    const u8 present_sbr[]{0x12, 0x10, 0x56, 0xe5, 0x80};
    check(!admitted({present_sbr, 5}, 44100, 2),
          "AAC configuration: out-of-domain SBR extension refuses rather than changing output rate silently");
}

// ---- Containers ----------------------------------------------------------------------------------------------------

Mp4AudioDemuxer g_demuxer;

void containers() noexcept {
    const Fixture& f = g_fixtures[0];
    Difference diff{};
    check(Mp4DemuxError::none == mp4_audio_demux_initialize(&g_demuxer, {kAacStereo44Mp4, sizeof(kAacStereo44Mp4)}) &&
              g_demuxer.sample_rate == 44100 && g_demuxer.channels == 2 && g_demuxer.frames_per_packet == 1024,
          "AAC MP4: the demuxer reads the muxed track as AAC-LC, 44.1 kHz stereo, 1024-frame packets");
    const auto asc = mp4_audio_demux_asc(g_demuxer);
    check(asc.count == f.asc_bytes && bytes_equal(asc.data, f.asc, asc.count),
          "AAC MP4: the demuxed audio specific config is the encoder's");
    usize bytes = 0;
    Aac* decoder = open(f.configuration, &bytes);
    bool ok = decoder != nullptr;
    u32 frames = 0;
    for (;; ++frames) {
        const auto unit = mp4_audio_demux_next(&g_demuxer);
        if (!unit.ok())
            break;
        ok = ok && frames < f.frames && unit.bytes.count == f.size[frames] &&
             bytes_equal(unit.bytes.data, f.frame[frames], unit.bytes.count) &&
             aac_decode(decoder, unit.bytes, g_pcm) == AacError::none;
        if (ok)
            compare(f, frames, g_pcm, &diff);
    }
    check(ok && frames == f.frames && within_bounds(f, diff),
          "AAC MP4: every packet the demuxer yields decodes to the reference");

    // ADTS: frame after frame, the way HLS packed audio and transport streams carry it.
    Difference adts_diff{};
    u32 at = 0, adts_frames = 0;
    bool adts_ok = decoder != nullptr;
    if (decoder)
        aac_reset(decoder);
    while (at < sizeof(kAacStereo44Adts) && adts_ok) {
        MpegTsAacFrame frame{};
        adts_ok = mpeg_ts_aac_frame({kAacStereo44Adts + at, static_cast<u32>(sizeof(kAacStereo44Adts)) - at}, &frame) ==
                      MpegTsError::none &&
                  adts_frames < f.frames && frame.payload.count == f.size[adts_frames] &&
                  bytes_equal(frame.payload.data, f.frame[adts_frames], frame.payload.count) &&
                  bytes_equal(frame.configuration, f.asc, 2) && frame.sample_rate == f.rate &&
                  frame.channels == f.channels && aac_decode(decoder, frame.payload, g_pcm) == AacError::none;
        if (adts_ok)
            compare(f, adts_frames, g_pcm, &adts_diff);
        at += frame.bytes;
        ++adts_frames;
    }
    if (decoder)
        pages_release(decoder, bytes);
    check(adts_ok && adts_frames == f.frames && within_bounds(f, adts_diff),
          "AAC ADTS: every frame of the stream decodes to the reference");
}

// ---- Pulse data against the IMDCT of the standard ------------------------------------------------------------------

struct BitWriter {
    u8 data[64];
    u32 bits;
    void put(u32 value, u32 count) noexcept {
        for (u32 i = 0; i < count; ++i, ++bits) {
            if (!(bits & 7))
                data[bits >> 3] = 0;
            data[bits >> 3] = static_cast<u8>(data[bits >> 3] | (((value >> (count - 1 - i)) & 1u) << (7 - (bits & 7))));
        }
    }
    u32 bytes() const noexcept {
        return (bits + 7) >> 3;
    }
};

double cosine(double x) noexcept {
    constexpr double kPi = 3.14159265358979323846;
    while (x > kPi)
        x -= 2 * kPi;
    while (x < -kPi)
        x += 2 * kPi;
    // Taylor series around the nearest multiple of pi / 2 keeps it short and exact enough.
    double sign = 1.0;
    if (x > kPi / 2) {
        x = kPi - x;
        sign = -1.0;
    } else if (x < -kPi / 2) {
        x = -kPi - x;
        sign = -1.0;
    }
    double term = 1.0, sum = 1.0;
    for (u32 k = 1; k < 14; ++k) {
        term *= -x * x / ((2.0 * k - 1) * (2.0 * k));
        sum += term;
    }
    return sign * sum;
}

double sine(double x) noexcept {
    return cosine(x - 3.14159265358979323846 / 2);
}

double power_of_two(double exponent) noexcept {
    // 2^exponent for exponents that are multiples of 1/4 in a small range.
    double result = 1.0;
    i32 quarters = static_cast<i32>(exponent * 4 + (exponent >= 0 ? 0.5 : -0.5));
    const double root = 1.18920711500272106671; // 2^(1/4)
    for (; quarters > 0; --quarters)
        result *= root;
    for (; quarters < 0; ++quarters)
        result /= root;
    return result;
}

void pulse_data() noexcept {
    // One single-channel element, one long block, one band of codebook 1 holding the all-zero quad, global gain 110,
    // and a pulse of amplitude 5 at line 2. The standard subtracts a pulse from a zero value, so the spectrum is a
    // single line of -(5^(4/3) * 2^(10/4)). The ISO vector al04_44 has such pulses in 160 of its 355 frames.
    BitWriter w{};
    w.put(0, 3);          // SCE
    w.put(0, 4);          // tag
    w.put(110, 8);        // global gain
    w.put(0, 1);          // reserved
    w.put(0, 2);          // only long
    w.put(0, 1);          // sine window
    w.put(1, 6);          // max_sfb
    w.put(0, 1);          // no predictor
    w.put(1, 4);          // codebook 1
    w.put(1, 5);          // section of one band
    w.put(0, 1);          // delta 0: the scalefactor book's one-bit codeword
    w.put(1, 1);          // pulse data
    w.put(0, 2);          // one pulse
    w.put(0, 6);          // from band 0
    w.put(2, 5);          // at line 2
    w.put(5, 4);          // amplitude 5
    w.put(0, 1);          // no TNS
    w.put(0, 1);          // no gain control
    w.put(0, 1);          // the quad (0, 0, 0, 0) of codebook 1: its one-bit codeword
    w.put(7, 3);          // END
    const u8 mono44[]{0x12, 0x08};
    AacConfiguration configuration{};
    usize bytes = 0;
    Aac* decoder = aac_configuration_decode({mono44, 2}, &configuration) ? open(configuration, &bytes) : nullptr;
    check(decoder && aac_decode(decoder, {w.data, w.bytes()}, g_pcm) == AacError::none,
          "AAC pulse data: the frame with a pulse decodes");
    if (decoder) {
        constexpr double kPi = 3.14159265358979323846;
        // 5^(4/3): 5 * cbrt(5)
        const double magnitude = 5.0 * 1.7099759466766968 * power_of_two(2.5);
        double worst = 0, peak = 0;
        for (u32 n = 0; n < 1024; ++n) {
            const double kernel = cosine(kPi / 1024.0 * (n + 0.5 + 512.0) * 2.5);
            const double expected = -magnitude * kernel / (1024.0 * 32768.0) * sine(kPi * (n + 0.5) / 2048.0);
            const double error = g_pcm[n] - expected;
            worst = maximum(worst, error < 0 ? -error : error);
            peak = maximum(peak, expected < 0 ? -expected : expected);
        }
        check(peak > 1e-7 && worst <= peak * 2e-4,
              "AAC pulse data: the output is the windowed IMDCT of the single dequantized line, as the standard's formula, "
              "with the sign the standard gives a pulse on a zero value");
        pages_release(decoder, bytes);
    }
}

// ---- Robustness --------------------------------------------------------------------------------------------------

u32 g_random = 0x2545f491u;
u32 random() noexcept {
    g_random ^= g_random << 13;
    g_random ^= g_random >> 17;
    g_random ^= g_random << 5;
    return g_random;
}

bool finite_bounded(const float* pcm, u32 count) noexcept {
    for (u32 i = 0; i < count; ++i)
        if (!(pcm[i] >= -1024.0f && pcm[i] <= 1024.0f))
            return false;
    return true;
}

alignas(64) u8 g_scratch[8192];

void robustness() noexcept {
    // The frame after a rejected one decodes as if the rejected one had been dropped: the third frame of each fixture
    // is first offered cut in half, then whole, and every frame must still match the reference.
    bool recovered = true;
    for (u32 index = 0; index < g_fixture_count; ++index) {
        const Fixture& f = g_fixtures[index];
        usize bytes = 0;
        Aac* decoder = open(f.configuration, &bytes);
        Difference diff{};
        bool ok = decoder != nullptr, rejected = false;
        for (u32 i = 0; i < f.frames && ok; ++i) {
            if (i == 2)
                rejected = aac_decode(decoder, {f.frame[i], f.size[i] / 2}, g_pcm) != AacError::none;
            ok = aac_decode(decoder, {f.frame[i], f.size[i]}, g_pcm) == AacError::none;
            if (ok)
                compare(f, i, g_pcm, &diff);
        }
        recovered = recovered && ok && rejected && within_bounds(f, diff);
        if (decoder)
            pages_release(decoder, bytes);
    }
    check(recovered, "AAC robustness: a truncated frame is rejected and leaves the decoder as it was");
    // Mutations of every fixture frame, and noise: no crash, an error or finite output.
    u32 decoded = 0, rejected = 0, bad_output = 0, runs = 0;
    for (u32 index = 0; index < g_fixture_count; ++index) {
        const Fixture& f = g_fixtures[index];
        usize bytes = 0;
        Aac* decoder = open(f.configuration, &bytes);
        if (!decoder) {
            check(false, "AAC robustness: a decoder for the fixture");
            continue;
        }
        for (u32 round = 0; round < 40; ++round)
            for (u32 i = 0; i < f.frames; ++i) {
                u32 size = f.size[i];
                copy_bytes(g_scratch, f.frame[i], size);
                switch (random() % 5) {
                case 0: // flip a few bits
                    for (u32 k = 0, n = 1 + random() % 8; k < n; ++k)
                        g_scratch[random() % size] ^= static_cast<u8>(1u << (random() % 8));
                    break;
                case 1: // overwrite a run
                    for (u32 k = 0, at = random() % size, n = 1 + random() % 24; k < n && at + k < size; ++k)
                        g_scratch[at + k] = static_cast<u8>(random());
                    break;
                case 2: // truncate
                    size = 1 + random() % size;
                    break;
                case 3: // the header bytes only, mutated
                    g_scratch[random() % (size < 8 ? size : 8)] = static_cast<u8>(random());
                    break;
                default: // noise of the same length
                    for (u32 k = 0; k < size; ++k)
                        g_scratch[k] = static_cast<u8>(random());
                    break;
                }
                const AacError error = aac_decode(decoder, {g_scratch, size}, g_pcm);
                ++runs;
                if (error == AacError::none) {
                    ++decoded;
                    bad_output += !finite_bounded(g_pcm, f.samples * f.channels);
                } else {
                    ++rejected;
                }
                if (round & 1) // a clean frame between mutations keeps SBR and PS headers in play
                    aac_decode(decoder, {f.frame[i], f.size[i]}, g_pcm);
            }
        pages_release(decoder, bytes);
    }
    metric("  corrupted frames decoded: ", decoded);
    metric("  corrupted frames rejected: ", rejected);
    check(runs && !bad_output, "AAC robustness: corrupted frames give an error, or finite bounded output");
    check(rejected > 0, "AAC robustness: corruption is detected");
    // Noise at every length, and the degenerate frames.
    const u8 stereo44[]{0x12, 0x10};
    AacConfiguration configuration{};
    usize bytes = 0;
    Aac* decoder = aac_configuration_decode({stereo44, 2}, &configuration) ? open(configuration, &bytes) : nullptr;
    u32 noise_bad = 0;
    for (u32 length = 1; decoder && length <= 700; ++length) {
        for (u32 k = 0; k < length; ++k)
            g_scratch[k] = static_cast<u8>(random());
        if (aac_decode(decoder, {g_scratch, length}, g_pcm) == AacError::none)
            noise_bad += !finite_bounded(g_pcm, 2048);
    }
    u8 zeros[64]{};
    check(decoder && !noise_bad && aac_decode(decoder, {zeros, 64}, g_pcm) != AacError::none &&
              aac_decode(decoder, {g_scratch, 9000}, g_pcm) == AacError::invalid_input,
          "AAC robustness: noise of every length, a zero frame and an oversized frame");
    if (decoder)
        pages_release(decoder, bytes);
}

} // namespace
} // namespace maicord

MAICORD_TEST_ENTRY(maicord_aac_entry) {
    maicord::load_fixtures();
    maicord::conformance();
    maicord::configurations();
    maicord::containers();
    maicord::pulse_data();
    maicord::robustness();
    maicord::test_exit(maicord::g_failures, "maicord_aac");
}
