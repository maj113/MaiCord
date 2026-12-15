# Audio on Linux

The audio interfaces in `include/maicord/platform/audio` name no Windows type: borrowed events are `Waitable`, the cross-thread
wake of media and notification audio is a `Waker` posted with `window_post`, and the WASAPI test seam of the notification worker is
`notification_audio_system.hpp`. The transport-free halves are shared files (`media_audio_ring.cpp`,
`notification_audio_mixer.cpp`, helpers in `audio_support.hpp`, `media_audio_shared.inc` and `notification_audio_shared.inc`:
the status, failure and control calls every worker includes, and `voice_audio_*_calls.inc`: the voice stop calls).
`pulse/media_audio_calls.inc` and `pulse/notification_audio_calls.inc` hold the launch and release calls that the PulseAudio and
AAudio workers share. `media_audio.cpp`, `notification_audio.cpp`, `voice_audio_*.cpp`
and `speech.cpp` in this directory stay the WASAPI and SAPI code; their Linux counterparts are in `pulse/` and `speechd/`. Change
bits of endpoint watching are in `endpoint_watch.hpp`; each backend fills them its own way (COM observers, a
`pa_context_subscribe` subscription).

## PulseAudio (`pulse/`)

- libpulse (`libpulse.so.0`: PulseAudio, pipewire-pulse, WSLg) is opened with `dlopen`; the declarations are
  `include/maicord/platform/audio/pulse/abi.hpp`, checked against libpulse-dev by `python tools/check_dlopen_abi.py pulse` (functions,
  constants, struct layouts).
- With no libpulse or no server audio is an unavailable state (empty device lists, a `waiting` capture, a device error in the
  notification status, a device or server error in the media status), never a crash.
- The voice output worker wakes once for each server request and writes all of it, as the WASAPI loop fills its whole
  buffer. Its stream has no prebuffer, so the server reads one cycle (its quantum) even when less is queued. A worker
  that wrote at most 20 ms fell further behind in each cycle of 1024 or 2048 frames (a forced quantum,
  `pulse.min.quantum`), and the server dropped everything written behind its read position. The notification worker
  writes all of each request too: its 20 ms fill before the start lost the start of a sound to a larger first cycle.
- The media worker keeps a frame in its ring until the server has read it, not until it is heard: WSLg's RDP sink reports
  0.4 to 1 s of latency, more than the video session's ring of 8192 frames. Its stream asks for the server's prebuffer, so
  a stream that runs dry waits and drops nothing.
- When the server does not answer in 3 s or refuses the connection (WSLg's server stalls while its RDP sink waits for
  Weston), the media worker tries two more times, 1 s and 2 s later, and shows buffering. A pause, a seek or a new play
  cancels the retries. After the last one the error is `MediaAudioError::server`, which the player shows as "Sound server
  not answering". `tools/test_pulse_stall.sh` runs `maicord_pulse_stall_*` against a private pulseaudio that the test
  stops with SIGSTOP.
- Tests: `maicord_audio_pure` (the transport arithmetic with an injected clock), `maicord_notification_audio` (logic shared with
  Windows), `maicord_audio_no_server` and `maicord_audio_no_library` (`MAICORD_PULSE_LIBRARY` names a library that does not exist;
  a test hook). `tools/test_pulse_audio.sh` runs the opt-in `maicord_pulse_loopback` against
  WSLg's PulseServer, `$PULSE_SERVER` or a private `pulseaudio` (`--private`): it loads a null sink, plays voice, notification and
  media audio into it and records the sink's monitor with the voice capture. `--quantum 2048` runs it on
  pipewire-pulse with PipeWire's `clock.force-quantum` set to 2048 frames, and sets it back to 0 at exit.

## Text to speech (`speechd/`)

"Speak message" and Settings > Accessibility's Text-to-Speech rate Preview are the callers of `speech_speak`; the message "tts" flag is always false and the client reads no notification
aloud, as on Windows. It is speech-dispatcher through `libspeechd.so.2` (`dlopen`; `include/maicord/platform/audio/speechd/abi.hpp`,
checked by `python tools/check_dlopen_abi.py speechd`).

