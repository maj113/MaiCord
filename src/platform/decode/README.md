# Video decode on Linux and Android

The live stream decoder behind `gpu_stream_decoder.hpp` is shared: `gpu_stream_decoder.cpp` (queue, decode thread, hold
rules) and the codec backends (`h264_gpu_stream_decoder.cpp`, `hevc_gpu_stream_decoder.cpp`, `av1_gpu_stream.cpp`) build
on both systems over `gpu_stream_decoder_backend.hpp`, and submit through DXVA (`gpu_stream_dxva.cpp`) on Windows and
`vaapi/va_stream.cpp` here. So is the HEVC movie decoder (`hevc_gpu_decoder.cpp`). `linux/` holds the choice of tier
(`stream.hpp`) and the H.264 movie decoder (`h264_file_decoder.cpp`; both run under the shared `mp4_decoder.cpp`); the
other DXVA files are Windows-only. Backends never call GL: they publish planes (`include/maicord/gpu/video_planes.hpp`,
`src/gpu/gles/video_planes.cpp`) that the renderer realizes as GL textures.

## Tiers

A stream starts on the hardware tier (`vaapi/`) and falls to the software tier (`software/`: `libdav1d.so.7`/`.6` for
AV1, `libopenh264.so.7`/`.6`/`.8` for H.264, 8-bit 4:2:0, CPU planes uploaded as textures) when the probe lists no
hardware codec or the hardware gives up (the profile, AV1 film grain, three failed pictures in a row). Every soname is some
supported distribution's: dav1d `.6` is Debian 12 and Alpine 3.18, `.7` Ubuntu 24.04 and the rest (Ubuntu 22.04's `.5`, dav1d
0.9, has another layout and is not opened); OpenH264 `.6` is Ubuntu 22.04, `.7` Debian 12, Ubuntu 24.04 and Alpine, `.8` Fedora,
openSUSE and Arch. No software HEVC; the live software tier refuses B slices (OpenH264 returns pictures in decode order).
`video_capability.hpp` turns the probes into what Discord is offered. Movies play on both tiers in presentation order
(libopenh264 is the reorderer); HEVC movies need a VA-API driver.

A live stream that no tier decodes (the hardware gave up and no software tier exists, as for HEVC) keeps `unsupported` in
its published stats. A verdict that the software tier takes over is never published. The call decoders
(`app/voice/video_stream_decoders.cpp`) then log `video_decode_unsupported` and report the stream as undecodable, as
they do for a stream that receives packets for 5 s without a picture (`video_stalled`, `app/voice/video_sink.cpp`). The
call view shows "This video can't be played on this computer" in place of the spinner. After an H.265 decoder gives up,
the call decoders stop offering H.265, so the next connection asks senders for another codec. A new renderer device
probes again.

A movie that no tier can decode because the computer has no decoder for its codec (no VA-API profile and no
libopenh264 for H.264, no VA-API HEVC profile for HEVC) fails with `kVideoDecoderMissing` (`h264_gpu_decoder.hpp`; on
Windows, a GPU without the DXVA profile). The client does not try that movie again in the session, and its media box
shows "Install OpenH264 to play this video" or "No decoder for this video format". A stream that a decoder
refuses or that is damaged keeps the old result: a retry after 60 s, or none for a stream the parser refuses.

## VA-API (`vaapi/`)

`libva.so.2` and `libva-drm.so.2` are `dlopen`ed (libva 2.14, Ubuntu 22.04, is the floor). `MAICORD_VAAPI=off` disables
the tier; `MAICORD_VAAPI_DEVICE` names the render node. The render node is the one EGL reports for the renderer's device
(`EGL_EXT_device_drm_render_node`), else the first `/dev/dri/renderD*` a display initializes on.

- **Probe** (once, `driver()`): profiles with a VLD entry point, 8-bit 4:2:0, normal slice mode; then one real 64x64
  surface per path (NV12, and P010 for AV1 when the profile lists `VA_RT_FORMAT_YUV420_10`) is exported and its planes
  are imported by the renderer's EGL, modifier included. A driver whose surfaces EGL cannot sample leaves no hardware
  codec. The same surface tells whether `vaSyncSurface2` works.
- **Surfaces**: NV12 (P010 for 10-bit AV1) with `VA_SURFACE_ATTRIB_USAGE_HINT_DECODER | EXPORT`; a driver that refuses the
  hints gets the plain request.
