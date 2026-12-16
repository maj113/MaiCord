#pragma once

// The OpenGL ES 3.1 GPU backend: one EGL context made current on the calling thread, a table of GL entry points
// loaded at run time, fixed slabs of handle bodies and a state tracker that applies the D3D11-style state of
// maicord/gpu/api.hpp when something is drawn. No allocation per resource, no virtual calls. The single device and
// context are process globals (static storage: images run no constructors, so every global here is zero-initialized
// data and is set up by gpu_device_create).

#include "maicord/core/memory.hpp"
#include "maicord/os/wait.hpp"
#include "maicord/gpu/api.hpp"
#include "maicord/gpu/glsl_shader.hpp"
#include "maicord/sys/linux/egl.hpp"
#include "maicord/sys/linux/gles.hpp"

namespace maicord {

// One row of a shader's binding manifest: how an HLSL resource slot maps to a GL binding point
// (tools/build_gles_shader_pack.py writes them; the layout is the pack format, see shader_pack.cpp).
enum class GlesBindingKind : u8 {
    uniform_buffer, // b#   -> glBindBufferBase(UNIFORM_BUFFER, binding)
    texture,        // t#+s# -> texture unit `binding` with the sampler of slot `sampler` (0xff: none)
    storage_srv,    // t# raw or structured buffer -> SHADER_STORAGE binding
    storage_uav,    // u# raw buffer -> SHADER_STORAGE binding
    image,          // u# texture -> image unit `binding`
};
inline constexpr u8 kGlesNoSampler = 0xff;

struct GlesBinding {
    u8 kind;
    u8 slot;
    u8 binding;
    u8 sampler;
};
static_assert(sizeof(GlesBinding) == 4);

struct GpuBuffer {
    u32 refs; // owners: the handle, every view, every retain (a texture's the same)
    u32 name;
    u32 bytes;
    GpuUsage usage;
    bool mapped;
};

struct GpuTexture {
    u32 refs; // owners: the handle, every view, every retain
    u32 name;
    u32 framebuffer; // created on first use as a render or read target
    u32 width, height;
    gl::Enum internal; // the GL storage format
    GpuFormat format;  // the logical format callers see
    u8 bind;
    u32 bytes; // its storage, counted in GpuDevice::texture_bytes while it lives
};

struct GpuSrv {
    u32 refs; // gpu_retain: owners beyond the first
    GpuViewKind kind;
    GpuTexture* texture;
    GpuBuffer* buffer;
};
struct GpuUav {
    GpuTexture* texture;
    GpuBuffer* buffer;
};
struct GpuRtv {
    GpuTexture* texture;
};
// One texture per backed page, with its views. `view` (never counted, no texture) only stands for the surface: draws
// bind a page's own view.
struct GpuPagedTexture {
    GpuSrv view;
    GpuTexture* textures[kGpuPagedTextureMaximumPages];
    GpuSrv* views[kGpuPagedTextureMaximumPages];
    GpuUav* uavs[kGpuPagedTextureMaximumPages];
    u32 width;
    u32 page_rows;
    u32 pages;
    GpuFormat format;
    u8 bind;
};
struct GpuSampler {
    u32 name;
    u32 nearest_name; // a linear sampler's point twin: float32 textures are not filtered without float_linear
};
// The GL factors of a GpuBlendDesc, made at creation. `zero_constant_alpha`: the blend colour's alpha is set to 0.
struct GpuBlend {
    gl::Enum source, destination, source_alpha, destination_alpha;
    bool zero_constant_alpha;
};
struct GpuRaster {
    u8 reserved;
};

struct GlesShader {
    u32 name;                   // GL shader object (graphics) or program (compute)
    const GlesBinding* rows;    // inside the pack, which outlives every shader, or owned_rows
    u32 row_count;
    ShaderId id;
    GlesBinding owned_rows[kGlslBindingMaximum]; // a package shader's manifest
};
struct GpuVertexShader : GlesShader {};
struct GpuPixelShader : GlesShader {};
struct GpuComputeShader : GlesShader {};

struct GpuInputLayout {
    u32 vertex_array;
};

// Fills a slab's free list so that allocate() hands out items 0, 1, 2... in order; returns the item count (device.cpp).
u32 fill_free_list(u16* list, u32 capacity) noexcept;

template <typename T, u32 Capacity>
struct GlesSlab {
    T items[Capacity];
    u16 free_list[Capacity];
    u32 free_count;

