#pragma once
#include "maicord/core/slice.hpp"
#include "maicord/platform/window/window.hpp"

namespace maicord {
inline constexpr u32 kNotificationAudioRate=44100;
inline constexpr u32 kNotificationAudioAlternateRate=48000;
inline constexpr u32 kNotificationAudioQueueCapacity=32;
inline constexpr u32 kNotificationAudioVoiceCapacity=64;
// Storage maximum covers the higher native rate; clip validation still limits
// each descriptor's PCM to ten seconds at its own supported source rate.
inline constexpr u32 kNotificationAudioMixChunkFrames=512;
// Borrowed, read-only signed 16-bit interleaved stereo at 44100 or 48000 Hz. count is the
// sample count, twice the frame count. The bank/context must outlive a successful worker release.
// silence_frames adds virtual silence at each end without storing extra PCM;
// it must not exceed sample_rate (one second per end).
struct NotificationAudioClip {ConstSlice<i16> samples{};u32 sample_rate{kNotificationAudioRate};u32 silence_frames{};};
using NotificationAudioResolve=bool(*)(void*,u32 clip_id,NotificationAudioClip*) noexcept;
using NotificationAudioGain=bool(*)(void*,float nominal_gain,float* effective_gain) noexcept;
struct NotificationAudioRequest {
    u64 epoch{};
    u32 clip_id{};
    float gain{};
    // Optional predecoded clip. Otherwise the clip is resolved on the audio worker only.
    NotificationAudioClip clip{};
};
// A request in a worker's queue. A reset empties the queue, so a queued request is of the epoch the worker plays.
struct NotificationAudioQueued {u32 clip_id{};float gain{};NotificationAudioClip clip{};};
enum class NotificationAudioError : u8 {
    none,invalid_input,stale_epoch,full_queue,full_voices,memory,event,thread,
    stopped,join_pending,wait,resolve,device,stream,timeline_exhausted
};
struct NotificationAudioResult {
    NotificationAudioError error{};u32 native_error{};
    bool ok() const noexcept {return error==NotificationAudioError::none;}
};
struct NotificationAudioConfig {
    NotificationAudioResolve resolve{};void* context{};
    // Posted (window_post) on a status change, coalesced until the next status call. A null window posts nothing.
    Waker wake{};
    u64 initial_epoch{1};bool enabled{true};
    // Called on the worker only, after the clip is resolved and loaded. The voice
    // gain is fixed from then on. Null uses request.gain directly. Uses the same
    // borrowed context, with the same lifetime, as resolve.
    NotificationAudioGain gain{};
};
struct NotificationAudioStatus {
    u64 desired_epoch{},observed_epoch{},accepted{},completed{},canceled{},failed{},switches{},device_open_attempts{},stream_open_attempts{};
    u32 queued{},outstanding{},active{},native_error{};
    // Last preparation/transport failure, kept until the next epoch.
    NotificationAudioError error{};
    bool enabled{},worker_started{},stream_open{},stopping{},worker_exited{};
};
struct NotificationAudio {
    NotificationAudioConfig config{};void* runtime{};
    u64 epoch{};bool initialized{},enabled{};
};
// Call on the UI thread only. Only records the configuration; no allocation, worker or
// endpoint open happens until a request is accepted. The resolver runs on the worker,
// must not block for long and must not call back into this object. PCM is never copied.
NotificationAudioResult notification_audio_initialize(NotificationAudio*,const NotificationAudioConfig&) noexcept;
// Hint for producer backpressure; submit checks again atomically. Counts queued and
// active voices (max 64) and queue headers (max 32). needed=2 supports dual routes.
bool notification_audio_can_accept(const NotificationAudio*,u32 needed=1) noexcept;
NotificationAudioResult notification_audio_submit(NotificationAudio*,const NotificationAudioRequest&) noexcept;
// Every mute/account cancellation needs a new, larger, nonzero epoch.
// Clears queued descriptors immediately and wakes the worker to stop and reset its
// buffered stream before it accepts the new epoch. Returning from reset does not
// mean the PCM is no longer in use.
NotificationAudioResult notification_audio_reset(NotificationAudio*,u64 new_epoch,bool enabled) noexcept;
NotificationAudioStatus notification_audio_status(const NotificationAudio*) noexcept;
// Status changes coalesce into one wake post. Call status after that wake;
// it clears the coalescing bit. No polling or timer.
// UI thread, with no lock: true when a status read has news (a posted wake, a failed request, the worker's end or a
// release). A caller that looks on each loop turn asks this first, so the audio thread never waits for that look.
bool notification_audio_status_pending(const NotificationAudio*) noexcept;
// A successful release/join means the bank/context is no longer in use. On timeout or
// error the runtime, thread and handles stay attached and release can be retried.
// Never terminates the thread; reset/submit are rejected once stopping begins.
NotificationAudioResult notification_audio_release(NotificationAudio*,u32 timeout_ms) noexcept;

// Offline source-rate mixer. No allocation/device/thread.
// The caller serializes these helpers. Voice descriptors stay valid even after
// submission until played_rate() confirms padding consumption; this permits rewind
// on a default-device switch. Padding does not give the exact audible position.
struct NotificationAudioVoice {NotificationAudioClip clip{};u64 start{};float gain{};};
struct NotificationAudioMixer {
    NotificationAudioVoice voices[kNotificationAudioVoiceCapacity]{};
    // submitted/consumed count 44100 Hz frames; the _48000 pair is the separate
    // 48000 Hz frame timeline. All voices share one limit of 64 descriptors.
    u64 epoch{},submitted{},consumed{},submitted_48000{},consumed_48000{};u32 count{};
};
bool notification_audio_clip_valid(NotificationAudioClip) noexcept;
bool notification_audio_gain_valid(float) noexcept;
// Offline helpers shared with the worker/callback; no owner/device operations.
// The caller serializes status access. A late Stop/Reset failure from an old stream
// must not change the current epoch's status. Returns true only for the current epoch.
bool notification_audio_record_stream_failure(NotificationAudioStatus*,u64 closed_epoch,u32 native_error) noexcept;
// Worker preparation (or tests with offline callbacks). Resolves the clip first,
// then reads the effective gain. Never call asset callbacks on the UI thread.
NotificationAudioResult notification_audio_prepare_request(const NotificationAudioConfig&,
    const NotificationAudioRequest&,NotificationAudioClip*,float*) noexcept;
void notification_audio_mixer_reset(NotificationAudioMixer*,u64 epoch) noexcept;
// Adds a clip and gain that notification_audio_prepare_request admitted.
NotificationAudioResult notification_audio_mixer_add(NotificationAudioMixer*,u64 epoch,NotificationAudioClip,float gain) noexcept;
// The sample rate is one of the two above. Render mixes output.count / 2 whole frames, at most 512 and at most
// needed_rate(), into output that does not alias the mixer or any voice PCM, summing gain and saturating; true when a
// sample is not zero.
// No software interpolation/resampling: the transport converts to the hardware rate.
// The frames of the sample rate's timeline submitted to the transport, and those it has consumed.
inline u64 notification_audio_submitted(const NotificationAudioMixer& m,u32 sample_rate) noexcept {return sample_rate==kNotificationAudioRate?m.submitted:m.submitted_48000;}
inline u64 notification_audio_consumed(const NotificationAudioMixer& m,u32 sample_rate) noexcept {return sample_rate==kNotificationAudioRate?m.consumed:m.consumed_48000;}
u32 notification_audio_mixer_voices_rate(const NotificationAudioMixer&,u32 sample_rate) noexcept;
u32 notification_audio_mixer_needed_rate(const NotificationAudioMixer&,u32 sample_rate) noexcept;
bool notification_audio_mixer_render_rate(NotificationAudioMixer*,Slice<i16>,u32 sample_rate) noexcept;
// padding is the source-rate frames submitted but not yet played, as the transport reports them.
// Returns the number of finished voices; invalid/backwards padding leaves state unchanged.
u32 notification_audio_mixer_played_rate(NotificationAudioMixer*,u32 padding,u32 sample_rate) noexcept;
void notification_audio_mixer_rewind_rate(NotificationAudioMixer*,u32 sample_rate) noexcept;
// The Windows worker's COM and wait calls are in src/platform/audio/notification_audio_system.cpp, which the fault test
// replaces at link time.
} // namespace maicord