- **Sync**: `picture_end` only submits. `export_picture` waits (`session_sync`: `vaSyncSurface2` with a 1 s timeout when the
  probe found it working, else `vaSyncSurface`), so a picture that is never shown is never waited for, and a hung GPU fails
  the picture instead of the decode thread. `session_destroy` waits for a picture nobody waited for. Reads by GL rely on the
  driver's implicit dma-buf fences after that wait; there is no explicit sync-file use (`DMA_BUF_IOCTL_EXPORT_SYNC_FILE`
  would be wrong on nvidia-vaapi-driver, whose fences are not in the dma-buf, and the CPU wait is already before the export).
  The other direction too: the implicit fences order work in the order it is submitted, and a picture's surface may take the
  next picture as soon as the renderer acknowledges it, so the renderer submits its conversion (`glFlush`,
  `src/gpu/gles/video_frame.cpp`) before it acknowledges. Left in the GL context until the frame's swap, the conversion would
  run after that decode and show the later picture (a B picture's surface goes back to the free list at once).
- **Export**: `vaExportSurfaceHandle(DRM_PRIME_2, READ_ONLY | SEPARATE_LAYERS)`: one layer per plane (R8 and GR88, R16 and
  GR1616), because the conversion is a compute shader that fetches texels and cannot sample the external-only image a
  composed NV12 layer gives. A layer's second plane is the compression metadata of a tiled modifier (Intel media
  compression): it becomes plane 1 of the EGL image. The modifier goes in with
  `EGL_EXT_image_dma_buf_import_modifiers`; a modifier EGL does not list for the format (or lists as external-only) is
  refused (`gpu_dmabuf_plane_supported`) instead of being read as linear.
- **Kept exports**: every picture is still exported (drivers do work at export, and the export is where a driver may hand out
  a different buffer), but on drivers that hand out one dma-buf per surface (`exports_are_stable`: vendor string
  Mesa Gallium, Intel iHD, Intel i965) the EGL images and GL textures of the previous export of the surface are reused when
  the export names the same dma-buf inodes and layout (`export_identity`, `statx` inode of every plane). Others
  (nvidia-vaapi-driver copies the picture into its buffer at export) are imported again for every picture.
- **10-bit**: AV1 Profile 0 10-bit into P010, refused for BT.2020 matrices (no tone mapping). The shader reads a normalised
  sample times 255 as 8 bits, which is 0.4% under the 10-bit value divided by four: luma and chroma land within one 8-bit
  level and a channel within four after the matrix (`maicord_video_dmabuf`). HEVC Main10 and H.264 High10 are not decoded
  (the shared parsers refuse them).
- **Film grain**: not requested. VA-API applies grain into a separate `current_display_picture` surface on drivers that
  support it, with no capability to query; a stream with grain goes to dav1d.
- **Failures**: a shown picture that decoded, exported and imported clears the failure streak; three in a row hand the
  stream to the software tier.

## Android

AMediaCodec (`android/`), chosen per codec at run time: a session is `AMediaCodec_createDecoderByType` of `video/avc`,
`video/hevc` or `video/av01`, the platform's first decoder for the type, which media_codecs.xml orders hardware first.
`codec_probe` creates one of each at the first call and keeps the answer: a decoder named `c2.android.*` or `OMX.google.*`
is the platform's software one, and `video_capability.hpp` decides the offer as on Linux (HEVC only in hardware, a
software-only codec offered last). VP9 has no decoder anywhere in MaiCord (embeds pick H.264), so none here.

- **Output, no copy of a picture**: the decoder renders into an `AImageReader` (`AIMAGE_FORMAT_PRIVATE`, the decoder's own
  layout, usage `GPU_SAMPLED_IMAGE`). Each picture output is released to the reader at once and taken as an image; its
  `AHardwareBuffer` becomes a plane (`gpu_video_plane_import_hardware_buffer`: `eglGetNativeClientBufferANDROID`,
  `EGL_NATIVE_BUFFER_ANDROID`), one `GL_TEXTURE_EXTERNAL_OES` texture that is the frame's texture and both its views. The
  Android shader pack's `video_frame` is the shader's `EXTERNAL_IMAGE` form: it samples the external texture (the
  driver converts YUV to RGB with the colour space the decoder gave the buffer) and does the crop, rotation and box
  reduction as on the other systems. The CPU copies only the bitstream, into the decoder's input buffer.
