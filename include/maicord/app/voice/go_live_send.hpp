#pragma once
#include "maicord/app/voice/log.hpp"
#include "maicord/app/voice/udp_media.hpp"
#include "maicord/media/video/rtp_video_packetize.hpp"
#include "maicord/media/video/stream_quality.hpp"
#include "maicord/protocol/voice/rtcp_sender.hpp"

namespace maicord {
// The Go Live media sender on the gateway worker: DAVE-sealed access units
// and Opus packets in, RTP and RTCP out through the stream connection's
// transport (one datagram in flight; a busy transport keeps the datagram for
// the next pump). No threads or I/O of its own; time is the client clock in
// microseconds (the capture timestamps' clock).
//   video: RTP packetization (rtp_video_packetize.hpp) paced at 2.5x the
//     target bitrate, the transport-wide sequence (extension 5) and the
//     playout-delay extension (6) on every packet, a history of sent packets
//     answering generic NACKs with RTX (RFC 4588: original sequence, then the
//     payload, on the RTX SSRC and payload type).
//   audio: one Opus packet per RTP packet (payload type 120, 48 kHz), the
//     Discord speaking extension (9) carrying SOUNDSHARE.
//   RTCP: sender reports each second; PLI/FIR ask for a keyframe; transport
//     feedback, REMB and receiver-report loss drive the bandwidth estimate.
inline constexpr u8 kGoLiveTransportSequenceExtensionId = 5;
inline constexpr u8 kGoLivePlayoutDelayExtensionId = 6;
inline constexpr u8 kGoLiveSpeakingExtensionId = 9;
inline constexpr u8 kGoLiveOpusPayloadType = 120;
inline constexpr u32 kGoLiveHistoryPackets = 1024;  // Power of two.
inline constexpr u32 kGoLiveTransportLog = 4096;    // Power of two.
inline constexpr u32 kGoLiveAudioQueue = 8;
inline constexpr u32 kGoLiveRtxQueue = 64;
#if defined(MAICORD_CAMERA_SEND)
// A camera's packets also carry the video orientation element (kRtpVideoOrientationExtensionId, rtcp_feedback.hpp),
// one more word of extensions (go_live_sender_orient).
inline constexpr u32 kGoLiveDatagramBytes = 12 + 16 + 2 + kRtpVideoMaximumPayload;
#else
// RTP header, extensions, RTX original sequence and payload.
inline constexpr u32 kGoLiveDatagramBytes = 12 + 12 + 2 + kRtpVideoMaximumPayload;
#endif
inline constexpr u32 kGoLiveFrameBytes = 2u << 20; // Largest sealed access unit (the receivers' cap).
inline constexpr u64 kGoLiveReportIntervalUs = 1'000'000;

// Send-side bandwidth estimation as WebRTC's: a delay-based estimate from
// transport-wide feedback (trendline of one-way delay variation between
// packet groups with an adaptive overuse threshold: overuse cuts to 85 % of
// the acknowledged rate, normal use grows 8 % a second), a loss-based bound
// and REMB, within the quality's bounds. The acknowledged rate is measured
// over windows of kGoLiveAckedWindowUs; a delivery gap longer than a window
// (a still screen sends nothing) starts a new one, as libwebrtc's
// BitrateEstimator, so the idle time never counts as a slow path.
// The loss-based bound is libwebrtc's SendSideBandwidthEstimation (loss-based
// v1): a loss fraction needs kGoLiveLossMinimumPackets expected packets, added
// up over reports. Above 10 % loss the rate drops by half the loss, once per
// fraction and at most once per kGoLiveLossCutIntervalUs plus the round trip;
// under 2 % it may grow. Transport-wide feedback gives the loss once any came
// (libwebrtc's packet_feedback_only), else the receiver reports; never both.
inline constexpr u64 kGoLiveAckedWindowUs = 500'000;
inline constexpr u32 kGoLiveLossMinimumPackets = 20;
inline constexpr u64 kGoLiveLossCutIntervalUs = 300'000;
inline constexpr u32 kGoLiveTrendWindow = 20;
struct GoLiveBandwidth {
    StreamBitrate bounds;
    u32 target, remb, acked_bps;
    i64 group_send_us, group_arrival_us, previous_send_us, previous_arrival_us, first_arrival_us;
    double accumulated, smoothed, threshold;
    double trend_x[kGoLiveTrendWindow], trend_y[kGoLiveTrendWindow];
    u32 trend_count, groups;
    i64 overuse_since_us;
    u8 overuse_hits;
    bool has_group, has_previous, has_first;
    u64 last_update_us, last_threshold_us;
    u64 acked_bytes, acked_since_us;
    i64 acked_last_us;  // The arrival of the last delivered packet.
    u32 lost, received; // Of the current feedback batch.
    u32 loss_lost, loss_expected; // Added up until kGoLiveLossMinimumPackets give a fraction.
    u32 rtt_us;                   // From the receiver reports.
    u32 report_highest;           // The last report block of the video stream.
    i32 report_lost;
    u64 loss_cut_us;
    u8 loss_fraction; // The last loss fraction (/ 256).
    bool loss_cut;    // The last fraction has cut the rate.
    bool has_loss_cut, has_report, transport_seen;
    VoiceLogLimiter cut_log; // The send_rate_cut records.
};
void go_live_bandwidth_reset(GoLiveBandwidth* bandwidth, StreamBitrate bounds, u64 now_us) noexcept;
// One packet of a transport feedback batch, in sequence order: its send time
// and size from our log, its arrival on the receiver's clock (or lost).
void go_live_bandwidth_packet(GoLiveBandwidth* bandwidth, u64 send_us, i64 arrival_us, u32 bytes,
                              bool received) noexcept;
// After a batch: applies the detector and the loss bound to the target.
void go_live_bandwidth_update(GoLiveBandwidth* bandwidth, u64 now_us) noexcept;
void go_live_bandwidth_remb(GoLiveBandwidth* bandwidth, u64 bitrate) noexcept;

struct GoLiveSendStreams {
    u32 audio_ssrc, video_ssrc, rtx_ssrc;
    u8 video_payload_type, rtx_payload_type;
    RtpVideoPacketCodec codec;
};
// Plaintext RTP/RTCP to the transport (voice_connection_media_send).
struct GoLiveSendLink {
    void* context;
    VoiceUdpMediaSend (*send)(void* context, ConstSlice<u8> packet) noexcept;
};
struct GoLiveHistoryEntry {
    u64 retransmitted_us;
    u32 timestamp;
    u16 sequence, bytes;
    bool marker, valid;
    u8 payload[kRtpVideoMaximumPayload];
};
struct GoLiveSentPacket {
    u64 send_us;
    u16 sequence, bytes;
    bool valid;
};
struct GoLiveAudioPacket {
    u32 timestamp;
    u16 bytes;
    u8 data[1275 + 32]; // A DAVE-sealed Opus packet.
};
struct GoLiveSender {
    GoLiveSendStreams streams;
    GoLiveBandwidth bandwidth;
    GoLiveHistoryEntry* history; // kGoLiveHistoryPackets, with the frame buffer in one allocation.
    u8* frame;                   // kGoLiveFrameBytes: the access unit being sent.
    RtpVideoPacketizer packetizer;
    GoLiveSentPacket transport_log[kGoLiveTransportLog];
    GoLiveAudioPacket audio[kGoLiveAudioQueue];
    u16 rtx[kGoLiveRtxQueue];
    u8 datagram[kGoLiveDatagramBytes];
    u64 next_report_us, pace_us;
    i64 budget_bytes;
    u32 audio_head, audio_count, rtx_count, datagram_bytes, frame_timestamp;
    u32 video_octets, video_count, audio_octets, audio_total;
    u16 video_sequence, rtx_sequence, audio_sequence, transport_sequence;
    bool frame_active, datagram_video, datagram_transport;
    bool keyframe_wanted; // A PLI/FIR arrived; go_live_sender_take_keyframe consumes it.
#if defined(MAICORD_CAMERA_SEND)
    bool oriented; // a camera's: every video packet carries `orientation` (extension 4)
    u8 orientation;
#endif
};
// Allocates the history and frame buffer; sequences start at random values.
bool go_live_sender_start(GoLiveSender* sender, const GoLiveSendStreams& streams, StreamBitrate bounds,
                          u64 now_us) noexcept;
void go_live_sender_stop(GoLiveSender* sender) noexcept;
// Where the next sealed access unit is written (null while one is still being sent).
Slice<u8> go_live_sender_frame_buffer(GoLiveSender* sender) noexcept;
// Commits bytes written to the frame buffer as the next access unit to send.
bool go_live_sender_frame(GoLiveSender* sender, u32 bytes, u32 rtp_timestamp, bool keyframe) noexcept;
// Queues one sealed Opus packet (false when the queue is full: the oldest
// would be late anyway, so the caller drops this one).
bool go_live_sender_audio(GoLiveSender* sender, ConstSlice<u8> packet, u32 rtp_timestamp) noexcept;
// Transport-opened RTCP from the stream server.
void go_live_sender_rtcp(GoLiveSender* sender, ConstSlice<u8> compound, u64 now_us) noexcept;
// Sends what is due: a held datagram, audio, RTX, video within the pacing
// budget, and the sender report. Returns the time more is due (0: waits for
// input or the transport's completion).
u64 go_live_sender_pump(GoLiveSender* sender, const GoLiveSendLink& link, u64 now_us) noexcept;
// True once since the last call when a receiver asked for a keyframe.
bool go_live_sender_take_keyframe(GoLiveSender* sender) noexcept;
#if defined(MAICORD_CAMERA_SEND)
// A camera's sender: video packets from now on carry the clockwise quarter turns (0-3) of the pictures.
void go_live_sender_orient(GoLiveSender* sender, u8 quarters) noexcept;
#endif

// Forced keyframes, paced as libwebrtc paces them: at most one request per kGoLiveKeyframeIntervalMs, and none while
// the encoder has yet to answer the last one with a keyframe (at most kGoLiveKeyframeAnswerMs, for a request a still
// capture left unanswered). A keyframe costs the encoder and the wire several delta frames; a request per unit seen
// while one is awaited would be answered by every picture already in the encoder.
inline constexpr u64 kGoLiveKeyframeIntervalMs = 300;
inline constexpr u64 kGoLiveKeyframeAnswerMs = 1'000;
struct GoLiveKeyframePacer {
    u64 requested_ms; // Of the last request.
    bool wanted;
    bool pending;     // The last request has not been answered yet.
};
// True when the encoder is to be asked for a keyframe now, which then counts as requested.
bool go_live_keyframe_due(GoLiveKeyframePacer* pacer, u64 now_ms) noexcept;
// The earliest time a wanted keyframe can be due.
u64 go_live_keyframe_deadline(const GoLiveKeyframePacer& pacer) noexcept;

// The encoded units waiting for the sender share one byte ring of kGoLiveUnitRingBytes, up to kGoLiveUnitQueue of
// them, so they queue while the pacer sends a large one, as libwebrtc's pacer queue does: a keyframe takes several
// frame intervals on the wire, and a unit dropped for want of room would cost another keyframe.
inline constexpr u32 kGoLiveUnitQueue = 16;
inline constexpr u32 kGoLiveUnitRingBytes = 4 * kGoLiveFrameBytes;
inline constexpr u32 kGoLiveNoRoom = 0xFFFF'FFFFu;
// The ring offset of the next unit of `bytes` after `count` queued units, the oldest at `head` and the newest ending
// at `tail`: after the newest, else (wrapping) at the start, short of the oldest; kGoLiveNoRoom when neither fits.
u32 go_live_unit_place(u32 head, u32 tail, u32 count, u32 bytes) noexcept;
}
