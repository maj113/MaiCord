#pragma once
#include "maicord/core/slice.hpp"
#include "maicord/media/audio/aac_configuration.hpp"

namespace maicord {

// An AAC decoder (ISO/IEC 14496-3) for the raw_data_block of one frame, in the configuration aac_configuration_decode
// gives: AAC-LC (object type 2), with spectral band replication (SBR, HE-AAC) and the baseline parametric stereo tool
// (PS, HE-AAC v2). Mono or stereo, 1024 lines per frame, any sampling frequency the configuration admits. SBR runs in
// its high-quality (complex) form, twice the core's sampling frequency; a mono SBR core gives stereo, from PS when the
// stream carries it. No operating system, no allocation, no libm: the caller gives it memory.
//
// The platform decoder interface (include/maicord/platform/decode/aac_decoder.hpp) is implemented over it.

struct Aac;

enum class AacError : u8 {
    none,
    invalid_input,  // a frame over 8192 bytes
    truncated,      // the frame ends inside an element
    unsupported,    // a valid stream the decoder does not cover (prediction, gain control, CCE, LFE, PCE)
    invalid_stream  // a syntax element out of range: reserved codebook, scalefactor, band, pulse or SBR table
};

// Bytes of decoder state for `configuration` and the alignment of the memory for it.
usize aac_state_bytes(const AacConfiguration& configuration) noexcept;
inline constexpr usize kAacStateAlignment = 64;

// Prepares `memory` (aac_state_bytes() bytes, aligned to kAacStateAlignment, any content) as a decoder for a
// configuration aac_configuration_decode gave. Fills the window, transform and code tables.
Aac* aac_initialize(void* memory, const AacConfiguration& configuration) noexcept;

// Decodes one raw frame (1 byte or more). The decoder state is unchanged on error, so the next frame decodes as if
// this one were missing.
AacError aac_decode(Aac* decoder, ConstSlice<u8> frame) noexcept;

// The frame of the last aac_decode, when that call returned none (a rejected frame leaves no output: its bytes used
// the output's memory): configuration.frames_per_packet * configuration.channels interleaved samples scaled to
// [-1, 1] (a full-scale PCM16 sample is 1/32768; the sum of loud channels may exceed 1), always finite.
void aac_output(const Aac* decoder, float* pcm) noexcept;

// Forgets the overlap, the filter banks' memory and the SBR and PS headers, as at a seek. The noise generator starts
// again, as at the stream start.
void aac_reset(Aac* decoder) noexcept;

} // namespace maicord