- **Buffers and slots**: decoder and reader circulate a fixed set of buffers, so a buffer's plane is made once and kept
  by `AHardwareBuffer_getId` (24 at most); a new geometry drops the planes of the old buffers. A session keeps three
  images (slots): the newest shown, one a reader holds (`gpu_stream_decoder_hold`) and the one arriving; a slot's image
  goes back to the decoder only when a later picture takes the slot, behind the fence of the GPU's last read of it:
  after each conversion of a picture the renderer makes an EGL native fence (`EGL_ANDROID_native_fence_sync`, flushed),
  which the plane keeps, and the decoder hands its file descriptor back with the image (`AImage_deleteAsync`). A
  driver without native fences gets an `EGL_KHR_fence_sync` fence that the decode thread waits for before the release.
- **Live streams** (`android/stream.cpp` under the shared queue and thread): low-latency, real-time priority, a
  nominal 1280x720 configuration the decoder adapts from. A unit waits for its picture up to 100 ms; a wait that ends
  empty teaches the stream one more picture of decoder delay. Loss and refusals behave as on Linux; three failures in a
  row give the stream up as unsupported.
- **Movies** (`android/movie.cpp`, H.264 and HEVC Main under the shared demuxer and `../h264_movie_shared.inc`): the units
  go in as Annex B with the avcC or hvcC parameter sets first after each start and seek, with their presentation times;
  the decoder reorders, and a picture comes out with its unit's time and duration. HEVC movies play on every device
  (the platform's software decoder where the hardware has none); a device without the decoder reports
  `kVideoDecoderMissing`.
- **Colour**: the GPU driver converts the buffer with the colour space the decoder gave it, which Android derives
  from the whole VUI colour description (for the H.264 fixtures, matrix BT.709 with unspecified primaries, the
  platform decoders say BT.601). Certified devices are held to it by CTS (`MediaVulkanGpuTest` decodes into
  `AIMAGE_FORMAT_PRIVATE` images and checks the colours through the driver's suggested YCbCr conversion). The emulator
  is not: under ANGLE on gfxstream (mc37) every picture comes out as BT.709 full range, so its colours are not the
  device's.
- **Tests**: `maicord_video_stream_software` and `maicord_mp4_decoder_linux` run on Android too
  (`MaiCordVideoStreamTests`, `MaiCordMp4DecoderTests`). As the driver's conversion is the device's, each picture is
  held to 40 dB under the closest standard conversion (BT.601 or BT.709, limited or full range) of the reference
  decoder's picture; another picture of the fixtures stays below 27 dB. A test executable has no binder threads of its
  own, which the decoders answer through: `tests/support/test_start_android.cpp` starts them.

## Tests

`maicord_video_software` (exact against libavcodec), `maicord_video_stream_software` (decode, plane import, GLES conversion
against a CPU reference), `maicord_vaapi_parameters` (every VA parameter against the DXVA builders and the libavcodec
oracle, bit depth, film grain), `maicord_video_hardware_tier` (tier choice, fallback, a session against a recording libva:
call order, waits and timeouts, surface requests, movie samples; and, over real dma-bufs, the import and the kept exports),
`maicord_video_capability` (capability policy, dma-buf layouts, the EGL attribute list, export identity, driver stability,
the plane pool), `maicord_video_dmabuf` (NV12 and P010 dumb buffers imported, converted and compared with the CPU, a rewrite
of the buffer seen through the same planes, and the per-frame cost of importing again against keeping the images),
`maicord_mp4_decoder_linux`. The dma-buf tests use the dumb buffers of `/dev/dri/card0` (`tests/support/dumb_dmabuf.hpp`:
vgem in a VM or WSL, writable by the `video` group) and skip without it or an EGL that imports. `python
tools/check_video_abi.py` compares `include/maicord/platform/decode/vaapi/abi.hpp` and `software/abi.hpp` with libva-dev,
libdav1d-dev and libopenh264-dev. The fixtures are libavcodec's encodes and decodes (libx264, libx265, libaom and the MP4
muxer).

No test decodes through a real VA-API driver (vgem has none; Mesa's d3d12 VA driver does not initialize on WSL's vgem node
here). To validate on hardware: decode on Intel (iHD, Gen9 and Gen12+ with media compression), AMD (radeonsi) and NVIDIA
(nvidia-vaapi-driver, `nvidia-drm.modeset=1`), check the log lines at start (the vendor string, then `vaapi_ready` with its
`codecs` and `features` fields: bit 0 10-bit, 1 timed sync, 2 stable exports), watch for `dmabuf_modifier_unusable`, and compare a live
stream with the software tier.
