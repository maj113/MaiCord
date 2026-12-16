#include "maicord/core/heap.hpp"
#include "maicord/core/log_event.hpp"
#include "gpu/gles/internal.hpp"
#include "gpu/gles/video_planes_internal.hpp"

namespace maicord {
namespace {

using namespace gles;

template <typename T, u32 N>
void forget_pointer(T* (&array)[N], const T* released) noexcept {
    for (u32 index = 0; index < N; ++index)
        if (array[index] == released) array[index] = nullptr;
}

// The slots of the three stages (vertex, pixel, compute) are one run of pointers.
template <typename T, u32 N>
void forget_pointer(T* (&array)[3][N], const T* released) noexcept {
    T** slots = &array[0][0];
    for (u32 index = 0; index < 3 * N; ++index)
        if (slots[index] == released) slots[index] = nullptr;
}

template <typename T, u32 N>
void forget_name(T (&array)[N], T released) noexcept {
    for (u32 index = 0; index < N; ++index)
        if (array[index] == released) array[index] = static_cast<T>(kUnknown);
}

void bind_framebuffer(GpuContext& context, u32 name) noexcept {
    if (context.applied_draw_framebuffer != name) {
        api().glBindFramebuffer(gl::kFramebuffer, name);
        context.applied_draw_framebuffer = name;
    }
}

// Texture unit 0 is the scratch unit of creation and uploads; draws rebind what they use.
void bind_scratch_texture(GpuContext& context, u32 name) noexcept {
    api().glActiveTexture(gl::kTexture0);
    api().glBindTexture(gl::kTexture2d, name);
    context.applied_unit_texture[0] = kUnknown;
}

#if defined(__ANDROID__)
// Adreno's driver (619, V@0762.40) picks a texture's memory layout at its first use: a clear, an upload or a draw
// makes it compressed (UBWC), and a later image store then makes a second, linear copy of the whole texture and keeps
// the first one too. A media page (2048 x 1024) then held 17 MiB instead of 9, a preview page 43.6 MiB instead of
// 21.8 (`dumpsys gpu --gpumem`). On such a driver a storage texture's first use is therefore an image store of one
// texel: the driver makes it linear once, and the clears, copies and samples after it use that storage. The texel is
// undefined until written, as all new storage is. Adreno 7xx keeps one allocation either way (750, V@0762.48), and an
// older 7xx driver (730, Nothing Phone 2) sampled the media pages after this store as a grid of broken blocks: only
// Adreno 6xx does it (GpuDevice::store_first).
void store_first(GpuDevice& device, GpuContext& context, u32 texture) noexcept {
    gl::Api& gl = device.gl;
    if (!device.store_first_program) {
        static constexpr char kSource[] = "#version 310 es\n"
                                          "layout(local_size_x = 1) in;\n"
                                          "layout(rgba8, binding = 0) writeonly uniform highp image2D target;\n"
                                          "void main() { imageStore(target, ivec2(0), vec4(0.0)); }\n";
        const char* text = kSource;
        const u32 shader = gl.glCreateShader(gl::kComputeShader);
        gl.glShaderSource(shader, 1, &text, nullptr);
        gl.glCompileShader(shader);
        const u32 program = gl.glCreateProgram();
        gl.glAttachShader(program, shader);
        gl.glLinkProgram(program);
        gl.glDetachShader(program, shader);
        gl.glDeleteShader(shader);
        device.trim_pending = true;
        gl::Int linked = 0;
        gl.glGetProgramiv(program, gl::kLinkStatus, &linked);
        if (!linked) {
            gl.glDeleteProgram(program);
            return;
        }
        device.store_first_program = program;
    }
    flush_dispatch_barriers();
    gl.glUseProgram(device.store_first_program);
    context.applied_program = device.store_first_program;
    gl.glBindImageTexture(0, texture, 0, gl::kFalse, 0, gl::kReadWrite, gl::kRgba8);
    gl.glDispatchCompute(1, 1, 1);
    context.pending_barriers = gl::kAllBarrierBits;
}
#endif

// Alpha factors name the constant's alpha, not its colour, as D3D11's alpha blend does.
gl::Enum blend_factor(GpuBlendFactor factor, bool alpha) noexcept {
    switch (factor) {
    case GpuBlendFactor::zero: return gl::kZero;
    case GpuBlendFactor::one: return gl::kOne;
    case GpuBlendFactor::src_color: return gl::kSrcColor;
    case GpuBlendFactor::inv_src_color: return gl::kOneMinusSrcColor;
    case GpuBlendFactor::src_alpha: return gl::kSrcAlpha;
    case GpuBlendFactor::inv_src_alpha: return gl::kOneMinusSrcAlpha;
    case GpuBlendFactor::blend_factor: return alpha ? gl::kConstantAlpha : gl::kConstantColor;
    case GpuBlendFactor::src1_color: return gl::kSrc1Color;
    }
    return gl::kOne;
}

} // namespace

GpuStatus gpu_buffer_create(GpuDevice* device, const GpuBufferDesc& desc, const void* initial, GpuBuffer** buffer) {
    *buffer = nullptr;
    if (desc.bytes == 0) return kGpuInvalidArgument;
    if ((desc.bind & gpu_bind_constant) && desc.bytes > device->caps.max_uniform_block_bytes) {
        LogEvent("constant_buffer_over_uniform_block_limit")
            .field("bytes", desc.bytes)
            .field("limit", device->caps.max_uniform_block_bytes)
            .write(LogLevel::error, "gpu");
        return kGpuUnsupported;
    }
    GpuBuffer* result = device->buffers.allocate();
    if (!result) return kGpuOutOfMemory;
    gl::Api& gl = device->gl;
    gl.glGenBuffers(1, &result->name);
    gl.glBindBuffer(gl::kCopyWriteBuffer, result->name);
    gl.glBufferData(gl::kCopyWriteBuffer, desc.bytes, initial,
                    desc.usage == GpuUsage::dynamic ? gl::kDynamicDraw : gl::kStaticDraw);
    const GpuStatus status = check_error("buffer creation");
    if (!gpu_ok(status)) {
        gl.glDeleteBuffers(1, &result->name);
        device->buffers.release(result);
        return status;
    }
    result->bytes = desc.bytes;
    result->usage = desc.usage;
    result->refs = 1;
    device->buffer_bytes += desc.bytes;
    ++device->buffer_count;
    *buffer = result;
    return kGpuOk;
}

GpuStatus gpu_texture_create(GpuDevice* device, const GpuTextureDesc& desc, const GpuInitialData* initial,
                             GpuTexture** texture) {
    *texture = nullptr;
    if (desc.width == 0 || desc.height == 0 || desc.width > device->caps.max_texture_size ||
        desc.height > device->caps.max_texture_size)
        return kGpuInvalidArgument;
    if (desc.format == GpuFormat::bgra8 && (desc.bind & (gpu_bind_rtv | gpu_bind_uav)))
        return kGpuUnsupported; // BGRA is a sampled-only format here: a swizzle cannot apply on write
    FormatInfo info{};
    bool wide = false;
    if (!texture_format(*device, desc.format, desc.bind, &info, &wide) || (wide && initial))
        return kGpuUnsupported; // a wide r8 storage texture would need its texels spread over four channels
    GpuTexture* result = device->textures.allocate();
    if (!result) return kGpuOutOfMemory;
    gl::Api& gl = device->gl;
    GpuContext& context = gles::context();
    gl.glGenTextures(1, &result->name);
    bind_scratch_texture(context, result->name);
    // One immutable level: the effective base and maximum levels are both 0 whatever the parameters say (ES 3.1, 8.17).
    gl.glTexStorage2D(gl::kTexture2d, 1, info.internal, static_cast<gl::Sizei>(desc.width),
                      static_cast<gl::Sizei>(desc.height));
    gl.glTexParameteri(gl::kTexture2d, gl::kTextureMinFilter, gl::kNearest);
    gl.glTexParameteri(gl::kTexture2d, gl::kTextureMagFilter, gl::kNearest);
    gl.glTexParameteri(gl::kTexture2d, gl::kTextureWrapS, gl::kClampToEdge);
    gl.glTexParameteri(gl::kTexture2d, gl::kTextureWrapT, gl::kClampToEdge);
    if (desc.format == GpuFormat::bgra8) {
        gl.glTexParameteri(gl::kTexture2d, gl::kTextureSwizzleR, static_cast<gl::Int>(gl::kBlue));
        gl.glTexParameteri(gl::kTexture2d, gl::kTextureSwizzleB, static_cast<gl::Int>(gl::kRed));
    }
#if defined(__ANDROID__)
    if (device->store_first && (desc.bind & gpu_bind_uav) && info.internal == gl::kRgba8)
        store_first(*device, context, result->name);
#endif
    if (initial) {
        gl.glPixelStorei(gl::kUnpackRowLength, static_cast<gl::Int>(initial->pitch / info.stored_texel_bytes));
        gl.glTexSubImage2D(gl::kTexture2d, 0, 0, 0, static_cast<gl::Sizei>(desc.width),
                           static_cast<gl::Sizei>(desc.height), info.format, info.type, initial->data);
        gl.glPixelStorei(gl::kUnpackRowLength, 0);
    }
    const GpuStatus status = check_error("texture creation");
    if (!gpu_ok(status)) {
        gl.glDeleteTextures(1, &result->name);
        device->textures.release(result);
        return status;
    }
    result->width = desc.width;
    result->height = desc.height;
    result->internal = info.internal;
    result->format = desc.format;
    result->bind = desc.bind;
    result->bytes = desc.width * desc.height * info.stored_texel_bytes;
    result->refs = 1;
    device->texture_bytes += result->bytes;
    ++device->texture_count;
    *texture = result;
    return kGpuOk;
}

#if defined(__ANDROID__)
namespace gles {

GpuTexture* image_texture(GpuDevice& device, void* image, u32 width, u32 height) noexcept {
    GpuTexture* result = device.textures.allocate();
    if (!result) return nullptr;
    gl::Api& gl = device.gl;
    gl.glGenTextures(1, &result->name);
    bind_scratch_texture(gles::context(), result->name);
    image_texture_storage(image);
    gl.glTexParameteri(gl::kTexture2d, gl::kTextureMinFilter, gl::kNearest);
    gl.glTexParameteri(gl::kTexture2d, gl::kTextureMagFilter, gl::kNearest);
    gl.glTexParameteri(gl::kTexture2d, gl::kTextureWrapS, gl::kClampToEdge);
    gl.glTexParameteri(gl::kTexture2d, gl::kTextureWrapT, gl::kClampToEdge);
    if (!gpu_ok(check_error("window buffer texture"))) {
        gl.glDeleteTextures(1, &result->name);
        device.textures.release(result);
        return nullptr;
    }
    result->width = width;
    result->height = height;
    result->internal = gl::kRgba8;
    result->format = GpuFormat::rgba8;
    result->bind = static_cast<u8>(gpu_bind_srv | gpu_bind_rtv);
    result->bytes = width * height * 4;
    result->refs = 1;
    device.texture_bytes += result->bytes;
    ++device.texture_count;
    return result;
}

} // namespace gles
#endif

// The views take a resource just made with the matching bind (and, for buffers, the raw or typed layout the view
// names): every caller makes the view right after the resource, so only the slab can refuse.
GpuStatus gpu_srv_create(GpuDevice* device, GpuTexture* texture, const GpuViewDesc&, GpuSrv** view) {
    *view = nullptr;
    GpuSrv* result = device->srvs.allocate();
    if (!result) return kGpuOutOfMemory;
    result->kind = GpuViewKind::texture;
    result->texture = texture;
    ++texture->refs;
    *view = result;
    return kGpuOk;
}

GpuStatus gpu_srv_create(GpuDevice* device, GpuBuffer* buffer, const GpuViewDesc& desc, GpuSrv** view) {
    *view = nullptr;
    GpuSrv* result = device->srvs.allocate();
    if (!result) return kGpuOutOfMemory;
    result->kind = desc.kind;
    result->buffer = buffer;
    ++buffer->refs;
    *view = result;
    return kGpuOk;
}

GpuStatus gpu_uav_create(GpuDevice* device, GpuTexture* texture, GpuUav** view) {
    *view = nullptr;
    GpuUav* result = device->uavs.allocate();
    if (!result) return kGpuOutOfMemory;
    result->texture = texture;
    ++texture->refs;
    *view = result;
    return kGpuOk;
}

GpuStatus gpu_uav_create(GpuDevice* device, GpuBuffer* buffer, u32, GpuUav** view) {
    *view = nullptr;
    GpuUav* result = device->uavs.allocate();
    if (!result) return kGpuOutOfMemory;
    result->buffer = buffer;
    ++buffer->refs;
    *view = result;
    return kGpuOk;
}

GpuStatus gpu_rtv_create(GpuDevice* device, GpuTexture* texture, GpuRtv** view) {
    *view = nullptr;
    if (!texture_framebuffer(texture)) return kGpuUnsupported;
    GpuRtv* result = device->rtvs.allocate();
    if (!result) return kGpuOutOfMemory;
    result->texture = texture;
    ++texture->refs;
    *view = result;
    return kGpuOk;
}

GpuStatus gpu_sampler_create(GpuDevice* device, const GpuSamplerDesc& desc, GpuSampler** sampler) {
    *sampler = nullptr;
    GpuSampler* result = device->samplers.allocate();
    if (!result) return kGpuOutOfMemory;
    gl::Api& gl = device->gl;
    const bool twin = desc.filter == GpuFilter::linear && !device->caps.float_linear;
    gl.glGenSamplers(1, &result->name);
    if (twin) gl.glGenSamplers(1, &result->nearest_name);
    const gl::Int address = static_cast<gl::Int>(desc.address == GpuAddress::wrap ? gl::kRepeat : gl::kClampToEdge);
    for (u32 pass = 0; pass < (twin ? 2u : 1u); ++pass) {
        // Pass 1 is the point twin of a linear sampler.
        const u32 name = pass ? result->nearest_name : result->name;
        const gl::Int filter =
            static_cast<gl::Int>(!pass && desc.filter == GpuFilter::linear ? gl::kLinear : gl::kNearest);
        gl.glSamplerParameteri(name, gl::kTextureMinFilter, filter);
        gl.glSamplerParameteri(name, gl::kTextureMagFilter, filter);
        gl.glSamplerParameteri(name, gl::kTextureWrapS, address);
        gl.glSamplerParameteri(name, gl::kTextureWrapT, address);
    }
    const GpuStatus status = check_error("sampler creation");
    if (!gpu_ok(status)) {
        gl.glDeleteSamplers(1, &result->name);
        if (result->nearest_name) gl.glDeleteSamplers(1, &result->nearest_name);
        device->samplers.release(result);
        return status;
    }
    *sampler = result;
    return kGpuOk;
}

GpuStatus gpu_blend_create(GpuDevice* device, const GpuBlendDesc& desc, GpuBlend** blend) {
    *blend = nullptr;
    GpuBlend* result = device->blends.allocate();
    if (!result) return kGpuOutOfMemory;
    result->source = blend_factor(desc.source, false);
    result->destination = blend_factor(desc.destination, false);
    result->source_alpha = blend_factor(desc.source_alpha, true);
    result->destination_alpha = blend_factor(desc.destination_alpha, true);
    // Mali-G715 r38p1 can blend with a zero constant colour when only the colour factors name the constant:
    // (K, 1, 0, 1) and (K, K, 0, 1) leave what is behind unchanged, (K, 1, KA, 1) adds. Alpha factors that do not use
    // the constant leave its alpha free: a zero source factor becomes the constant's alpha, zero, and the alpha result
    // is the same.
    if (result->source_alpha == gl::kZero && result->destination_alpha != gl::kConstantAlpha &&
        (result->source == gl::kConstantColor || result->destination == gl::kConstantColor)) {
        result->source_alpha = gl::kConstantAlpha;
        result->zero_constant_alpha = true;
    }
    *blend = result;
    return kGpuOk;
}

// The rasterizer state is fixed (gpu_set_raster): every handle is the one empty object.
GpuStatus gpu_raster_create(GpuDevice*, GpuRaster** raster) {
    static GpuRaster fixed;
    *raster = &fixed;
    return kGpuOk;
}

namespace {

// A buffer or texture is owned by its handle, by every view made of it and by every gpu_retain; the last owner to
// let go destroys it (D3D11's views hold their resource the same way: the executors release a texture right after
// making its views).
void drop_buffer(GpuBuffer* buffer) noexcept {
    if (!buffer || --buffer->refs) return;
    GpuDevice& d = gles::device();
    GpuContext& c = gles::context();
    d.gl.glDeleteBuffers(1, &buffer->name);
    forget_pointer(c.constants, buffer);
    if (c.vertex_buffer == buffer) c.vertex_buffer = nullptr;
    forget_name(c.applied_uniform_buffer, buffer->name);
    forget_name(c.applied_storage_buffer, buffer->name);
    if (c.applied_vertex_buffer == buffer->name) c.applied_vertex_buffer = kUnknown;
    d.buffer_bytes -= buffer->bytes;
    --d.buffer_count;
    d.buffers.release(buffer);
}

void drop_texture(GpuTexture* texture) noexcept {
    if (!texture || gles::video_plane_release(texture)) // a decoded picture's plane counts atomically, in its own pool
        return;
    if (--texture->refs) return;
    GpuDevice& d = gles::device();
    GpuContext& c = gles::context();
    if (texture->framebuffer) {
        d.gl.glDeleteFramebuffers(1, &texture->framebuffer);
        if (c.applied_draw_framebuffer == texture->framebuffer) c.applied_draw_framebuffer = kUnknown;
    }
    d.gl.glDeleteTextures(1, &texture->name);
    forget_name(c.applied_unit_texture, texture->name);
    d.texture_bytes -= texture->bytes;
#if defined(__ANDROID__)
    d.released_texture_bytes += texture->bytes;
#endif
    --d.texture_count;
    d.textures.release(texture);
}

} // namespace

void gpu_release(GpuBuffer*& handle) noexcept {
    GpuBuffer* buffer = handle;
    handle = nullptr;
    drop_buffer(buffer);
}

void gpu_release(GpuTexture*& handle) noexcept {
    GpuTexture* texture = handle;
    handle = nullptr;
    drop_texture(texture);
}

GpuMemoryTotals gpu_memory_totals(const GpuDevice* device) {
    return {device->texture_bytes, device->buffer_bytes, device->texture_count, device->buffer_count};
}

u64 gpu_texture_bytes(const GpuTexture* texture) { return texture ? texture->bytes : 0; }

void gpu_release(GpuSrv*& handle) noexcept {
    GpuSrv* view = handle;
    handle = nullptr;
    if (!view || gles::video_plane_release(view)) return;
    if (view->refs) {
        --view->refs;
        return;
    }
    GpuContext& c = gles::context();
    forget_pointer(c.srvs, view);
    GpuTexture* texture = view->kind == GpuViewKind::texture ? view->texture : nullptr;
    GpuBuffer* buffer = view->kind == GpuViewKind::texture ? nullptr : view->buffer;
    gles::device().srvs.release(view);
    drop_texture(texture);
    drop_buffer(buffer);
}

void gpu_release(GpuUav*& handle) noexcept {
    GpuUav* view = handle;
    handle = nullptr;
    if (!view) return;
    forget_pointer(gles::context().uavs, view);
    GpuTexture* texture = view->texture;
    GpuBuffer* buffer = view->buffer;
    gles::device().uavs.release(view);
    drop_texture(texture);
    drop_buffer(buffer);
}

void gpu_release(GpuRtv*& handle) noexcept {
    GpuRtv* view = handle;
    handle = nullptr;
    if (!view) return;
    GpuContext& c = gles::context();
    if (c.target == view) c.target = nullptr;
    GpuTexture* texture = view->texture;
    gles::device().rtvs.release(view);
    drop_texture(texture);
}

// Paged textures: a texture per page, made at the page's full height when it is first backed and released when it
// is returned, never resized. Creation and commits run per atlas page: compiled for size.
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
namespace {

void release_page(GpuPagedTexture* paged, u32 page) noexcept {
    gpu_release(paged->uavs[page]);
    gpu_release(paged->views[page]);
    gpu_release(paged->textures[page]);
}

} // namespace

GpuStatus gpu_paged_texture_create(GpuDevice* device, const GpuPagedTextureDesc& desc, GpuPagedTexture** texture) {
    *texture = nullptr;
    if (!device || desc.width == 0 || desc.width > device->caps.max_texture_size || desc.page_rows == 0 ||
        desc.page_rows > device->caps.max_texture_size || desc.pages == 0 ||
        desc.pages > kGpuPagedTextureMaximumPages || (desc.bind & gpu_bind_rtv))
        return kGpuInvalidArgument;
    auto* paged = static_cast<GpuPagedTexture*>(heap_allocate(sizeof(GpuPagedTexture), true));
    if (!paged) return kGpuOutOfMemory;
    paged->view.kind = GpuViewKind::texture;
    paged->width = desc.width;
    paged->page_rows = desc.page_rows;
    paged->pages = desc.pages;
    paged->format = desc.format;
    paged->bind = desc.bind;
    *texture = paged;
    return kGpuOk;
}

void gpu_paged_texture_release(GpuPagedTexture** texture) {
    GpuPagedTexture* paged = *texture;
    if (!paged) return;
    GpuContext& c = gles::context();
    forget_pointer(c.srvs, &paged->view);
    for (u32 page = 0; page < paged->pages; ++page) release_page(paged, page);
    heap_free(paged);
    *texture = nullptr;
}

GpuStatus gpu_paged_texture_commit(GpuContext* context, GpuPagedTexture* paged, u32 page, u32 rows) {
    if (!context || !paged || page >= paged->pages || (rows != 0 && rows != paged->page_rows))
        return kGpuInvalidArgument;
    if (!rows) {
        release_page(paged, page);
        return kGpuOk;
    }
    if (paged->textures[page]) return kGpuOk;
    GpuDevice* device = &gles::device();
    GpuStatus status = gpu_texture_create(
        device, {paged->width, paged->page_rows, paged->format, GpuUsage::default_, paged->bind}, nullptr,
        &paged->textures[page]);
    if (gpu_ok(status) && (paged->bind & gpu_bind_srv))
        status = gpu_srv_create(device, paged->textures[page], {GpuViewKind::texture, paged->format}, &paged->views[page]);
    if (gpu_ok(status) && (paged->bind & gpu_bind_uav))
        status = gpu_uav_create(device, paged->textures[page], &paged->uavs[page]);
    if (!gpu_ok(status)) release_page(paged, page);
    return status;
}

u64 gpu_paged_texture_bytes(const GpuPagedTexture* texture) {
    u64 bytes = 0;
    for (u32 page = 0; texture && page < texture->pages; ++page)
        bytes += texture->textures[page] ? u64{texture->width} * texture->page_rows * gpu_texel_bytes(texture->format) : 0;
    return bytes;
}

GpuPage gpu_paged_texture_page(const GpuPagedTexture* texture, u32 row) {
    const u32 page = minimum(row / texture->page_rows, texture->pages - 1u);
    return GpuPage{texture->textures[page], texture->uavs[page], texture->views[page], page * texture->page_rows,
                   texture->page_rows, page};
}

bool gpu_paged_texture_backed(const GpuPagedTexture* texture, u32 row, u32 rows) {
    const u32 page = row / texture->page_rows;
    return page < texture->pages && texture->textures[page] && row + rows <= (page + 1u) * texture->page_rows;
}

GpuSrv* gpu_paged_texture_binding_view(const GpuPagedTexture* texture, u32 binding) {
    return binding < texture->pages ? texture->views[binding] : nullptr;
}

GpuSrv* gpu_paged_texture_view(const GpuPagedTexture* texture) {
    return const_cast<GpuSrv*>(&texture->view);
}
#pragma clang attribute pop

void gpu_release(GpuSampler*& handle) noexcept {
    GpuSampler* sampler = handle;
    handle = nullptr;
    if (!sampler) return;
    GpuDevice& d = gles::device();
    GpuContext& c = gles::context();
    d.gl.glDeleteSamplers(1, &sampler->name);
    if (sampler->nearest_name) {
        d.gl.glDeleteSamplers(1, &sampler->nearest_name);
        forget_name(c.applied_unit_sampler, sampler->nearest_name);
    }
    forget_pointer(c.samplers, sampler);
    forget_name(c.applied_unit_sampler, sampler->name);
    d.samplers.release(sampler);
}

void gpu_release(GpuBlend*& handle) noexcept {
    GpuBlend* blend = handle;
    handle = nullptr;
    if (!blend) return;
    GpuContext& c = gles::context();
    if (c.blend == blend) c.blend = nullptr;
    if (c.applied_blend == blend) c.applied_blend_valid = false;
    gles::device().blends.release(blend);
}

void gpu_release(GpuRaster*& handle) noexcept { handle = nullptr; }

void gpu_release(GpuInputLayout*& handle) noexcept {
    GpuInputLayout* layout = handle;
    handle = nullptr;
    if (!layout) return;
    GpuDevice& d = gles::device();
    GpuContext& c = gles::context();
    d.gl.glDeleteVertexArrays(1, &layout->vertex_array);
    if (c.layout == layout) c.layout = nullptr;
    if (c.applied_vertex_array == layout->vertex_array) c.applied_vertex_array = kUnknown;
    d.layouts.release(layout);
}

void gpu_clear_rtv(GpuContext* context, GpuRtv* target, const float rgba[4]) {
    gl::Api& gl = api();
    flush_barriers();
    const u32 framebuffer = texture_framebuffer(target->texture);
    if (!framebuffer) return;
    bind_framebuffer(*context, framebuffer);
    // ClearRenderTargetView ignores the scissor.
    gl.glDisable(gl::kScissorTest);
    gl.glClearBufferfv(gl::kColor, 0, rgba);
    gl.glEnable(gl::kScissorTest);
}

// Clears a rectangle of the texture through its framebuffer, ignoring the scissor.
void gpu_clear_uav_rect(GpuContext* context, GpuUav* target, const float rgba[4], const GpuRect& rectangle) {
    gl::Api& gl = api();
    flush_barriers();
    const u32 framebuffer = texture_framebuffer(target->texture);
    if (!framebuffer || rectangle.right <= rectangle.left || rectangle.bottom <= rectangle.top) return;
    bind_framebuffer(*context, framebuffer);
    gl.glScissor(rectangle.left, rectangle.top, rectangle.right - rectangle.left, rectangle.bottom - rectangle.top);
    gl.glClearBufferfv(gl::kColor, 0, rgba);
    context->applied_scissor_valid = false;
#if defined(__ANDROID__)
    // Adreno (750, V@0762.48) defers a clear until its render pass ends, and a dispatch does not end it: the clear then
    // landed after the compute writes that followed it and wiped every decoded picture. A flush ends the pass first.
    gl.glFlush();
#endif
}

void gpu_update_buffer(GpuContext*, GpuBuffer* buffer, const void* data, u32 bytes) {
    gl::Api& gl = api();
    gl.glBindBuffer(gl::kCopyWriteBuffer, buffer->name);
    gl.glBufferSubData(gl::kCopyWriteBuffer, 0, bytes, data);
}

void* gpu_map(GpuContext*, GpuBuffer* buffer, GpuMap mode, GpuStatus* status) {
    if (buffer->usage != GpuUsage::dynamic || buffer->mapped) {
        if (status) *status = kGpuInvalidArgument;
        return nullptr;
    }
    gl::Api& gl = api();
    gl.glBindBuffer(gl::kCopyWriteBuffer, buffer->name);
    const gl::Bitfield access = gl::kMapWriteBit | (mode == GpuMap::discard ? gl::kMapInvalidateBufferBit
                                                                            : gl::kMapUnsynchronizedBit);
#if defined(__ANDROID__)
    // Adreno's driver (750, V@0762.48) gives a discarded buffer new storage, yet a shader storage or uniform buffer
    // binding made before it keeps the old storage until glBindBufferBase names the buffer again. A dispatch read the
    // previous glyph batch; a run of single-glyph paint dispatches read the previous job's constants, so its program
    // offset pointed at storage the wrapped upload dropped, and the GPU looped until the system killed the app.
    // A vertex buffer binding is worse: the driver skips a glBindVertexBuffer that repeats the bound name, offset and
    // stride, and a draw through it read the previous contents after any map (with or without invalidation,
    // orphaned or not); only a real change of the binding or a CPU wait fixed it. So the bound vertex buffer is
    // unbound here and the next draw binds it as new. The sequences are valid (ES 3.2 6.1.1 binds the object; 6.3.1
    // and 7.11.2 synchronize writes through the API). Mesa needs none of this, so only Android pays. Another vertex
    // array's binding is emitted again when that array is bound.
    GpuContext& c = gles::context();
    if (mode == GpuMap::discard) {
        forget_name(c.applied_storage_buffer, buffer->name);
        forget_name(c.applied_uniform_buffer, buffer->name);
    }
    if (c.applied_vertex_buffer == buffer->name) {
        gl.glBindVertexBuffer(0, 0, 0, static_cast<gl::Sizei>(c.applied_vertex_buffer_stride));
        c.applied_vertex_buffer = 0;
    }
#endif
    void* mapped = gl.glMapBufferRange(gl::kCopyWriteBuffer, 0, buffer->bytes, access);
    const GpuStatus result = check_error("buffer map");
    if (status) *status = mapped ? kGpuOk : (gpu_ok(result) ? kGpuFail : result);
    buffer->mapped = mapped != nullptr;
    return mapped;
}

void gpu_unmap(GpuContext*, GpuBuffer* buffer) {
    if (!buffer->mapped) return;
    gl::Api& gl = api();
    gl.glBindBuffer(gl::kCopyWriteBuffer, buffer->name);
    gl.glUnmapBuffer(gl::kCopyWriteBuffer);
    buffer->mapped = false;
}

void gpu_copy_region(GpuContext*, GpuTexture* destination, u32 x, u32 y, GpuTexture* source, const GpuBox& box) {
    const u32 width = box.right - box.left, height = box.bottom - box.top;
    if (width == 0 || height == 0) return;
    flush_barriers();
    api().glCopyImageSubData(source->name, gl::kTexture2d, 0, static_cast<gl::Int>(box.left),
                             static_cast<gl::Int>(box.top), 0, destination->name, gl::kTexture2d, 0,
                             static_cast<gl::Int>(x), static_cast<gl::Int>(y), 0, static_cast<gl::Sizei>(width),
                             static_cast<gl::Sizei>(height), 1);
    check_error("texture copy");
}

GpuStatus gpu_texture_write(GpuContext*, GpuTexture* destination, u32 x, u32 y, u32 width, u32 height,
                            const GpuInitialData& data) {
    FormatInfo info{};
    bool wide = false;
    if (!texture_format(gles::device(), destination->format, destination->bind, &info, &wide) || wide)
        return kGpuUnsupported;
    flush_barriers();
    gl::Api& gl = api();
    bind_scratch_texture(gles::context(), destination->name);
    gl.glPixelStorei(gl::kUnpackRowLength, static_cast<gl::Int>(data.pitch / info.stored_texel_bytes));
    gl.glTexSubImage2D(gl::kTexture2d, 0, static_cast<gl::Int>(x), static_cast<gl::Int>(y),
                       static_cast<gl::Sizei>(width), static_cast<gl::Sizei>(height), info.format, info.type, data.data);
    gl.glPixelStorei(gl::kUnpackRowLength, 0);
    return check_error("texture write");
}

#if defined(__ANDROID__)
void gpu_blit_region(GpuContext* context, GpuTexture* destination, u32 x, u32 y, GpuTexture* source,
                     const GpuBox& box) {
    if (box.right <= box.left || box.bottom <= box.top) return;
    flush_barriers();
    const u32 read = texture_framebuffer(source), draw = texture_framebuffer(destination);
    if (!read || !draw) return;
    gl::Api& gl = api();
    gl.glBindFramebuffer(gl::kReadFramebuffer, read);
    gl.glBindFramebuffer(gl::kDrawFramebuffer, draw);
    // A blit is scissored, a copy is not.
    gl.glDisable(gl::kScissorTest);
    gl.glBlitFramebuffer(static_cast<gl::Int>(box.left), static_cast<gl::Int>(box.top), static_cast<gl::Int>(box.right),
                         static_cast<gl::Int>(box.bottom), static_cast<gl::Int>(x), static_cast<gl::Int>(y),
                         static_cast<gl::Int>(x + box.right - box.left), static_cast<gl::Int>(y + box.bottom - box.top),
                         gl::kColorBufferBit, gl::kNearest);
    gl.glEnable(gl::kScissorTest);
    // The read binding moved too: the next use binds both again.
    context->applied_draw_framebuffer = kUnknown;
    check_error("texture blit");
}
#endif

GpuStatus gpu_readback_map(GpuDevice* device, GpuContext* context, GpuTexture* source, GpuFormat, const GpuBox& box,
                           GpuReadback* readback) {
    const u32 width = box.right - box.left, height = box.bottom - box.top;
    if (width == 0 || height == 0 || box.right > source->width || box.bottom > source->height)
        return kGpuInvalidArgument;
    FormatInfo info{};
    bool wide = false;
    if (!texture_format(*device, source->format, source->bind, &info, &wide)) return kGpuUnsupported;
    flush_barriers();
    const u32 framebuffer = texture_framebuffer(source);
    if (!framebuffer) return kGpuUnsupported;
    bind_framebuffer(*context, framebuffer);
    const usize texels = usize{width} * height;
    u8* rows = static_cast<u8*>(heap_allocate(texels * info.stored_texel_bytes));
    if (!rows) return kGpuOutOfMemory;
    gl::Api& gl = device->gl;
    gl.glReadBuffer(gl::kColorAttachment0);
    gl.glReadPixels(static_cast<gl::Int>(box.left), static_cast<gl::Int>(box.top), static_cast<gl::Sizei>(width),
                    static_cast<gl::Sizei>(height), info.format, info.type, rows);
    const GpuStatus status = check_reset("texture readback");
    if (!gpu_ok(status)) {
        heap_free(rows);
        return status;
    }
    // An r8 storage texture is stored as RGBA8: each texel keeps its red channel, in place.
    for (usize texel = 0; wide && texel < texels; ++texel) rows[texel] = rows[texel * 4];
    readback->data = rows;
    readback->pitch = width * gpu_texel_bytes(source->format);
    readback->format = source->format;
    readback->backend = rows;
    return kGpuOk;
}

void gpu_readback_unmap(GpuContext*, GpuReadback* readback) {
    heap_free(readback->backend);
    readback->backend = nullptr;
    readback->data = nullptr;
}

void gpu_flush(GpuContext*) {
    api().glFlush();
#if defined(__ANDROID__)
    video_planes_publish_reads(-1);
#endif
    poll_fences();
}

void gpu_clear_state(GpuContext* context) {
    gl::Api& gl = api();
    clear_bytes(context->constants, static_cast<u32>(sizeof(context->constants)));
    clear_bytes(context->srvs, static_cast<u32>(sizeof(context->srvs)));
    clear_bytes(context->samplers, static_cast<u32>(sizeof(context->samplers)));
    clear_bytes(context->uavs, static_cast<u32>(sizeof(context->uavs)));
    context->vertex_shader = nullptr;
    context->pixel_shader = nullptr;
    context->compute_shader = nullptr;
    context->layout = nullptr;
    context->vertex_buffer = nullptr;
    context->target = nullptr;
    context->blend = nullptr;
    gl.glBindFramebuffer(gl::kFramebuffer, 0);
    gl.glUseProgram(0);
    gl.glBindVertexArray(0);
    context->applied_draw_framebuffer = 0;
    context->applied_program = 0;
    context->applied_vertex_array = 0;
    context->applied_vertex_buffer = kUnknown;
    context->applied_viewport_valid = false;
    context->applied_scissor_valid = false;
    context->applied_blend_valid = false;
    for (u32 unit = 0; unit < kGlesUnits; ++unit) {
        context->applied_unit_texture[unit] = kUnknown;
        context->applied_unit_sampler[unit] = kUnknown;
    }
    for (u32 index = 0; index < kGlesUniformBindings * 2; ++index)
        context->applied_uniform_buffer[index] = kUnknown;
    for (u32 index = 0; index < kGlesStorageBindings * 2; ++index)
        context->applied_storage_buffer[index] = kUnknown;
    gl.glFlush();
}

} // namespace maicord