- The client name is `maicord` on `spd_open2` (single threaded, the default address, so `$SPEECHD_ADDRESS`, with the daemon's
  autospawn); `spd_cancel` before each `spd_say` at priority text (SAPI's `SPF_PURGEBEFORESPEAK`); `spd_cancel` and `spd_close` at
  release.
- The voice and language are the user's: the daemon's own configuration and its per-client section for `maicord`. So is the rate
  until Settings > Accessibility's Text-to-Speech rate moves it: `spd_set_voice_rate` (its -10..10 step x 10) on the connection when
  it differs from the one set last; a new connection starts from the configured rate again.
- A text goes in as its valid UTF-8 prefix, cut at 4096 bytes and at the first NUL. With no library, no daemon (not retried: each
  try can wait on the spawn) or a refused say the call returns false and the caller logs `speech_unavailable`; a failed say drops the
  connection so the next call opens another.
- Tests: `maicord_speechd_no_library` / `_no_daemon`, and `tools/test_speechd.sh`
  (`maicord_speechd_live`: a private `speech-dispatcher` with its dummy module; its log shows both texts in order, the second after a
  cancel, the invalid one never, the client removed at release).

## AAudio on Android (`android/`)

`libaaudio.so` (declarations in `include/maicord/sys/android/aaudio.hpp`, checked by `tools/check_android_abi.py`). Each worker
owns its streams and reads or writes them from its own thread (`AAudioStream_read`/`_write`); no AAudio callback is used. Buffers
as on Linux: 20 ms voice and notification output, 40 ms media and capture.

- Voice output: 48 kHz stereo PCM16, usage voice communication (Android routes it to the earpiece, speaker or headset and ducks
  other apps). Each 10 ms write waits for room, which paces the loop. Capture: 48 kHz mono, input preset voice communication
  (the device's echo cancellation and noise suppression) or voice recognition (unprocessed) as `communications` asks; each read
  waits for 10 ms. Android chooses the devices: the endpoint ID is ignored and the selectors list only "Default".
- Media: float at the source rate, usage media; notifications: PCM16 at 44.1 and 48 kHz, usage notification (its volume and Do
  Not Disturb apply). The clock is the device's timestamp carried forward; a stream's end is waited for as long as its buffer and
  500 ms. AAudio streams have no volume, so the media volume multiplies the source gain as the worker renders.
- A stream whose device went away is disconnected: the worker closes it and opens another, which AAudio routes to the device now
  in use (the voice workers within a second, media within 10 ms, replaying what the device had not read).
- Without the RECORD_AUDIO permission the capture stream does not open: the status stays `waiting` and the open is retried every
  second. Asking for the permission, text to speech (`TextToSpeech` reports readiness through a Java listener) and pausing media
  when headphones are unplugged need the Java adapter; `speech_speak` returns false until then.

## Opus from WebM (`src/media/containers/webm_opus.cpp`), on both systems

YouTube's Opus formats (itags 249 to 251) are WebM files. `webm_opus.cpp` reads one Opus track in place as a grid of packets
of one length, from a sparse source, and `mp4_fragment_audio.cpp` gives it to the session through the calls the AAC formats use.
The session's audio pump decodes the packets with MaiCord's Opus decoder into float (`opus_decode` with `wide`), so a peak above
full scale reaches the transport. The fetch (`progressive_video_fetch.cpp`) starts again with the AAC format when the reader
refuses a file. `tests/fixtures/webm` holds a file from ffmpeg with libopus and ffprobe's packet list.
`maicord_webm_opus` reads the fixture, a copy without Cues, a sparse copy and damaged copies. `maicord_progressive_video`
(Windows) covers the fetch: seek, URL refresh and the fallback.

## AAC (`src/media/audio`), on both systems

Playback (`src/app/media/account_video_session_audio.cpp`) calls the in-house decoder `src/media/audio/aac.cpp` directly
(no libm, no allocation: the decoder lives in the playback workspace's pages): one packet in, its PCM out. AAC-LC: mono
and stereo, section and scalefactor data, Huffman codebooks, pulses, M/S, intensity stereo, PNS, TNS, sine and KBD
windows, long and short blocks. HE-AAC: spectral band replication in its high-quality (complex QMF) form (`aac_sbr.cpp`)
and the baseline parametric stereo tool of the HE-AAC v2 profile
(`aac_ps.cpp`: 20 stereo bands, IPD/OPD skipped), signalled explicitly or implicitly: `aac_configuration_decode` treats a plain
AAC-LC configuration at 24 kHz or less as HE-AAC at twice the rate and a mono HE-AAC core as stereo, as the standard
specifies, so such a stream without SBR data plays its core upsampled. One DCT-IV (an FFT of half its points between two
rotations) serves the IMDCT and both QMF banks. `src/media/audio/aac_tables.inc` and `aac_sbr_tables.inc` hold the standard's
tables, made from libavcodec's; the rest is computed when a decoder opens. `tests/fixtures/aac` holds libavcodec's AAC-LC and
the FDK encoder's HE-AAC encodes with libavcodec's decodes (`tools/generate_aac_fixtures.py`). `maicord_aac` compares the
decoder with libavcodec (AAC-LC within half a PCM16 step, HE-AAC within a 95 dB PSNR floor), feeds the MP4 and ADTS paths,
builds a pulse frame by hand and corrupts frames.
