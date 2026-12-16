# OpenGL ES backend (`src/gpu/gles`)

The Linux implementation of `include/maicord/gpu/api.hpp`: OpenGL ES 3.1+ on EGL, `libEGL.so.1`, `libGLESv2.so.2` and
`libwayland-egl.so.1` opened with `dlopen`. The renderer above it is the Windows one (`src/render/d3d11`), so the API keeps
D3D11's vocabulary (immediate-mode state, views, constant/instance buffers) and this backend applies that state to GL when a
draw or dispatch happens.

| File | What |
|---|---|
| `loader.cpp`, `internal.hpp` | library loading, entry-point tables (`include/maicord/sys/linux/{egl,gles}.hpp`), handle slabs, state tracker |
| `device.cpp` | display and config choice, context, caps probe, prestart worker |
| `resources.cpp` | buffers, textures, views, samplers, map/update/copy/readback |
| `draw.cpp` | program cache (one link per vertex/pixel pair), resource binding from the shader manifests, draws, dispatches |
| `shader_pack.cpp` | the GLSL pack (`tools/build_gles_shader_pack.py` over the hand-written `src/render/shaders/gles`, one solid zlib stream), shader and compute-program creation; package shaders get a define after `#version` that adds an unfoldable zero to each `texelFetch` coordinate (Mali-G715 r38p1 fetched the wrong texel for a value plus a large constant) |
| `surface.cpp` | the offscreen frame texture, the damage blit into the EGL window, buffer age, the frame clock; on Android the window buffers: hardware buffers the renderer draws into, shown on a surface control under the activity's window (`gpu_surface_begin_frame` picks the buffer; `gpu_surface_trim` keeps two after 10 s without a frame, and releases one beyond two that no frame drew into for 10 s), with the EGL window path as the fallback |
| `sync.cpp` | timer queries, fences |
| `video_*.cpp` | dma-buf EGLImage import and the video frame conversion |

## Rules

- All GL runs on one thread. The prestart worker owns the context until `claim_context()` (called by `gpu_surface_create` and
  `gpu_device_prestart_wait/finish`); never add a GL call that can run on another thread.
