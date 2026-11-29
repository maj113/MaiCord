#include "maicord/app/voice/voice_message.hpp"
#include "maicord/app/voice/transmit.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/scratch_pages.hpp"


namespace maicord {
namespace {
// The block holds the encoder, frame levels and the stream.
struct Layout {
    u32 levels, stream, total;
};
constexpr u32 align(u32 value, u32 alignment) noexcept {
    return (value + alignment - 1) & ~(alignment - 1);
}
inline Layout layout() noexcept {
    Layout l{};
    l.levels = align(sizeof(OpusEncoder), 64);
    l.stream = align(l.levels + kVoiceMessageMaximumFrames + kVoiceMessagePaddingFrames, 64);
    const u64 stream = ogg_opus_writer_capacity(kVoiceMessageMaximumFrames + kVoiceMessagePaddingFrames,
                                                kVoiceMessagePacketBudget, kVoiceMessageVendor.bytes);
    l.total = align(static_cast<u32>(l.stream + stream), 4096);
    return l;
}
// Encodes r->frame (silence when not audible) and records its level. False when the stream is full.
bool encode(VoiceMessageRecorder* r, bool audible) noexcept {
    u8 packet[kOpusEncoderMaximumPacketBytes];
    const u32 bytes = opus_encode(r->encoder, r->frame, packet);
    // Audible frames leave room for the delay padding that finish appends.
    constexpr u32 kPaddingReserve = kVoiceMessagePaddingFrames * (kOpusEncoderMaximumPacketBytes + 6);
    if ((audible && ogg_opus_writer_free(r->writer) < bytes + kPaddingReserve) ||
        !ogg_opus_writer_packet(&r->writer, {packet, bytes}, kVoiceMessageFrameSamples))
        return false;
    if (audible) {
        const u8 level = voice_message_frame_level({r->frame, kVoiceMessageFrameSamples});
        r->frame_levels[r->frames] = level;
        r->level_peak = level > r->level_peak ? level : r->level_peak;
        if ((r->frames + 1) % kVoiceMessageLevelFrames == 0) {
            r->live[r->live_count % kVoiceMessageLiveLevels] = static_cast<u8>(r->level_peak);
            ++r->live_count;
            r->level_peak = 0;
        }
    }
    ++r->frames;
    return true;
}
} // namespace

u8 voice_message_frame_level(ConstSlice<i16> pcm) noexcept {
    // 0..100 is -100..0 dBFS; the display spans the top 60 dB.
    const u32 level = voice_level(pcm);
    return level <= 40 ? 0 : static_cast<u8>((level - 40) * 255 / 60);
}

bool voice_message_recorder_begin(VoiceMessageRecorder* r, u32 serial, u32 gain_percent) noexcept {
    const Layout l = layout();
    reset_value(r);
    // Reserved and committed once for the longest recording; pages fault in
    // as the stream grows and nothing is allocated per frame.
    r->block = static_cast<u8*>(commit_pages(l.total));
    if (!r->block)
        return false;
    r->block_bytes = l.total;
    r->frame_levels = r->block + l.levels;
    r->gain_q16 = (minimum<u32>(gain_percent, 200) << 16) / 100;
    // A file is not a call: no redundancy for lost packets, the most thorough search.
    OpusEncoderProfile profile;
    profile.bitrate = kVoiceMessageBitrate;
    profile.complexity = 10;
    profile.loss_percent = 0;
    r->encoder = reinterpret_cast<OpusEncoder*>(r->block);
    opus_encoder_start(r->encoder, profile);
    // The padding frames at the end flush the encoder's delay.
    static_assert(kOpusEncoderLookahead <= kVoiceMessageFrameSamples * (kVoiceMessagePaddingFrames - 1));
    static_assert(kVoiceMessageVendor.bytes <= kOggOpusWriterMaximumVendorBytes);
    r->pre_skip = static_cast<u16>(kOpusEncoderLookahead);
    ogg_opus_writer_begin(&r->writer, {r->block + l.stream, l.total - l.stream}, serial, r->pre_skip,
                          kVoiceMessageSampleRate, kVoiceMessageVendor);
    return true;
}

void voice_message_recorder_push(VoiceMessageRecorder* r, ConstSlice<i16> mono) noexcept {
    for (u32 i = 0; i < mono.count && !r->limit_reached; ++i) {
        const i64 scaled = (static_cast<i64>(mono[i]) * r->gain_q16) >> 16;
        r->frame[r->frame_fill++] = static_cast<i16>(scaled > 32767 ? 32767 : scaled < -32768 ? -32768 : scaled);
        ++r->samples;
        if (r->frame_fill < kVoiceMessageFrameSamples)
            continue;
        r->frame_fill = 0;
        if (!encode(r, true)) {
            // Keep what fits; the frame that did not is not audible.
            r->samples -= kVoiceMessageFrameSamples;
            r->limit_reached = true;
        }
        if (r->frames >= kVoiceMessageMaximumFrames)
            r->limit_reached = true;
    }
}

bool voice_message_recorder_finish(VoiceMessageRecorder* r) noexcept {
    if (r->frame_fill) {
        clear_bytes(r->frame + r->frame_fill, (kVoiceMessageFrameSamples - r->frame_fill) * sizeof(i16));
        r->frame_fill = 0;
        if (!encode(r, true))
            r->samples = u64{r->frames} * kVoiceMessageFrameSamples; // Drop the tail that did not fit.
    }
    if (!r->samples)
        return false;
    // Flush the encoder delay so every audible sample decodes.
    clear_bytes(r->frame, sizeof(r->frame));
    while (u64{r->frames} * kVoiceMessageFrameSamples < r->samples + r->pre_skip &&
           encode(r, false)) {
    }
    const u64 encoded = u64{r->frames} * kVoiceMessageFrameSamples;
    u64 granule = r->samples + r->pre_skip;
    if (granule > encoded) { // The padding did not fit; trim the tail instead.
        granule = encoded;
        r->samples = encoded - r->pre_skip;
    }
    ogg_opus_writer_finish(&r->writer, granule);
    r->finished = true;
    return true;
}

u32 voice_message_recorder_levels(const VoiceMessageRecorder& r, Slice<u8> output) noexcept {
    const u32 available = minimum(r.live_count, kVoiceMessageLiveLevels);
    const u32 count = minimum(available, output.count);
    for (u32 i = 0; i < count; ++i)
        output[i] = r.live[(r.live_count - count + i) % kVoiceMessageLiveLevels];
    return count;
}

void voice_message_recorder_waveform(const VoiceMessageRecorder& r,
                                     u8 (&waveform)[kVoiceMessageWaveformSamples]) noexcept {
    const u32 audible = static_cast<u32>((r.samples + kVoiceMessageFrameSamples - 1) / kVoiceMessageFrameSamples);
    voice_message_waveform({r.frame_levels, minimum(audible, r.frames)}, waveform);
}

void voice_message_recorder_release(VoiceMessageRecorder* r) noexcept {
    if (r->block) {
        // Wipe only what the recording touched; untouched pages are still zero.
        const u32 touched = static_cast<u32>(r->writer.output.data - r->block) + r->writer.used +
                            kOggOpusWriterPageHeaderBytes + 255 + r->writer.staged;
        secure_clear_bytes(r->block, minimum(touched, r->block_bytes));
        pages_release(r->block);
    }
    reset_value(r);
}
} // namespace maicord
