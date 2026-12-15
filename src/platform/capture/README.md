# Screen, window and stream audio capture (Go Live)

What a Go Live stream shows and plays: `include/maicord/platform/capture/screen_capture.hpp` (the source list, picker
thumbnails, and the frames of a running capture) and `include/maicord/platform/audio/stream_audio.hpp` (what the computer
plays, for the stream's Opus encoder). Library `maicord_capture`. The pure rules both systems share (which windows the
picker lists, the thumbnail steps, the frame cap, cut names) are `capture_policy.hpp`.

## The frame contract

A frame is valid during `CaptureSink::frame` only, on the capture's own thread. The consumer (the Go Live encoder)
enqueues its GPU reads before it returns and keeps nothing. Nothing is copied through the CPU:

- **Windows:** a BGRA texture on the renderer's multithread-protected device. The consumer's reads are queued on the
  same immediate context before the buffer goes back to the system, so they come before the next write.
- **Linux:** the compositor's dma-buf (one plane of packed RGB: XR24, AR24, XB24 or AB24, linear or with the implicit
  modifier) with its pitch and offset. The dma-buf's implicit fences order the consumer's GPU reads.

`timestamp_us` is the client clock (`clock_now_microseconds()`) at composition: the
capture's own time where the system gives one (WGC's SystemRelativeTime, Desktop Duplication's LastPresentTime, the
PipeWire header meta's pts), arrival time otherwise. Stream audio blocks carry the same clock. Frames come only when the
picture changes, and no closer together than `max_fps` allows (`CapturePacer`, which keeps a source at the cap intact
through jitter).

## Windows

| Build | Screens | Windows | Cursor | Stream audio |
| --- | --- | --- | --- | --- |
| 1809 to 1909 (17763-18363) | DXGI Desktop Duplication, cursor drawn in with DrawIconEx | WGC, with the yellow border | always in the picture (WGC) | none: no loopback can leave MaiCord out |
| 2004 to 21H2 of Windows 10 (19041-19044) | Desktop Duplication | WGC, with the border | can be left out (IsCursorCaptureEnabled) | process loopback: a window's process tree, or everything but MaiCord's tree |
| Server 2022, Windows 11 (20348+) | WGC, borderless | WGC, borderless | can be left out | process loopback |
| 24H2 (26100+) | as above; the frame cap is also the system's (MinUpdateInterval) | | | |