- Every pipeline the renderer draws with is warmed on the worker by `d3d11_draw_pipeline_warm`, on a target of
  `gpu_surface_format(nullptr)` (the frame's own format). The warm-up must use the format and state real draws use: a driver
  that compiles on the first draw (d3d12 pipeline states, llvmpipe's LLVM) compiles again on the first frame otherwise.
- The pack order is `ShaderId` order (`MAICORD_SHADER_ORDER`), with `fx_composite_weight` (a `ShaderId` of this backend
  alone) last; the variants that replace a shader on a device that cannot run it go after it (`GLES_VARIANTS`). Compute
  programs are shared per pack entry (`GlesComputeProgram`): creating the same shader twice costs one compile. The manifest
  rows a shader is bound by come from its source (`layout(binding = N)` and the `//!` register comments), never from a table.
- An empty constant slot or shader-resource buffer slot reads zeros, as in D3D11 (the renderer leaves the pixel b1 empty
  without a background or text effects): the draw or dispatch binds a buffer of zeros there (`zero_uniform_buffer`), as
  large as the largest uniform block of the programs linked so far. GL leaves a block without a buffer undefined; Mali's
  driver (G715, r38p1) faults on such a draw and loses its queue (`CET: cpu queue set unrecoverable error`), after which
  every draw draws nothing, and it skips such a dispatch without a word.
- Requirements: ES 3.1 with `glCopyImageSubData` (ES 3.2, `GL_OES_copy_image` or `GL_EXT_copy_image`); device creation refuses
  a driver without it. `GL_EXT_blend_func_extended` is optional: the background-effect composite blends with a second fragment
  output, so a driver without it (Mali and PowerVR phone GPUs, among others; `GpuCaps::dual_source_blend` false) gets the
  composite as two programs of one output (`fx_composite_color` in place of `fx_composite_pixel`, and `fx_composite_weight`),
  and the renderer draws an adapted screen or add's cross-fade twice: what is behind times the weight, then the colour added.
  Every Mesa driver (radeonsi, iris, freedreno, panfrost, llvmpipe, d3d12, zink) and NVIDIA has both.
  `GL_EXT_disjoint_timer_query` is optional (no GPU timing: v3d has none); `EGL_EXT_buffer_age` and swap with damage are
  optional (a full blit and a full-damage swap: Mesa's software Wayland path has neither in 22.3, Debian 12), and swap with
  damage is looked up under both names (Mesa 22.3's Wayland platform has the EXT one, NVIDIA's egl-wayland the KHR one).
- A GPU reset is a lost device: with `EGL_EXT_create_context_robustness` the context loses itself on a reset, and each
  present and readback asks `glGetGraphicsResetStatus` (`check_reset`: Mali can finish a readback a reset cut short with
  no GL error); it then fails with `kGpuDeviceLost` and the renderer recovers on a new device. `gpu_device_lost` only
  reads the flag: it makes no GL call, so any thread may ask. After a
  reset this process's context caused (`GL_GUILTY_CONTEXT_RESET`), each new context asks for robust buffer access
  (`EGL_CONTEXT_OPENGL_ROBUST_ACCESS_EXT`): an access past a buffer then reads zeros, as in Direct3D 11, instead of losing
  the GPU queue again at each recovery (Mali).
- EGL 1.5 on every display: the context is made current without a surface (`EGL_KHR_surfaceless_context`; a window
  display needs it too, because its window surface comes later). A windowless display's config asks for
  `EGL_SURFACE_TYPE` 0: the default is `EGL_WINDOW_BIT`, which Mesa's surfaceless platform has no config for. dma-buf
  import uses `eglCreateImageKHR`, which `EGL_EXT_image_dma_buf_import` requires. Without `EGL_MESA_platform_surfaceless`
  the windowless device takes the default display (`eglGetDisplay`): NVIDIA offers only `EGL_EXT_platform_device` there.
- Compute group limits are capability data (`GpuCaps`): `colr_layers` has a 2-slice variant for devices under 512
  invocations. The GPU VP8 path needs one group of 512 invocations (`vp8_predict.glsl`, `vp8_filter.glsl`), above the
  ES 3.1 floor of 128, and 30208 bytes of shared memory (`vp8_filter.glsl`), above the floor of 16384 that v3d has:
  `media_atlas_gpu_vp8_supported` (`render/media/atlas_gpu.hpp`, through `renderer_vp8_gpu`) tests
  `max_compute_invocations` and `max_shared_bytes`, the media pump tells the account module (`media_vp8_cpu`), and on a
  smaller device lossy WebP stills and animation frames decode on the CPU into RGBA8
  (`src/app/media/cdn_media_pipeline.cpp`) without a VP8 shader ever being compiled (`maicord_vp8_cpu_route`).
- Direct3D 11 orders a dispatch's stores against the operations around it; here `glMemoryBarrier` does, both ways (ES 3.1
  7.11.2). After a dispatch, the next operation of any kind issues every bit first (`pending_barriers`). After a draw,
  clear, copy, blit, upload, readback or present, the next dispatch issues the shader image access and shader storage
  bits first (`dispatch_barriers`): its stores then wait until the operations before it are done with the memory, as when
  an animation frame is composed in place into the canvas that the previous frame's draws sampled (on a tiler their
  binned fragments run late). A run of dispatches, or of other operations, issues no more barriers.
- R8 with unordered access is stored as RGBA8 (ES 3.1 has no 8-bit single-channel storage image), four bytes for each
  byte of coverage. On Android the glyph and icon atlases are therefore R8 and sampled only: a raster dispatch writes an
  RGBA8 band of rows, which `gpu_blit_region` fills from the page first and copies back after (`GlyphAtlasGpu::scratch`).
- On Adreno 6xx a storage texture (RGBA8 with unordered access) is first used by an image store of one texel
  (`store_first`): that driver picks a texture's layout at its first use, and a clear, upload or draw first gives it
  the compressed layout, which a later image store copies to a second, linear allocation while the first one stays
  (a 2048 x 1024 media page held 17 MiB instead of 9). Adreno 7xx keeps one allocation either way, and an older 7xx
  driver (730) sampled the pages written after such a store as broken blocks.
- Adreno's driver keeps the memory of deleted textures for later ones. The Adreno 750 driver returns it only when the
  context stops being current, which it never does otherwise: after 10 s without a frame, `gpu_surface_trim` makes it
  not current and current again when textures were released since the last time (`released_texture_bytes`). A caller
  that releases a large set later (the renderer, 10 s after the window was hidden) does the same through
  `gpu_return_released_memory`. The Adreno 619 driver (V@0762.40) keeps the memory through this cycle, `glFinish` and
  `eglReleaseThread` alike.
- The window config is the one without alpha (the compositor reads the buffers as XRGB); a driver with only alpha configs gets
  `EGL_EXT_present_opaque` on the surface instead.
- A shader compile or program link leaves freed memory in the C library's heap; the next present hands it back to the system
  (`trim_pending`, `heap_trim()`). The pack is inflated whole by the first shader made after a present and freed by the
  next one: the shaders made in between take their text from it (`release_pack_text`).
- Test hooks (`test_hook`, test builds only): `MAICORD_GLES_MAX_COMPUTE_INVOCATIONS`, `_NO_TIMER_QUERY` and `_NO_DUAL_SOURCE`.
- Tests: `maicord_gpu_*` (goldens captured from Direct3D 11 in `tests/gpu/golden`, renewed by `tools/update_gpu_goldens.py`) run on
  llvmpipe anywhere and with `GALLIUM_DRIVER=d3d12` on WSL; `tools/test_gpu_surface.sh` shows the EGL window path on headless sway.

## Measured decisions (Mesa 25.2.8; llvmpipe, and d3d12 on WSLg with an RX 9070 XT)

Adopted: the warm-up fix and shared compute programs (first-frame CPU, cold caches: llvmpipe 2.2 s to 1.0 s, d3d12 0.7 s to
0.4 s); `EGL_EXT_present_opaque` as the fallback for alpha-only window configs; swap with damage and buffer age.

Not adopted, and why:

- Program-binary cache (`GL_OES_get_program_binary`, `EGL_ANDROID_blob_cache`): Mesa's own disk cache already takes llvmpipe's
  first present from 1.4-3 s to 0.15 s warm, and d3d12's compile is the vendor driver's (`$XDG_CACHE_HOME/AMD/DxcCache`), not
  something a GL program binary holds. A client-side cache would only duplicate both.
- `GL_KHR_parallel_shader_compile`: compile and link are 10% of the worker's time; the cost is at the first draw (pipeline
  state, JIT), which the extension does not move.
- Persistent-mapped rings (`GL_EXT_buffer_storage`): 100 times cheaper than a discard-map per megabyte on d3d12, but the renderer
  uploads 50-250 KB a frame: map and unmap together are 0.7% of the client's samples. The 60% `memmove` the d3d12 profile showed
  was `rep movsb` into write-combined memory, which the vector loops of `src/core/runtime_x64.cpp` avoid.
- Rendering straight into the window (no frame texture, no blit): the blit is 6 us of CPU on d3d12 and 1.6 ms of a 25 ms frame on
  llvmpipe; direct rendering would need a Y flip in every vertex shader and a repaint of what a buffer of age 2-3 misses, which
  costs more than the blit it saves.
- `EGL_KHR_partial_update`, `glInvalidateFramebuffer`: the frame texture persists between frames by design.
- `EGL_ANDROID_native_fence_sync`: the fences poll `glClientWaitSync` once a present; no pollable-fd driver to measure on.
- Device choice (`EGL_EXT_platform_device`): the Wayland platform display already follows the compositor's dma-buf feedback
  (Mesa renders on the device the compositor scans out from unless `DRI_PRIME` says otherwise).
- `GL_EXT_base_instance`: one `glBindVertexBuffer` per batch, not measurable.