    // The device is cleared before its slabs are set up, and allocate() clears each item it hands out.
    void reset() noexcept { free_count = fill_free_list(free_list, Capacity); }
    T* allocate() noexcept {
        if (free_count == 0) return nullptr;
        T* item = &items[free_list[--free_count]];
        clear_bytes(item, static_cast<u32>(sizeof(T)));
        return item;
    }
    void release(T* item) noexcept { free_list[free_count++] = static_cast<u16>(item - items); }
};

inline constexpr u32 kGlesConstantSlots = 8; // HLSL b0..b7 of a stage
inline constexpr u32 kGlesResourceSlots = 16; // t0..t15, s0..s15
inline constexpr u32 kGlesUavSlots = 8;
inline constexpr u32 kGlesUnits = 64;
inline constexpr u32 kGlesUniformBindings = 16; // vertex 0..7, pixel 8..15
inline constexpr u32 kGlesStorageBindings = 8;
inline constexpr u32 kGlesImageBindings = 8;
inline constexpr u32 kGlesProgramCacheSize = 64;
inline constexpr u32 kGlesPackCapacity = 32; // entries of the shader pack (shader_pack.cpp asserts it)

struct GlesProgram {
    const GpuVertexShader* vertex;
    const GpuPixelShader* pixel;
    u32 name;
};

// A compute shader's program, shared by every GpuComputeShader made of it (refs of them): GL programs are not state.
struct GlesComputeProgram {
    u32 name;
    u32 refs;
};

// A timer's two timestamp queries (GL_EXT_disjoint_timer_query).
struct GpuQuery {
    u32 begin, end;
    bool issued; // end was queued and not yet read
};

// A fence: the sync objects of its signals in order, and the events armed for values not yet reached. Completion is
// noticed where the render thread calls into the backend (gles::poll_fences): GL sync objects belong to the context.
inline constexpr u32 kGlesFenceSignals = 16, kGlesFenceWaits = 16;
struct GpuFence {
    gl::Sync syncs[kGlesFenceSignals];
    u64 values[kGlesFenceSignals];
    u32 signal_count;
    u64 completed;
    u64 wait_values[kGlesFenceWaits];
    Waitable wait_events[kGlesFenceWaits];
    u32 wait_count;
    bool in_use;
};

struct GpuContext {
    // Requested state (what the caller set, in D3D11's slot vocabulary).
    GpuVertexShader* vertex_shader;
    GpuPixelShader* pixel_shader;
    GpuComputeShader* compute_shader;
    GpuInputLayout* layout;
    GpuBuffer* vertex_buffer;
    u32 vertex_stride, vertex_offset;
    GpuBuffer* constants[3][kGlesConstantSlots];
    GpuSrv* srvs[3][kGlesResourceSlots];
    GpuSampler* samplers[3][kGlesResourceSlots];
    GpuUav* uavs[kGlesUavSlots];
    GpuRtv* target;
    GpuBlend* blend;
    float blend_factor[4];
    float viewport[4];
    GpuRect scissor;

    // What the driver has, so unchanged state costs nothing.
    u32 applied_program;
    u32 applied_vertex_array;
    u32 applied_draw_framebuffer;
    u32 applied_vertex_buffer, applied_vertex_buffer_stride;
    i64 applied_vertex_buffer_offset;
    float applied_viewport[4];
    GpuRect applied_scissor;
    bool applied_viewport_valid, applied_scissor_valid;
    const GpuBlend* applied_blend;
    bool applied_blend_valid;
    float applied_blend_factor[4];
    u32 applied_unit_texture[kGlesUnits];
    u32 applied_unit_sampler[kGlesUnits];
    u32 applied_uniform_buffer[kGlesUniformBindings * 2];
    u32 applied_storage_buffer[kGlesStorageBindings * 2];
    // Before any operation: the barrier that makes the stores of the dispatches before it visible.
    u32 pending_barriers;
    // Before a dispatch only: the barrier that holds its stores until the draws, clears, copies and blits before it
    // are done with the memory (ES 3.1 7.11.2: shader stores are not ordered after earlier operations by themselves).
    u32 dispatch_barriers;
    bool logged_incomplete_draw;
};

struct GpuDevice {
    egl::Api egl;
    gl::Api gl;
    void* egl_library;
    egl::Display display;
    egl::Context context;
    egl::Config config;   // the config of the context; window surfaces use the same one
    bool present_opaque;  // the window config has alpha and the surfaces ask the compositor to ignore it
    bool reset_notification; // the context loses itself on a GPU reset (EGL_EXT_create_context_robustness)
    void* native_display; // the window system connection (wl_display*) this display was made from, or null
    GpuCaps caps;
    char description[160];
    u32 empty_vertex_array;
    // Bound where a shader's uniform block or shader-resource buffer has no buffer (D3D11 reads zeros from an empty
    // slot; GL leaves the block undefined, and Mali's driver loses its queue on the draw or skips the dispatch): zeros
    // as large as the largest uniform block of a program made so far (reserve_zero_uniforms).
    u32 zero_uniform_buffer;
    u32 zero_uniform_bytes;
#if defined(__ANDROID__)
    // The program of a storage texture's first use, an image store of one texel (resources.cpp, store_first): made
    // with the first such texture.
    u32 store_first_program;
    // An Adreno 6xx driver: storage textures start with that store (device.cpp, probe_caps).
    bool store_first;
    // Texture bytes released since gpu_surface_trim last let the driver return its kept memory (surface.cpp).
    u64 released_texture_bytes;
#endif
    bool lost;
    bool created;

