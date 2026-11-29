// The AAC decoder interface (include/maicord/platform/decode/aac_decoder.hpp) on Linux: the in-house AAC-LC decoder
// (src/media/audio/aac.cpp) behind the calls the Media Foundation transform answers on Windows. One frame goes in per
// submit and its 1024 interleaved float samples come out of the next read, stamped with the packet's timestamp; the
// decoder has no delay of its own beyond the MDCT overlap, which the container's edit list accounts for as it does for
// the Windows decoder. HE-AAC (SBR, PS) is refused at initialization: its core stream is not the PCM the container's
// configuration promises.
#include "maicord/platform/decode/aac_decoder.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/virtual_memory.hpp"
#include "maicord/media/audio/aac.hpp"

namespace maicord {
namespace {
using Error = AacDecodeError;

struct State {
    usize bytes;
    i64 pending_time;
    u16 frames;
    bool pending;
};

// The State block and the decoder in one allocation: the block in the first 64 bytes (the decoder's alignment, which a
// page gives), then the decoder.
constexpr usize kDecoderOffset = kAacStateAlignment;
static_assert(sizeof(State) <= kDecoderOffset);

State* open(AacDecoder& owner) noexcept {
    AacConfiguration configuration{};
    aac_configuration_decode({owner.asc, owner.asc_bytes}, &configuration);
    const usize total = kDecoderOffset + aac_state_bytes(configuration);
    auto* state = static_cast<State*>(pages_allocate(total));
    if (!state)
        return nullptr;
    aac_initialize(reinterpret_cast<u8*>(state) + kDecoderOffset, configuration);
    state->bytes = total;
    state->frames = configuration.frames_per_packet;
    owner.runtime = state;
    return state;
}

Aac* decoder_of(State* state) noexcept {
    return reinterpret_cast<Aac*>(reinterpret_cast<u8*>(state) + kDecoderOffset);
}
} // namespace

AacDecodeResult aac_decoder_initialize(AacDecoder* owner, ConstSlice<u8> asc, u32 rate, u32 channels) noexcept {
    if (!aac_decoder_configuration_valid(asc, rate, channels))
        return {Error::invalid_input};
    AacConfiguration configuration{};
    aac_configuration_decode(asc, &configuration);
    // SBR and PS need their own decoder; the AAC-LC core alone would give half-bandwidth audio at the wrong rate.
    if (configuration.sbr || configuration.ps)
        return {Error::unsupported};
    reset_value(owner);
    copy_bytes(owner->asc, asc.data, asc.count);
    owner->asc_bytes = asc.count;
    owner->sample_rate = rate;
    owner->channels = channels;
    owner->initialized = true;
    return {};
}

AacDecodeResult aac_decoder_submit(AacDecoder* owner, ConstSlice<u8> frame, i64 pts, u64 duration) noexcept {
    if (!owner->initialized || !frame.count || frame.count > kAacDecoderMaximumPacketBytes ||
        pts == (-0x7fffffffffffffffll - 1) || !duration || duration > static_cast<u64>(0x7fffffffffffffffll))
        return {Error::invalid_input};
    if (owner->draining || owner->ended)
        return {Error::end_of_stream};
    auto* state = static_cast<State*>(owner->runtime);
    if (!state) {
        state = open(*owner);
        if (!state) {
            owner->native_status = -1;
            return {Error::runtime, owner->native_status};
        }
    }
    if (state->pending)
        return {Error::need_output};
    const AacError error = aac_decode(decoder_of(state), frame);
    if (error != AacError::none) {
        // The decoder left its state as it was: the next packet decodes as if this one were missing.
        owner->native_status = static_cast<i32>(error);
        return {Error::input, owner->native_status};
    }
    state->pending = true;
    state->pending_time = pts;
    return {};
}

AacDecodedBlock aac_decoder_read(AacDecoder* owner, Slice<u8> pcm) noexcept {
    if (!owner->initialized)
        return {Error::invalid_input};
    if (owner->ended)
        return {Error::end_of_stream};
    auto* state = static_cast<State*>(owner->runtime);
    if (!state || !state->pending) {
        if (owner->draining) {
            owner->ended = true;
            return {Error::end_of_stream};
        }
        return {Error::need_input};
    }
    aac_output(decoder_of(state), reinterpret_cast<float*>(pcm.data));
    state->pending = false;
    return {Error::none, 0, state->frames * owner->channels * static_cast<u32>(sizeof(float)), state->frames,
            state->pending_time, true};
}

AacDecodeResult aac_decoder_drain(AacDecoder* owner) noexcept {
    if (!owner->initialized)
        return {Error::invalid_input};
    if (owner->draining)
        return {};
    owner->draining = true;
    if (!owner->runtime)
        owner->ended = true;
    return {};
}

AacDecodeResult aac_decoder_flush(AacDecoder* owner) noexcept {
    if (!owner->initialized)
        return {Error::invalid_input};
    if (auto* state = static_cast<State*>(owner->runtime)) {
        aac_reset(decoder_of(state));
        state->pending = false;
    }
    owner->draining = owner->ended = false;
    owner->native_status = 0;
    return {};
}

AacDecodeResult aac_decoder_release(AacDecoder* owner) noexcept {
    if (auto* state = static_cast<State*>(owner->runtime))
        if (!pages_release(state, state->bytes))
            return {Error::release, -1};
    reset_value(owner);
    return {};
}

} // namespace maicord
