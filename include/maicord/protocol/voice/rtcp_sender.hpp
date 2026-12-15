#pragma once
#include "maicord/protocol/voice/rtcp_feedback.hpp"

namespace maicord {
// RTCP of a media sender (Go Live): the sender reports it writes and the
// feedback it reads back from the SFU. Plaintext; transport encryption is
// voice_packet_seal's, as for every RTCP packet.
inline constexpr u8 kRtcpFormatFir = 4;             // PSFB FMT
inline constexpr u8 kRtcpFormatApplication = 15;    // PSFB FMT (REMB: "REMB" identifier)
inline constexpr u32 kRtcpSenderReportBytes = 28;   // Without report blocks.
inline constexpr u64 kNtpUnixOffsetSeconds = 2'208'988'800;
struct RtcpSenderReport {
    u32 ssrc, ntp_seconds, ntp_fraction, rtp_timestamp, packets, octets;
};
// Appends one SR without report blocks; 0 when it does not fit.
u32 rtcp_write_sender_report(Slice<u8> output, u32 offset, const RtcpSenderReport& report) noexcept;
constexpr void rtcp_ntp_time(u64 unix_us, u32* seconds, u32* fraction) noexcept {
    *seconds = static_cast<u32>(unix_us / 1'000'000 + kNtpUnixOffsetSeconds);
    *fraction = static_cast<u32>(((unix_us % 1'000'000) << 32) / 1'000'000);
}

// One transport-wide feedback packet (RTPFB FMT 15) for the packets from
// transport sequence base: packet base + i arrived at reference_us +
// ticks[i] * 250 microseconds on the receiver's own clock (only differences
// between arrivals are meaningful), or did not arrive (kRtcpTransportLost).
// The ticks sum at most kRtcpTransportFeedbackMaxPackets 16-bit deltas, so
// they fit 32 bits and never reach the lost value.
inline constexpr i32 kRtcpTransportLost = -2147483647 - 1;
struct RtcpTransportFeedback {
    i64 reference_us;
    ConstSlice<i32> ticks;
    u16 base;
};
// Calls from rtcp_read_feedback, in packet order. Any may be null.
struct RtcpFeedbackVisitor {
    void* context;
    void (*keyframe)(void* context, u32 media_ssrc) noexcept;           // PLI or FIR.
    void (*nack)(void* context, u32 media_ssrc, u16 sequence) noexcept; // Every lost packet a NACK names.
    void (*remb)(void* context, u64 bitrate) noexcept;                  // Receiver estimate, bits per second.
    void (*report)(void* context, const RtcpReportBlock& block) noexcept; // RR/SR report blocks.
    // One whole transport-wide feedback packet.
    void (*transport)(void* context, const RtcpTransportFeedback& feedback) noexcept;
};
// Walks a transport-opened compound RTCP packet (malformed parts end the
// walk; what came before is delivered).
void rtcp_read_feedback(ConstSlice<u8> compound, const RtcpFeedbackVisitor& visitor) noexcept;
} // namespace maicord
