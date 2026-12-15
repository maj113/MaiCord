#include "maicord/media/audio/mp3_stream.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/win32_kernel.hpp"
#include "../../fixtures/mp3_feature_streams.hpp"
#include "../../fixtures/mp3_original_tone.hpp"
#include "../../support/test_pages.hpp"

namespace maicord {
namespace {
constexpr u32 kPage = 4096;
constexpr float kSentinel = 1234.5f;

bool finite(const float* pcm, u32 count) noexcept {
    u32 nonfinite = 0;
    for (u32 i = 0; i < count; ++i) {
        u32 bits;
        copy_bytes(&bits, pcm + i, sizeof(bits));
        nonfinite |= static_cast<u32>((bits & 0x7f800000u) == 0x7f800000u);
    }
    return !nonfinite;
}
ConstSlice<u8> feature(u32 index) noexcept {
    return {kMp3FeatureStreams + kMp3FeatureStreamList[index].offset, kMp3FeatureStreamList[index].bytes};
}

// Decodes every packet into pcm; frames written, or ~0u on any error other
// than a leading reservoir preroll.
u32 decode_all(ConstSlice<u8> source, Mp3DecoderState* decoder, float* pcm, u32 capacity) noexcept {
    Mp3Stream stream{};
    if (mp3_stream_initialize(&stream, source) != Mp3Error::none) return ~0u;
    mp3_decoder_reset(decoder);
    u32 frames = 0;
    for (;;) {
        const auto packet = mp3_stream_next(&stream);
        if (packet.error == Mp3Error::end_of_stream) break;
        if (!packet.ok() || (frames + packet.duration_frames) * stream.channels > capacity) return ~0u;
        const auto decoded = mp3_decoder_decode(decoder, packet, pcm + frames * stream.channels);
        if (decoded.error == Mp3Error::need_preroll && !frames) continue;
        if (!decoded.ok() || decoded.frames != packet.duration_frames) return ~0u;
        frames += decoded.frames;
    }
    return frames;
}

// MSB-first writer for synthetic headers and side information.
struct BitWriter {
    u8* bytes;
    u32 at;
    void put(u32 value, u32 bits) noexcept {
        for (u32 i = bits; i--; ++at)
            bytes[at >> 3] = static_cast<u8>(bytes[at >> 3] | ((value >> i & 1) << (7 - (at & 7))));
    }
};
// One MPEG-1 Layer III 44.1 kHz 128 kbps frame (417 bytes): mono granules with
// the given side information, every main-data byte `fill`.
struct Granule {
    u32 part2_3, big_values, global_gain, scalefac_compress, window_switching, block_type, table;
};
void mono_frame(u8* frame, u32 main_data_begin, const Granule& g, u8 fill) noexcept {
    clear_bytes(frame, 417);
    frame[0] = 0xff;
    frame[1] = 0xfb;
    frame[2] = 0x90;
    frame[3] = 0xc0;
    BitWriter w{frame + 4, 0};
    w.put(main_data_begin, 9);
    w.put(0, 5 + 4);
    for (u32 gr = 0; gr < 2; ++gr) {
        w.put(g.part2_3, 12);
        w.put(g.big_values, 9);
        w.put(g.global_gain, 8);
        w.put(g.scalefac_compress, 4);
        w.put(g.window_switching, 1);
        if (g.window_switching) {
            w.put(g.block_type, 2);
            w.put(0, 1);
            w.put(g.table, 5);
            w.put(g.table, 5);
            w.put(0, 9);
        } else {
            w.put(g.table, 5);
            w.put(g.table, 5);
            w.put(g.table, 5);
            w.put(15, 4);
            w.put(7, 3);
        }
        w.put(0, 3);
    }
    for (u32 i = 4 + 17; i < 417; ++i) frame[i] = fill;
}

struct Guarded {
    u8* memory;
    u8* end() const noexcept { return memory + kPage * 16; }
};
Guarded guarded() noexcept {
    auto* memory =
        static_cast<u8*>(VirtualAlloc(nullptr, kPage * 17, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    DWORD old = 0;
    if (memory && !VirtualProtect(memory + kPage * 16, kPage, PAGE_NOACCESS, &old)) {
        VirtualFree(memory, 0, MEM_RELEASE);
        memory = nullptr;
    }
    return {memory};
}

// Leaves a recognizable pattern in the stack below the caller's frame.
__declspec(noinline) u32 dirty_stack(u8 pattern) noexcept {
    volatile u8 junk[48 * 1024];
    for (u32 i = 0; i < sizeof(junk); ++i) junk[i] = pattern;
    return junk[pattern];
}
} // namespace

void test_mp3_decoder(void (*check)(bool, const char*) noexcept) noexcept {
    static Mp3DecoderState storage, other;
    static float pcm[6912 * 2 + 2304], pcm2[6912 * 2 + 2304];

    // Conformance: decoder paths LAME never emits, against libmad.
    bool features = true;
    for (u32 s = 0; s < sizeof(kMp3FeatureStreamList) / sizeof(kMp3FeatureStreamList[0]); ++s) {
        const auto& expected = kMp3FeatureStreamList[s];
        Mp3Stream stream{};
        const u32 frames = decode_all(feature(s), &storage, pcm, sizeof(pcm) / sizeof(pcm[0]));
        bool ok = mp3_stream_initialize(&stream, feature(s)) == Mp3Error::none &&
                  stream.sample_rate == expected.sample_rate && stream.channels == expected.channels &&
                  frames == expected.frames;
        for (const auto& reference : expected.reference) {
            const float difference = pcm[reference.index] - reference.value;
            ok = ok && difference < 4e-6f && difference > -4e-6f;
        }
        features = features && ok;
    }
    check(features,
          "MP3 CRC, M/S, intensity (MPEG-1 and MPEG-2), mixed blocks and MPEG-2.5 short blocks match "
          "libmad within 4e-6");

    // A determinism check: the same packets decode to the same PCM and the
    // same state bytes regardless of what earlier stack frames left behind.
    {
        Mp3Stream first{}, second{};
        const bool parsed = mp3_stream_initialize(&first, feature(1)) == Mp3Error::none;
        bool same = parsed;
        mp3_decoder_reset(&storage);
        mp3_decoder_reset(&other);
        second = first;
        while (same) {
            const auto p = mp3_stream_next(&first), q = mp3_stream_next(&second);
            if (p.error == Mp3Error::end_of_stream) break;
            dirty_stack(0xa5);
            const auto r = mp3_decoder_decode(&storage, p, pcm);
            dirty_stack(0x5a);
            const auto t = mp3_decoder_decode(&other, q, pcm2);
            same = r.ok() && t.ok() && bytes_equal(pcm, pcm2, 2304 * sizeof(float)) &&
                   bytes_equal(&storage, &other, sizeof(storage));
        }
        check(same, "MP3 decoding is deterministic: identical PCM and state bytes after every packet");
    }

    // Packets cover the audio exactly once, in order: no frame decodes twice.
    {
        Mp3Stream stream{};
        bool once = mp3_stream_initialize(&stream, feature(0)) == Mp3Error::none;
        u32 offset = stream.audio_begin;
        u64 frames = 0;
        while (once) {
            const auto packet = mp3_stream_next(&stream);
            if (packet.error == Mp3Error::end_of_stream) break;
            once = packet.ok() && packet.bytes.data == feature(0).data + offset &&
                   packet.decoded_first_frame == frames;
            offset += packet.bytes.count;
            frames += packet.duration_frames;
        }
        check(once && offset == stream.audio_end && frames == stream.total_frames &&
                  mp3_stream_next(&stream).error == Mp3Error::end_of_stream,
              "MP3 packets tile the audio once in order and stay at the end");
    }

    u8 frame[417 * 2];
    const Granule silent{0, 0, 0, 0, 0, 0, 0};
    Granule g = silent;
    mono_frame(frame, 0, g, 0);
    Mp3Stream stream{};
    const bool valid = mp3_stream_initialize(&stream, {frame, 417}) == Mp3Error::none;
    g.big_values = 289;
    mono_frame(frame, 0, g, 0);
    const bool big_values = mp3_stream_initialize(&stream, {frame, 417}) == Mp3Error::malformed;
    g = silent;
    g.window_switching = 1;
    mono_frame(frame, 0, g, 0);
    const bool block_type = mp3_stream_initialize(&stream, {frame, 417}) == Mp3Error::malformed;
    g = silent;
    g.part2_3 = (417 - 21) * 4 + 1; // Both granules together one bit past the main data.
    mono_frame(frame, 0, g, 0);
    const bool overrun = mp3_stream_initialize(&stream, {frame, 417}) == Mp3Error::malformed;
    check(
        valid && big_values && block_type && overrun,
        "MP3 side information over 288 big values, block type 0 with window switching or Huffman bits past "
        "the main data is malformed");

    // Huffman decoding stays inside the granule's bits and the frame for any
    // main data: frames end at a no-access page, and the reservoir is read.
    const Guarded guard = guarded();
    check(guard.memory != nullptr, "MP3 guard pages");
    if (guard.memory) {
        bool bounded = true;
        const u8 fills[]{0x00, 0xff, 0x55, 0x80, 0x0f};
        for (u8 fill : fills) {
            for (u32 table = 1; table < 32 && bounded; table += 3) {
                // The first frame leaves 50 main-data bytes; the second reads them back.
                g = {(417 - 21 - 50) * 4, 288, 255, 15, 0, 0, table};
                mono_frame(frame, 0, g, fill);
                g.part2_3 = (417 - 21 + 50) * 4;
                mono_frame(frame + 417, 50, g, static_cast<u8>(fill ^ 0x3c));
                u8* source = guard.end() - 417 * 2;
                copy_bytes(source, frame, 417 * 2);
                for (float& sample : pcm) sample = kSentinel;
                const u32 frames = decode_all({source, 417 * 2}, &storage, pcm, 2304 + 1);
                bounded = frames == 2304 && finite(pcm, 2304) && pcm[2304] == kSentinel;
            }
        }
        check(bounded,
              "MP3 Huffman reads stay within part2_3_length and the frame for adversarial main data");
        // Full scale is 1.0 and nothing clips: the loudest global gain decodes
        // past it, finite.
        g = {(417 - 21) * 4, 288, 255, 0, 0, 0, 31};
        mono_frame(frame, 0, g, 0x33); // Table 24 codes with long linbits, not its all-ones (0, 0).
        float peak = 0;
        const u32 loud = decode_all({frame, 417}, &storage, pcm, 1152);
        for (u32 i = 0; i < 1152 && loud == 1152; ++i)
            peak = pcm[i] > peak ? pcm[i] : -pcm[i] > peak ? -pcm[i] : peak;
        check(loud == 1152 && finite(pcm, 1152) && peak > 1.0f, "MP3 float PCM is unclipped and finite");

        // The decoder works in place in its output: a stereo frame decodes into
        // exactly its 2,304 samples, ending at the no-access page, to the same
        // PCM as before (mixed blocks and intensity stereo).
        {
            const u32 frames = decode_all(feature(2), &storage, pcm, sizeof(pcm) / sizeof(pcm[0]));
            float* exact = reinterpret_cast<float*>(guard.end()) - 2304;
            Mp3Stream source{};
            bool same = frames != ~0u && mp3_stream_initialize(&source, feature(2)) == Mp3Error::none;
            mp3_decoder_reset(&storage);
            u32 decoded = 0;
            while (same) {
                const auto packet = mp3_stream_next(&source);
                if (packet.error == Mp3Error::end_of_stream) break;
                const auto r = mp3_decoder_decode(&storage, packet, exact);
                same = packet.ok() && (r.ok() || (r.error == Mp3Error::need_preroll && !decoded)) &&
                       bytes_equal(exact, pcm + decoded * 2, r.frames * 2 * sizeof(float));
                decoded += r.frames;
            }
            check(same && decoded == frames, "MP3 frames decode in place within exactly their PCM samples");
        }

        // VBR tag fields are bounded by the frame: a 72-byte MPEG-2.5 8 kbps
        // Xing frame asking for frames, bytes, TOC and scale.
        u8 tiny[72]{0xff, 0xe3, 0x18, 0xc4};
        copy_bytes(tiny + 13, "Xing\0\0\0\x0f", 8);
        u8* end = guard.end() - sizeof(tiny);
        copy_bytes(end, tiny, sizeof(tiny));
        const bool xing_bounded =
            mp3_stream_initialize(&stream, {end, sizeof(tiny)}) == Mp3Error::truncated;
        // A frame count with its top bit set is a plain mismatch, not an
        // allocation size: MP3 streams allocate nothing.
        g = silent;
        mono_frame(frame, 0, g, 0);
        copy_bytes(frame + 417, frame, 417);
        copy_bytes(frame + 21, "Xing\0\0\0\x01\xff\xff\xff\xff", 12);
        const bool xing_frames = mp3_stream_initialize(&stream, {frame, 417 * 2}) == Mp3Error::malformed;
        check(xing_bounded && xing_frames,
              "MP3 Xing fields are bounded by the frame and checked against the scan");

        // Mutated feature streams at a page end: every packet the scan admits
        // decodes to finite PCM within its output. A smoke test; fuzzing runs
        // outside the suite.
        u32 random = 0x2545f491, admitted = 0;
        bool robust = true;
        for (u32 i = 0; i < 500 && robust; ++i) {
            const auto source = feature(i % 5);
            u8* input = guard.end() - source.count;
            copy_bytes(input, source.data, source.count);
            for (u32 k = 0; k <= i % 4; ++k) {
                random ^= random << 13;
                random ^= random >> 17;
                random ^= random << 5;
                input[(random >> 8) % source.count] ^= static_cast<u8>(random | 1);
            }
            for (float& sample : pcm) sample = kSentinel;
            const u32 frames = decode_all({input, source.count}, &storage, pcm, 6912 * 2);
            if (frames == ~0u) continue;
            ++admitted;
            robust = finite(pcm, frames * kMp3FeatureStreamList[i % 5].channels) &&
                     pcm[frames * kMp3FeatureStreamList[i % 5].channels] == kSentinel;
        }
        check(robust && admitted > 300, "MP3 mutated streams decode to finite, bounded PCM or are refused");
        VirtualFree(guard.memory, 0, MEM_RELEASE);
    }
}

namespace {
bool close(float a, float b, float tolerance = 0.0001f) noexcept {
    const float difference = a - b;
    return difference >= -tolerance && difference <= tolerance;
}
u32 silence(u8* bytes, u32 count, bool stereo = false, bool vbr = false) noexcept {
    u32 offset = 0;
    for (u32 i = 0; i < count; ++i) {
        const bool high = vbr && (i & 1);
        const u32 frame_bytes = high ? 522u : 417u;
        clear_bytes(bytes + offset, frame_bytes);
        bytes[offset] = 0xff;
        bytes[offset + 1] = 0xfb;
        bytes[offset + 2] = high ? 0xa0 : 0x90;
        bytes[offset + 3] = stereo ? 0 : 0xc0;
        offset += frame_bytes;
    }
    return offset;
}
void big32(u8* p, u32 value) noexcept {
    p[0] = static_cast<u8>(value >> 24);
    p[1] = static_cast<u8>(value >> 16);
    p[2] = static_cast<u8>(value >> 8);
    p[3] = static_cast<u8>(value);
}
struct Cancel {
    u32 calls{}, after{};
};
bool cancel(void* context) noexcept {
    auto& state = *static_cast<Cancel*>(context);
    return ++state.calls >= state.after;
}
} // namespace
void test_mp3_stream(void (*check)(bool, const char*) noexcept) noexcept {
    static Mp3DecoderState decoder;
    float pcm[kMp3MaximumFrames * 2 + 2]{};
    u8 bytes[64 * 522 + 256]{};
    const u32 mono_bytes = silence(bytes, 4);
    Mp3Stream stream{};
    check(mp3_stream_initialize(&stream, {bytes, mono_bytes}) == Mp3Error::none && stream.ready &&
              stream.sample_rate == 44100 && stream.channels == 1 && stream.frame_count == 4 &&
              stream.raw_frames == 4608 && stream.total_frames == 4608 && !stream.gapless,
          "MP3 original four-frame mono silence has exact decoded duration without inferred trim");
    mp3_decoder_reset(&decoder);
    for (float& sample : pcm) sample = 123;
    const auto packet = mp3_stream_next(&stream);
    check(packet.ok() && packet.bytes.count == 417 && packet.duration_frames == 1152 &&
              !packet.trim_front_frames && !packet.trim_back_frames,
          "MP3 the first packet of four-frame mono silence is one whole frame without trims");
    auto decoded = mp3_decoder_decode(&decoder, packet, pcm);
    bool silent = decoded.ok() && decoded.frames == 1152 && pcm[1152] == 123;
    for (u32 i = 0; i < 1152; ++i) silent = silent && pcm[i] == 0;
    check(silent, "MP3 real LayerIII mono decoder emits1152 silence frames and preserves sentinel");

    // MPEG2 and2.5 LayerIII use one576-sample granule and smaller side info.
    for (u32 lower = 0; lower < 2; ++lower) {
        const u32 rate = lower ? 11025u : 22050u, size = lower ? 208u : 104u;
        clear_bytes(bytes, size * 2);
        for (u32 i = 0; i < 2; ++i) {
            bytes[i * size] = 0xff;
            bytes[i * size + 1] = lower ? 0xe3 : 0xf3;
            bytes[i * size + 2] = 0x40;
            bytes[i * size + 3] = 0xc0;
        }
        bool low_ok = mp3_stream_initialize(&stream, {bytes, size * 2}) == Mp3Error::none &&
                      stream.sample_rate == rate && stream.frames_per_packet == 576 &&
                      stream.total_frames == 1152;
        mp3_decoder_reset(&decoder);
        for (u32 i = 0; i < 2 && low_ok; ++i) {
            const auto next = mp3_stream_next(&stream);
            decoded = mp3_decoder_decode(&decoder, next, pcm);
            low_ok = next.ok() && decoded.ok() && decoded.frames == 576;
            for (u32 j = 0; j < 576; ++j) low_ok = low_ok && pcm[j] == 0;
        }
        check(low_ok, "MP3 real MPEG2/2.5 mono decode retains native rate and576-frame granule duration");
    }
    const u32 stereo_bytes = silence(bytes, 3, true, true);
    check(mp3_stream_initialize(&stream, {bytes, stereo_bytes}) == Mp3Error::none && stream.channels == 2 &&
              stream.total_frames == 3456,
          "MP3 stereo VBR permits bitrate changes while retaining native format and exact frame duration");
    mp3_decoder_reset(&decoder);
    bool stereo_ok = true;
    for (u32 i = 0; i < 3; ++i) {
        const auto next = mp3_stream_next(&stream);
        for (float& sample : pcm) sample = 123;
        decoded = mp3_decoder_decode(&decoder, next, pcm);
        stereo_ok = stereo_ok && next.ok() && decoded.ok() && decoded.frames == 1152 && pcm[2304] == 123;
        for (u32 j = 0; j < 2304; ++j) stereo_ok = stereo_ok && pcm[j] == 0;
    }
    check(stereo_ok && mp3_stream_next(&stream).error == Mp3Error::end_of_stream,
          "MP3 real stereo VBR decodes every frame and reaches exact terminal boundary");

    silence(bytes, 4);
    Mp3Stream retained = stream;
    const u32 original_count = stream.frame_count;
    Cancel stopped{0, 3};
    check(mp3_stream_initialize(&retained, {bytes, 1668}, cancel, &stopped) == Mp3Error::cancelled &&
              retained.frame_count == original_count &&
              mp3_stream_initialize(&retained, {bytes, 1667}) == Mp3Error::truncated &&
              retained.frame_count == original_count,
          "MP3 scan cancellation and truncated last frame preserve prior descriptor");
    bytes[417 + 2] = 0x94; // Switch44.1k to48k inside one source.
    check(mp3_stream_initialize(&retained, {bytes, 1668}) == Mp3Error::unsupported,
          "MP3 format transitions reject instead of silently changing output format");
    bytes[417 + 2] = 0x90;
    bytes[2] = 0;
    check(mp3_stream_initialize(&retained, {bytes, 1668}) == Mp3Error::unsupported,
          "MP3 free-format requires unsupported boundary authority and is explicitly refused");
    silence(bytes, 4);
    bytes[4] = 0xff;
    bytes[5] = 0x80;
    check(mp3_stream_initialize(&retained, {bytes, 1668}) == Mp3Error::malformed,
          "MP3 initial cut reservoir cannot invent absent source bytes");
    clear_bytes(bytes, 10);
    copy_bytes(bytes, "ID3", 3);
    bytes[3] = 4;
    silence(bytes + 10, 4);
    check(mp3_stream_initialize(&stream, {bytes, 1678}) == Mp3Error::none && stream.audio_begin == 10,
          "MP3 bounded ID3v2 prefix excludes metadata from frame authority");
    bytes[6] = 0x80;
    check(mp3_stream_initialize(&retained, {bytes, 1678}) == Mp3Error::malformed,
          "MP3 ID3 syncsafe size high-bit corruption is rejected");
    bytes[6] = 0;
    bytes[8] = 127;
    bytes[9] = 127;
    check(mp3_stream_initialize(&retained, {bytes, 1678}) == Mp3Error::truncated,
          "MP3 oversized ID3 metadata cannot advance outside the borrowed source");
    clear_bytes(bytes, 20);
    copy_bytes(bytes, "ID3", 3);
    bytes[3] = 4;
    bytes[5] = 0x10;
    copy_bytes(bytes + 10, "3DI", 3);
    copy_bytes(bytes + 13, bytes + 3, 7);
    silence(bytes + 20, 4);
    check(mp3_stream_initialize(&stream, {bytes, 1688}) == Mp3Error::none && stream.audio_begin == 20,
          "MP3 ID3v2.4 footer must match bounded header and is excluded from PCM source");
    bytes[19] = 1;
    check(mp3_stream_initialize(&retained, {bytes, 1688}) == Mp3Error::malformed,
          "MP3 inconsistent ID3 footer cannot redirect frame origin");
    silence(bytes, 4);
    clear_bytes(bytes + 1668, 160);
    copy_bytes(bytes + 1668, "APETAGEX", 8);
    bytes[1676] = 0xd0;
    bytes[1677] = 7; // APE2 version2000, empty footer size32.
    bytes[1680] = 32;
    copy_bytes(bytes + 1700, "TAG", 3);
    check(mp3_stream_initialize(&stream, {bytes, 1828}) == Mp3Error::none && stream.audio_end == 1668,
          "MP3 bounded APE footer and ID3v1 suffix preserve frame duration without decoding tag bytes");
    bytes[1680] = 255;
    bytes[1681] = 255;
    check(mp3_stream_initialize(&retained, {bytes, 1828}) == Mp3Error::malformed,
          "MP3 APE size overflow is refused before source-bound subtraction");

    const u32 tagged_bytes = silence(bytes, 5);
    copy_bytes(bytes + 21, "Xing", 4);
    big32(bytes + 25, 3);
    big32(bytes + 29, 4);
    big32(bytes + 33, tagged_bytes);
    copy_bytes(bytes + 37, "LAME3.100", 9);
    constexpr u32 encoder_delay = 576, encoder_padding = 1000;
    bytes[58] = static_cast<u8>(encoder_delay >> 4);
    bytes[59] = static_cast<u8>((encoder_delay << 4) | (encoder_padding >> 8));
    bytes[60] = static_cast<u8>(encoder_padding);
    check(mp3_stream_initialize(&stream, {bytes, tagged_bytes}) == Mp3Error::none && stream.gapless &&
              stream.audio_begin == 417 && stream.delay_frames == 1105 && stream.padding_frames == 471 &&
              stream.total_frames == 3032,
          "MP3 Xing/LAME source counts and decoder synthesis delay produce exact audible trim");
    u64 audible = 0;
    for (;;) {
        const auto next = mp3_stream_next(&stream);
        if (next.error == Mp3Error::end_of_stream) break;
        if (!next.ok()) break;
        audible += next.duration_frames - next.trim_front_frames - next.trim_back_frames;
    }
    check(audible == stream.total_frames,
          "MP3 packet front/back trims sum exactly to metadata audible duration");
    big32(bytes + 29, 5);
    check(mp3_stream_initialize(&retained, {bytes, tagged_bytes}) == Mp3Error::malformed,
          "MP3 stale Xing frame count cannot override actual scanned duration");
    big32(bytes + 29, 4);
    bytes[59] = static_cast<u8>(encoder_delay << 4);
    bytes[60] = 1;
    check(mp3_stream_initialize(&retained, {bytes, tagged_bytes}) == Mp3Error::unsupported,
          "MP3 unrepresentable LAME tail trim is explicit unsupported rather than fabricated samples");

    check(mp3_stream_initialize(&stream, {kMp3OriginalTone, sizeof(kMp3OriginalTone)}) == Mp3Error::none &&
              stream.total_frames == kMp3OriginalToneFrames && stream.frame_count == 5 && !stream.gapless,
          "MP3 original nonzero LAME tone raw frames admit exact5760 native frames");
    mp3_decoder_reset(&decoder);
    float reference[kMp3OriginalToneFrames]{};
    u32 written = 0;
    bool tone_ok = true;
    while (written < kMp3OriginalToneFrames) {
        const auto next = mp3_stream_next(&stream);
        decoded = mp3_decoder_decode(&decoder, next, pcm);
        if (!next.ok() || !decoded.ok() || decoded.frames != next.duration_frames) {
            tone_ok = false;
            break;
        }
        copy_bytes(reference + written, pcm, decoded.frames * sizeof(float));
        written += decoded.frames;
    }
    float peak = 0;
    for (float value : reference) {
        const float magnitude = value < 0 ? -value : value;
        if (magnitude > peak) peak = magnitude;
    }
    for (const auto& point : kMp3OriginalToneReference)
        tone_ok = tone_ok && close(reference[point.frame], point.value);
    check(tone_ok && written == kMp3OriginalToneFrames && peak > 0.11f && peak < 0.13f,
          "MP3 real reservoir tone matches17 independent FFmpeg float samples within1e-4 and nonzero "
          "amplitude");

    // Repeated original packets create a longer real reservoir/DSP trajectory;
    // compare every audible sought sample against independently decoded linear PCM.
    u8 longer[sizeof(kMp3OriginalTone) * 6]{};
    for (u32 i = 0; i < 6; ++i)
        copy_bytes(longer + i * sizeof(kMp3OriginalTone), kMp3OriginalTone, sizeof(kMp3OriginalTone));
    TestPages<float[kMp3OriginalToneFrames * 6]> linear_pages;
    auto& linear = *linear_pages.object;
    bool long_ok = mp3_stream_initialize(&stream, {longer, sizeof(longer)}) == Mp3Error::none;
    mp3_decoder_reset(&decoder);
    written = 0;
    while (long_ok && written < stream.total_frames) {
        const auto next = mp3_stream_next(&stream);
        decoded = mp3_decoder_decode(&decoder, next, pcm);
        long_ok = next.ok() && decoded.ok() && decoded.frames == next.duration_frames;
        if (long_ok) {
            copy_bytes(linear + written, pcm, decoded.frames * sizeof(float));
            written += decoded.frames;
        }
    }
    Mp3SeekPoint points[4]{};
    Mp3SeekIndex index{};
    long_ok = long_ok && mp3_stream_build_index(stream, &index, {points, 4}) == Mp3Error::none;
    check(
        long_ok && index.point_count == 4 && points[3].frame_index == 24,
        "MP3 four-point caller bank sparsely indexes30 real reservoir frames without proportional seeking");
    const u64 targets[]{0, 1000, 15001, 23040, 34459, 34560};
    for (u64 target : targets) {
        mp3_decoder_reset(&decoder);
        bool seek_ok = long_ok && mp3_stream_seek(&stream, target, &index) == Mp3Error::none;
        u64 offset = target;
        while (seek_ok) {
            const auto next = mp3_stream_next(&stream);
            if (next.error == Mp3Error::end_of_stream) break;
            if (!next.ok()) {
                seek_ok = false;
                break;
            }
            decoded = mp3_decoder_decode(&decoder, next, pcm);
            const u32 kept = next.duration_frames - next.trim_front_frames - next.trim_back_frames;
            if (decoded.error == Mp3Error::need_preroll && !kept) continue;
            if (!decoded.ok() || decoded.frames != next.duration_frames) {
                seek_ok = false;
                break;
            }
            for (u32 i = 0; i < kept; ++i) {
                seek_ok = seek_ok && offset < stream.total_frames &&
                          close(pcm[next.trim_front_frames + i], linear[offset], 0.000001f);
                ++offset;
            }
        }
        check(seek_ok && offset == stream.total_frames,
              "MP3 exact sparse seek primes reservoir/DSP and reproduces every linear suffix sample");
    }
    const Mp3Stream before = stream;
    stopped = {0, 1};
    check(mp3_stream_seek(&stream, 1000, &index, cancel, &stopped) == Mp3Error::cancelled &&
              stream.cursor_offset == before.cursor_offset && stream.cursor_frame == before.cursor_frame &&
              stream.discard_before == before.discard_before,
          "MP3 cancelled seek preserves exact cursor and discard authority");
    stopped = {0, 4};
    check(mp3_stream_build_index(stream, &index, {points, 4}, cancel, &stopped) == Mp3Error::cancelled &&
              !index.point_count,
          "MP3 cancelled index rebuild withdraws partially overwritten checkpoint authority");
    test_mp3_decoder(check);
}
} // namespace maicord