- **WGC** (Windows.Graphics.Capture) is called through its ABI by vtable slot (`windows/capture_abi.hpp`, beside the
  toast path's helpers), with no projection headers: GraphicsCaptureItem from the HWND or HMONITOR, the free-threaded
  frame pool (`CreateFreeThreaded`, in 1809) on the renderer's device, `FrameArrived` setting the capture thread's event.
  A window that resizes recreates the pool at its new size; the frame says which part of the texture is the picture.
  Borderless capture asks `GraphicsCaptureAccess.RequestAccessAsync(Borderless)` once (answered at once for a desktop
  application) before `IsBorderRequired(false)`.
- **Desktop Duplication** serves screens where the border cannot be turned off. The desktop image is copied on the GPU
  into a GDI-compatible texture (the cursor is drawn into that one, never into the system's). A screen duplication cannot
  serve (another adapter drives it, a rotated mode) goes to WGC with its border; the secure desktop and mode changes
  (access lost) are waited out.
- **Thumbnails** never show a border: WGC where it is borderless, Desktop Duplication for screens before that, and
  `PrintWindow(PW_RENDERFULLCONTENT)` into a GDI-compatible texture for windows before that. The picture is reduced on
  the GPU with GenerateMips to the first level that fits, and that level alone is read back as RGBA.
- **Sources:** screens first (the primary first, "Screen N"), then visible, uncloaked, titled, unowned top-level windows
  that are not tool windows, the desktop, or MaiCord's.
- **Minimized windows** send no frames; `CaptureSink::minimized` reports each change (the stream pauses meanwhile, as
  Discord's does).
- **Stream audio:** WASAPI process loopback, 48 kHz stereo PCM16 converted by the engine, stamped with each packet's
  QPC time: the `VAD\Process_Loopback` device activated through `ActivateAudioInterfaceAsync` (mmdevapi.dll, resolved at
  run time) with `AUDIOCLIENT_ACTIVATION_PARAMS`. Before 19041 there is none: the only loopback there is the device's
  whole mix, which carries the call (subtracting what MaiCord wrote leaves a residue, since the engine applies session
  volumes and effects first), so `stream_audio_method()` reports `unavailable_windows_version` and the UI says why.

## Linux

- **Picker:** the xdg-desktop-portal ScreenCast interface over a session-bus connection of the capture thread's own
  (`src/platform/dbus`): CreateSession, SelectSources (the kinds asked for, one source, the cursor drawn in or hidden
  where the portal offers the mode), Start (the portal's own picker; a cancel ends the capture as denied),
  OpenPipeWireRemote. MaiCord lists no sources and makes no thumbnails there. Session.Closed (the user stopped sharing
  from the desktop) ends the capture as closed.
- **PipeWire:** `libpipewire-0.3.so.0` is `dlopen`ed (`include/maicord/platform/capture/pipewire/abi.hpp`, checked by
  `tools/check_dlopen_abi.py pipewire`): absent means capture is unavailable. The consumer offers packed RGB as dma-bufs only,
  with the linear and implicit modifiers as a mandatory choice the producer narrows and the consumer fixes (PipeWire's
  dma-buf negotiation), and asks for the header meta. A compositor that can only give shared memory negotiates nothing
  and the capture ends as unsupported: pictures are never copied through the CPU. The newest buffer of each cycle is
  handed over; older ones go straight back. A stream that does not reach the portal's node within 10 s fails.
- **Stream audio:** a PipeWire capture stream (48 kHz stereo S16LE, not autoconnected: a session manager would link it
  to a microphone) that MaiCord links itself, through the link factory, to the output ports of every playback stream
  (`media.class` Stream/Output/Audio) whose `application.process.id` is not MaiCord's (`linux/stream_audio_routes.hpp`):
  left to left, right to right, mono and centre to both. The registry keeps the set current as streams come and go, and
  PipeWire mixes what is linked, after each stream's own volume. MaiCord's audio reaches PipeWire through pipewire-pulse
  with its process id, so the call is never in it. Without libpipewire or a daemon socket `stream_audio_method()`
  reports `unavailable_no_pipewire`: never a sink monitor, which would carry the call.

## Android

MediaProjection (`android/capture.cpp`) through JNI and three forwards of the adapter: `MainActivity.run` starts the
consent dialog on the main thread (`runOnUiThread`), `onResult` brings its answer, and `Projection.java` (the
`MediaProjection.Callback` Android 14 asks for; a class apart, so that the activity's start does not load
`MediaProjection.Callback`; Android 13 shares without a callback) reports the user's stop and the content's new size.
The consent dialog is the picker (`system_picker`: the whole screen, or one app on Android 14+).

- **Order** (Android 14): consent (request code 1, which `src/app/android/entry.cpp` dispatches), then the call's
  foreground service with the mediaProjection type (`application_android_call_share`, which the entry sets with
  `capture_android_set_foreground` at the start; without it `capture_support()` offers nothing), then the projection,
  its callback and one virtual display (a projection takes no second one).
- **Zero copies:** the virtual display mirrors the screen (`VIRTUAL_DISPLAY_FLAG_AUTO_MIRROR`) straight into the
  encoder's input window at the encoded extent (`include/maicord/platform/capture/capture_target.hpp`): the encoder
  publishes each window it makes, and the display follows it (`setSurface`, `resize`). A `CaptureFrame` carries no
  picture, only the content's extent, at the start and after each change (`onCapturedContentResize`, Android 14+), so
  the stream fits its encoded extent to it. There is no self-preview.
- **Stream audio:** AudioPlaybackCapture over the same projection (an `AudioRecord` at 48 kHz stereo PCM16 read on a
  thread of its own): media, game and unknown usages of the other apps. MaiCord's own playback is excluded by its uid,
  and a call's audio (voice communication) is never capturable. It starts with the projection (or at once when that
  runs), and needs RECORD_AUDIO, which the call already holds.
- One capture at a time; its callbacks run on the main thread under the lock `capture_stop` takes.

### Camera

The call's camera (`include/maicord/platform/capture/camera_capture.hpp`, `android/camera.cpp`): Camera2 through the NDK
(`libcamera2ndk.so`). One capture session draws each picture into the camera encoder's input window (the capture
target, as a shared screen does) and into an image reader (`AIMAGE_FORMAT_PRIVATE`, GPU-sampled), whose newest image is
the self-view: an external texture over its hardware buffer, as the video decoders' pictures are, given back behind the
renderer's read fence.

- **Extent and rate:** 1280x720 where the camera draws it into a surface (`ACAMERA_SCALER_AVAILABLE_STREAM_CONFIGURATIONS`),
  else 640x480; the record template's steady 30 fps (Discord's mobile camera default, 720p30).
- **Orientation:** pictures keep the sensor's orientation (no copy turns them). `camera_orientation` gives the clockwise
  quarter turns that make them upright, from `ACAMERA_SENSOR_ORIENTATION` and `Display.getRotation()`, as libwebrtc's
  Camera2Session computes it (the back camera counts the display's rotation the other way); the stream sends it in the
  video orientation extension, and the self-view applies it.
- **Switch:** `camera_switch` closes the device and opens the other facing one into the same windows.
- **Permission:** CAMERA, asked for at the first use (`requestPermissions`, code 3); the answer arrives through
  `MainActivity.onPermissionsResult(3)` (`camera_android_permission_answered`), a refusal ends the capture as denied. A
  process without Java (a test executable) has no runtime permission to ask for, and the camera service decides.
- A new encoder window (or none) makes the session again with the outputs there are; the device stays open.
- **Luma pictures** (`CameraSink::luma`, Scan QR Code: `src/app/android/qr_scanner.cpp`): a third output, a CPU-read
  `AIMAGE_FORMAT_YUV_420_888` reader (1280x720 where the camera gives that format, else 640x480) whose listener hands the
  newest picture's luma plane to the sink on the reader's own thread, one at a time (`acquireLatestImage` drops what
  came meanwhile); the session then uses the preview template's continuous autofocus. `camera_stop` waits for a picture
  the sink is reading before it deletes the reader.
- **In the call** (`MAICORD_CAMERA_SEND`: Android and the tests; a desktop camera later is the switch and a source): the
  account module owns the camera and its encoder (`src/app/voice/camera_devices.cpp`); the call bar's camera button
  turns it on (front) and off, and leaving the call turns it off. Your tile shows the self-view while it is on
  (`src/app/voice/call.cpp`: the camera's preview picture as call video under a local SSRC, turned upright, no receive
  want, like Go Live's self-preview). The Gateway worker's camera stream
  (`src/app/voice/camera_send.cpp`, driven with the call's receive path) offers the encodable codecs in Select
  Protocol, announces the camera stream (Ready's SSRCs, 720p30, 3.5 Mb/s at most) in Video (op 12) while it sends and
  clears it after, and sends each unit sealed by the call's DAVE session through the Go Live sender on the call's
  transport, with the video orientation extension (4). Other systems answer `camera_count() == 0`
  (`camera_none.cpp`). Test: `maicord_voice_setup`'s `test_camera_send` (a fake camera and connection: the offer, op 12
  and its JSON, the RTP packets and their extensions, PLI and DAVE keyframes, a new extent, the clearing).

## Tests

- `maicord_capture` (both): the picker, thumbnail, frame-cap and name rules. Windows: the WGC and process loopback ABI
  against the SDK (`tests/platform/sdk_abi.cpp`, SDK includes: IIDs, slots, class names, constants, the
  activation parameters' layout), the methods per build, the real source list's order (read, never captured or printed),
  and the GPU thumbnail of a synthetic texture. Linux: the negotiation PODs and the audio format byte for byte against
  libspa's builder, the format reader against hostile input, the fourccs, and the stream audio routing rules.
- `maicord_capture_portal` (Linux, `tools/test_dbus.sh`): the portal flow against the ScreenCast mock of
  `tests/platform/dbus/mock_services.py` (the options of each request, the cancel, a remote without PipeWire, the
  session closed every time, a stop during the dialog); `_bare`: no portal, unsupported.
- `maicord_capture_pipewire` (Linux, `tools/test_capture_pipewire.sh`): the consumer against a private PipeWire daemon
  and a synthetic dma-buf source (dumb buffers of `/dev/dri/card0`), linked by the script as a session manager would:
  the modifier fixed, every frame the source's own dma-buf with its layout, timestamp and pattern, and no frame or
  failure once the source goes.
- `maicord_stream_audio_pipewire` (Linux, the same script): stream audio against the private daemon (with a dummy
  driver) and two synthetic players started after the capture, one with MaiCord's process id: only the other is heard,
  on both channels, at its level.
- `MaiCordCameraAndroidTests` (Android, `tools\build.cmd -Android -Test`; status 77 without a camera, GLES, an H.264
  encoder, or a camera service that serves the process): the back camera into the H.264 encoder and the self-view for
  two seconds, every unit decoded back by the Android stream decoder and matched with the self-view pictures of the same
  capture at 30 dB or better (mc37's emulated camera: 32.6 to 38.1 dB worst over five runs), the orientation, and the
  switch to the front camera with units coming on. mc37 serves it to a root shell (`adb root`).