    GlesSlab<GpuBuffer, 256> buffers;
    GlesSlab<GpuTexture, 128> textures;
    GlesSlab<GpuSrv, 256> srvs;
    GlesSlab<GpuUav, 64> uavs;
    GlesSlab<GpuRtv, 128> rtvs;
    GlesSlab<GpuSampler, 32> samplers;
    GlesSlab<GpuBlend, 32> blends;
    GlesSlab<GpuVertexShader, 32> vertex_shaders;
    GlesSlab<GpuPixelShader, 32> pixel_shaders;
    GlesSlab<GpuComputeShader, 24> compute_shaders;
    GlesSlab<GpuInputLayout, 8> layouts;
    GlesSlab<GpuQuery, 16> queries;
    GlesSlab<GpuFence, 8> fences;
    GlesProgram programs[kGlesProgramCacheSize];
    u32 program_count;
    GlesComputeProgram compute_programs[kGlesPackCapacity]; // by shader pack entry
    // A shader or program was built since the last present: the driver's compiler (llvmpipe's LLVM, Mesa's NIR) left
    // freed memory in the C library's heap, which the present hands back (heap_trim).
    bool trim_pending;
    // The inflated shader pack (shader_pack.cpp fills it): the shaders made since the last present take their text from
    // it, and the present or the device's destruction frees it (release_pack_text). It lives here, not in the shaders
    // library, so the backend frees it without linking that library.
    void* pack_text;
    // What the live textures and buffers made through this device hold (gpu_memory_totals).
    u64 texture_bytes, buffer_bytes;
    u32 texture_count, buffer_count;
};

// What one present changed: the whole frame, or the bounding box of its dirty rectangles.
struct GlesDamage {
    bool full;
    GpuRect box;
};
// Buffer ages up to history + 1 blit only the damage they missed; on Android the window buffers' damage reaches back
// to the frame on screen, which the compositor confirms a few frames late.
inline constexpr u32 kGlesDamageHistory = 6;

#if defined(__ANDROID__)
// A window buffer of the surface's own presentation (surface.cpp): a hardware buffer, its EGLImage, and the texture and
// render target over it.
struct GlesWindowBuffer {
    void* buffer; // AHardwareBuffer*
    void* image;
    GpuTexture* texture;
    GpuRtv* target;
    u64 drawn;           // the frame last drawn into it (GlesSurface::frames), 0 never
    volatile LONG held;  // 1 from its present until the compositor hands it back
    volatile LONG fence; // the sync file descriptor + 1 the hand-back came with, 0 none
    LONG serial;         // the buffer's own number (nonzero), what a hand-back names
};
inline constexpr u32 kGlesWindowBuffers = 4; // two alternate; more while none came back in time, until unused
#endif

// The window surface (behind the caller's GpuSurface::impl): an EGL surface on the window's wl_egl_window and the
// offscreen frame the renderer draws into. On Android, where the device can, the window buffers instead: the renderer
// draws into the buffer that a surface control under the activity's window then shows, with no EGL window surface and
// no frame.
struct GlesSurface {
    void* window;       // wl_egl_window* (ANativeWindow* on Android)
    egl::Surface surface;
    GpuTexture* frame;
    GpuRtv* own_target; // the frame's render target, what a present blits (the window buffer drawn into)
    GpuRtv* target;     // what gpu_surface_target answers: own_target unless gpu_surface_set_target moved it
    u32 width, height;
    i32 offset_x, offset_y;
    GlesDamage history[kGlesDamageHistory]; // newest first
    u32 history_count;
    Waitable clock;      // the frame permit
    bool clock_set;      // set since the permit was last taken: false means taking it would find nothing (UI thread)
    i32 swap_interval;   // applied, -1 unknown
    bool needs_full;     // the next present blits the whole frame
    bool resized;        // the window surface must be revalidated at its new size before the next blit
    bool created;
#if defined(__ANDROID__)
    bool direct;  // the window buffers present (else the EGL window surface and the frame)
    bool repaint; // the next frame draws everything (gpu_surface_begin_frame)
    void* control;     // ASurfaceControl* under the window; null without a window
    GlesWindowBuffer buffers[kGlesWindowBuffers];
    u32 back;  // the buffer the frame draws into; kGlesWindowBuffers until one is chosen
    u32 shown; // the buffer last applied to the surface control; kGlesWindowBuffers none
    u64 frames; // frames drawn, presented or dropped
    LONG shown_frame; // `frames` (low 32 bits) of the buffer last applied
    // One transaction at a time is between its apply and SurfaceFlinger's latch: a frame presented meanwhile waits as
    // `pending` (an ASurfaceTransaction*, holding the buffer `pending_buffer` of frame `pending_frame`), which the
    // latch's commit callback applies; a newer frame replaces it. `committing` (since `committing_ms`) is the one in
    // flight. Under the buffer lock.
    void* pending;
    u32 pending_buffer;
    LONG pending_frame;
    bool committing;
    u64 committing_ms;
    // The latest presented frame the display shows: a later present handed its buffer back with a release fence (none:
    // the compositor dropped it unshown). Set on a compositor thread.
    volatile LONG on_screen;
    u64 trim_frames;   // `frames` when gpu_surface_trim last saw it change
    u64 trim_since_ms; // ...and the time it saw that
    u64 busy_frames;   // `frames` when the window of frames that gpu_surface_trim checks began
    u64 busy_since_ms; // ...and the time it began
    bool trimmed;      // a trim released a buffer since one was last made
    GpuTexture* idle_texture; // 1 x 1: what frames without a window draw into
    GpuRtv* idle_target;
    Waitable released; // set when the compositor hands a buffer back
    bool pool_trimmed; // the context cycle of this spell without frames is done (gpu_surface_trim)
#endif
};

namespace gles {

// An applied-state value no GL name has: the tracker no longer knows what the driver holds, so the next use sets it.
inline constexpr u32 kUnknown = 0xFFFFFFFFu;

GpuDevice& device() noexcept;
GpuContext& context() noexcept;
inline gl::Api& api() noexcept { return device().gl; }

// The OpenGL ES entry points and EGL: opens libEGL.so.1 and libGLESv2.so.2 and resolves the tables.
GpuStatus load_libraries(GpuDevice* device) noexcept;
void unload_libraries(GpuDevice* device) noexcept;
#if defined(__ANDROID__)
// A texture over an EGLImage (a window buffer, surface.cpp), RGBA8 and a render target, counted with the device's
// textures while it lives; null on failure.
GpuTexture* image_texture(GpuDevice& device, void* image, u32 width, u32 height) noexcept;
#endif

// True when the driver lists the extension (GL_ or EGL_ prefixed, as the driver spells it).
bool has_extension(const gl::Api& api, const char* name) noexcept;
bool string_has_word(const char* list, const char* word) noexcept;

// Logs an unexpected GL error from `where` and returns the status for it; kGpuOk when there was none.
GpuStatus check_error(const char* where) noexcept;
// check_error after asking whether the GPU reset the context (the device is then lost): at each present, and after a
// readback, which a reset can leave unwritten with no GL error (Mali; Chromium's GPU driver bug list, entry 503).
GpuStatus check_reset(const char* where) noexcept;

void reserve_zero_uniforms(GpuDevice& device, u32 program) noexcept;

// Before a draw, clear, copy, blit, upload, readback or present: issues pending_barriers, and arms dispatch_barriers.
void flush_barriers() noexcept;
// Before a dispatch: issues pending_barriers and dispatch_barriers.
void flush_dispatch_barriers() noexcept;

struct FormatInfo {
    gl::Enum internal;
    gl::Enum format;
    gl::Enum type;
    u32 stored_texel_bytes; // bytes per texel in storage and in uploads to it
};
bool texture_format(const GpuDevice& device, GpuFormat format, u8 bind, FormatInfo* info, bool* wide) noexcept;

// The framebuffer object of a texture, created on first use; 0 when it cannot be complete.
u32 texture_framebuffer(GpuTexture* texture) noexcept;

// Shader pack (shader_pack.cpp).
GpuStatus create_shader(GpuDevice* device, ShaderId id, gl::Enum stage, GlesShader* shader) noexcept;
GpuStatus create_compute_program(GpuDevice* device, ShaderId id, GlesShader* shader) noexcept;
// Frees GpuDevice::pack_text (device.cpp, so the backend library needs nothing of the shaders library).
void release_pack_text(GpuDevice& device) noexcept;
u32 graphics_program(GpuContext* context) noexcept;
// Waits for the prestart worker, if one still runs, and makes the context current on the calling thread.
void claim_context() noexcept;
// Looks for the fences whose signals the GPU has passed and wakes the events armed for them.
void poll_fences() noexcept;

} // namespace gles
} // namespace maicord
