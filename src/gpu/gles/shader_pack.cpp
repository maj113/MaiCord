#include "maicord/core/heap.hpp"
#include "maicord/core/log_event.hpp"
#include "maicord/media/compression/deflate.hpp"
#include "gpu/gles/internal.hpp"

namespace maicord {
namespace {

using namespace gles;

// One shader of the pack tools/build_gles_shader_pack.py writes: GLSL ES 3.10 text at `offset` of the pack's inflated
// text (kGlesShaderPacked is one solid zlib stream of every shader), and `binding_count` manifest rows from
// `binding_first` of the bindings table.
struct GlesPackedShader {
    u32 offset, raw_bytes, binding_first;
    u16 binding_count;
};
#include "maicord_shader_pack_gles.inc"

#define MAICORD_SHADER_ORDER(name) \
    static_assert(kGlesShaderIndex_##name == static_cast<u32>(ShaderId::name), "GLSL shader pack order")
MAICORD_SHADER_ORDER(ui_vertex); MAICORD_SHADER_ORDER(ui_pixel);
MAICORD_SHADER_ORDER(glyph_vertex); MAICORD_SHADER_ORDER(glyph_pixel); MAICORD_SHADER_ORDER(glyph_plain_pixel);
MAICORD_SHADER_ORDER(media_vertex); MAICORD_SHADER_ORDER(media_pixel);
MAICORD_SHADER_ORDER(glyph_compute);
MAICORD_SHADER_ORDER(colr_compute); MAICORD_SHADER_ORDER(colr_wide_compute);
MAICORD_SHADER_ORDER(colr_layers_compute); MAICORD_SHADER_ORDER(png_compute);
MAICORD_SHADER_ORDER(vp8_reconstruct); MAICORD_SHADER_ORDER(vp8_idct);
MAICORD_SHADER_ORDER(vp8_filter); MAICORD_SHADER_ORDER(vp8_atlas);
MAICORD_SHADER_ORDER(jpeg_idct); MAICORD_SHADER_ORDER(jpeg_atlas);
MAICORD_SHADER_ORDER(video_frame);
MAICORD_SHADER_ORDER(fx_vertex); MAICORD_SHADER_ORDER(fx_builtin); MAICORD_SHADER_ORDER(fx_target_vertex);
MAICORD_SHADER_ORDER(fx_composite_vertex); MAICORD_SHADER_ORDER(fx_composite_pixel);
MAICORD_SHADER_ORDER(fx_composite_weight);
#undef MAICORD_SHADER_ORDER
// The pack ends with the variants that replace a shader on a device that cannot run it (tools/build_gles_shader_pack.py
// GLES_VARIANTS after fx_composite_weight).
static_assert(sizeof(kGlesShaders) / sizeof(kGlesShaders[0]) == static_cast<u32>(ShaderId::count) + 2);
static_assert(sizeof(kGlesShaders) / sizeof(kGlesShaders[0]) <= kGlesPackCapacity);

// colr_layers evaluates a pixel's paint plan in 8 slices, a 512-invocation group; a device that cannot run that many
// invocations in a group gets the 2-slice variant (128, the least OpenGL ES 3.1 guarantees), which paints the same.
// The Android pack's colr_layers is one slice (64 invocations, tools/build_gles_shader_pack.py ANDROID_DEFINES): every
// device runs it.
#if defined(__ANDROID__)
constexpr u32 kColrFullGroupInvocations = 64;
#else
constexpr u32 kColrFullGroupInvocations = 512;
#endif

// Without dual-source blending (GL_EXT_blend_func_extended) the background-effect composite is its colour output alone,
// and the renderer draws fx_composite_weight for the weight.
u32 pack_index(ShaderId id) noexcept {
    const GpuDevice& device = gles::device();
    if (id == ShaderId::colr_layers_compute && device.caps.max_compute_invocations < kColrFullGroupInvocations)
        return kGlesShaderIndex_colr_layers_narrow_compute;
    if (id == ShaderId::fx_composite_pixel && !device.caps.dual_source_blend)
        return kGlesShaderIndex_fx_composite_color;
    return static_cast<u32>(id);
}

// The inflated pack (GpuDevice::pack_text): one heap block of the deflate workspace, the text and room for the
// inflater's fast path past it (an output of the exact size decodes its last 274 bytes, kFastOutputMargin of
// deflate.cpp, through the slow path). The pack is one solid stream, so a shader's text needs every byte before it: the
// first shader made since the last present inflates it whole and the shaders made until that present take their text
// from it. gles::release_pack_text frees it.
constexpr u32 kPackCapacity = kGlesShaderPackBytes + 512u;
static_assert([]() constexpr {
    for (const auto& entry : kGlesShaders)
        if (entry.raw_bytes == 0 || entry.raw_bytes > kGlesShaderMaximumBytes || entry.offset > kGlesShaderPackBytes ||
            entry.raw_bytes > kGlesShaderPackBytes - entry.offset)
            return false;
    return true;
}());

// The GLSL of `entry`. Inflates the pack unless a shader made since the last present did.
GpuStatus pack_source(GpuDevice& device, const GlesPackedShader& entry, const char** text) noexcept {
    if (!device.pack_text) {
        auto* block = static_cast<DeflateWorkspace*>(heap_allocate(sizeof(DeflateWorkspace) + kPackCapacity));
        if (!block) return kGpuOutOfMemory;
        const DeflateInputSpan input{kGlesShaderPacked, sizeof(kGlesShaderPacked)};
        if (!zlib_inflate({&input, 1}, {reinterpret_cast<u8*>(block + 1), kPackCapacity}, kGlesShaderPackBytes, block)
                 .ok()) {
            heap_free(block);
            log_write(LogLevel::error, "gpu", "a packed shader does not inflate");
            return kGpuFail;
        }
        device.pack_text = block;
    }
    *text = reinterpret_cast<const char*>(static_cast<DeflateWorkspace*>(device.pack_text) + 1) + entry.offset;
    return kGpuOk;
}

template <typename T, u32 Capacity, typename Create>
__forceinline GpuStatus create_in_slab(GlesSlab<T, Capacity>& slab, T** shader, Create create) noexcept {
    *shader = nullptr;
    T* result = slab.allocate();
    if (!result) return kGpuOutOfMemory;
    const GpuStatus status = create(result);
    if (!gpu_ok(status)) {
        slab.release(result);
        return status;
    }
    *shader = result;
    return kGpuOk;
}

void log_info(const gl::Api& gl, bool program, u32 object, const char* what) noexcept {
    char text[1024];
    gl::Sizei length = 0;
    if (program) gl.glGetProgramInfoLog(object, sizeof(text) - 1, &length, text);
    else gl.glGetShaderInfoLog(object, sizeof(text) - 1, &length, text);
    text[length < 0 ? 0 : length] = 0;
    LogEvent(what).field("info", text).write(LogLevel::error, "gpu");
}

} // namespace

namespace gles {

// Compiles `text` as a shader of `type` (a GL shader object in *name), with `after_version` (if any) as lines after its
// first, the #version line. The driver copies the text.
GpuStatus compile_text(GpuDevice* device, gl::Enum type, const char* text, u32 length, u32 identity, u32* name,
                       const char* after_version = nullptr) noexcept {
    gl::Api& gl = device->gl;
    *name = gl.glCreateShader(type);
    u32 version_end = 0, inserted = 0;
    if (after_version) {
        while (version_end < length && text[version_end] != '\n') ++version_end;
        if (version_end < length)
            ++version_end; // the newline
        while (after_version[inserted]) ++inserted;
    }
    const char* parts[3] = {text, after_version, text + version_end};
    const gl::Int bytes[3] = {static_cast<gl::Int>(after_version ? version_end : length),
                              static_cast<gl::Int>(inserted), static_cast<gl::Int>(length - version_end)};
    gl.glShaderSource(*name, after_version ? 3 : 1, parts, bytes);
    gl.glCompileShader(*name);
    device->trim_pending = true;
    gl::Int compiled = 0;
    gl.glGetShaderiv(*name, gl::kCompileStatus, &compiled);
    if (compiled) return kGpuOk;
    log_info(gl, false, *name, type == gl::kComputeShader ? "a compute shader did not compile" : "a shader did not compile");
    log_u64(LogLevel::error, "gpu", "shader_id", identity);
    gl.glDeleteShader(*name);
    *name = 0;
    return kGpuFail;
}

// A vertex (stage 0) or pixel (stage 1) shader of the pack.
GpuStatus create_shader(GpuDevice* device, ShaderId id, gl::Enum type, GlesShader* shader) noexcept {
    const u32 index = pack_index(id);
    const GlesPackedShader& entry = kGlesShaders[index];
    const char* text = nullptr;
    GpuStatus status = pack_source(*device, entry, &text);
    if (gpu_ok(status)) status = compile_text(device, type, text, entry.raw_bytes, index, &shader->name);
    if (!gpu_ok(status)) return status;
    shader->rows = kGlesBindings + entry.binding_first;
    shader->row_count = entry.binding_count;
    shader->id = id;
    return kGpuOk;
}

// The lines the GLSL of a package may begin a directive with: what the shader tool writes and nothing else.
bool allowed_directive(const char* line, u32 length) noexcept {
    static constexpr const char* kAllowed[] = {
        "#version 310 es",
        "#extension GL_EXT_control_flow_attributes : require",
        "#extension GL_EXT_blend_func_extended : require",
        "#if defined(GL_EXT_control_flow_attributes)",
        "#define SPIRV_CROSS_FLATTEN [[flatten]]",
        "#define SPIRV_CROSS_BRANCH [[dont_flatten]]",
        "#define SPIRV_CROSS_UNROLL [[unroll]]",
        "#define SPIRV_CROSS_LOOP [[dont_unroll]]",
        "#define SPIRV_CROSS_FLATTEN",
        "#define SPIRV_CROSS_BRANCH",
        "#define SPIRV_CROSS_UNROLL",
        "#define SPIRV_CROSS_LOOP",
        "#else",
        "#endif",
    };
    for (const char* allowed : kAllowed) {
        u32 index = 0;
        while (index < length && allowed[index] && allowed[index] == line[index]) ++index;
        if (index == length && !allowed[index]) return true;
    }
    return false;
}

bool has_word(const char* text, u32 length, const char* word) noexcept {
    u32 size = 0;
    while (word[size]) ++size;
    const auto identifier = [](char c) noexcept {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
    };
    for (u32 at = 0; at + size <= length; ++at) {
        u32 k = 0;
        while (k < size && text[at + k] == word[k]) ++k;
        if (k == size && (at == 0 || !identifier(text[at - 1])) && (at + size == length || !identifier(text[at + size])))
            return true;
    }
    return false;
}

// The lexical check of package GLSL before the driver sees it: ASCII, no line continuations, no directives but the
// shader tool's, and none of the words a draw shader needs for storage access (the package host binds none).
bool glsl_text_acceptable(const char* text, u32 length) noexcept {
    for (u32 at = 0; at < length; ++at) {
        const u8 c = static_cast<u8>(text[at]);
        if (c == '\\' || c == 0 || c >= 0x80 || (c < 0x20 && c != '\n' && c != '\r' && c != '\t'))
            return false;
    }
    u32 start = 0;
    while (start < length) {
        u32 end = start;
        while (end < length && text[end] != '\n') ++end;
        u32 first = start, last = end;
        while (first < last && (text[first] == ' ' || text[first] == '\t')) ++first;
        while (last > first && (text[last - 1] == ' ' || text[last - 1] == '\t' || text[last - 1] == '\r'))
            --last;
        if (first < last && text[first] == '#' && !allowed_directive(text + first, last - first))
            return false;
        start = end + 1;
    }
    static constexpr const char* kForbidden[] = {"buffer",    "imageStore", "imageLoad", "image2D", "atomicAdd",
                                                 "atomicMin", "atomicMax",  "shared",    "coherent"};
    for (const char* word : kForbidden)
        if (has_word(text, length, word)) return false;
    return true;
}

// Mali-G715 r38p1 fetches the wrong texel when a texelFetch coordinate is a value plus a constant the compiler folds
// (Silk Waves' wave_vs: rows 38 + cell + j came back as rows 31 and 32; 8 and 16 did not, nor 38 alone). Adding a zero
// it cannot fold keeps the sum whole: gl_DepthRange.near is a uniform, 0 as the backend never sets a depth range. The
// define names the built-in it replaces; its expansion does not expand again.
constexpr const char* kTexelFetchGuard =
    "#define texelFetch(s, c, l) texelFetch(s, (c) + int(gl_DepthRange.near), l)\n";

// A package shader: the container (glsl_shader.hpp) checked, its manifest copied, its text checked and compiled.
GpuStatus create_blob_shader(GpuDevice* device, ConstSlice<u8> payload, u8 stage, GlesShader* shader) noexcept {
    GlslEntry entry;
    if (!glsl_entry_parse(payload, &entry) || entry.stage != stage) return kGpuInvalidArgument;
    for (u32 row = 0; row < entry.binding_count; ++row) {
        const u8* bytes = entry.bindings + row * 4;
        const bool texture = bytes[0] == static_cast<u8>(GlesBindingKind::texture);
        if (bytes[0] != static_cast<u8>(GlesBindingKind::uniform_buffer) && !texture)
            return kGpuInvalidArgument; // storage and image bindings are for the built-in compute shaders
        if (bytes[1] >= kGlesResourceSlots || bytes[2] >= kGlesUnits ||
            (texture ? bytes[3] != kGlesNoSampler && bytes[3] >= kGlesResourceSlots : bytes[2] >= kGlesUniformBindings * 2))
            return kGpuInvalidArgument;
        shader->owned_rows[row] = {bytes[0], bytes[1], bytes[2], bytes[3]};
    }
    // The text lives in heap scratch after the deflate workspace until the driver has copied it.
    auto* workspace = static_cast<DeflateWorkspace*>(heap_allocate(sizeof(DeflateWorkspace) + entry.raw_bytes));
    if (!workspace) return kGpuOutOfMemory;
    char* text = reinterpret_cast<char*>(workspace + 1);
    const DeflateInputSpan input{entry.packed, entry.packed_bytes};
    GpuStatus status = kGpuFail;
    if (!zlib_inflate({&input, 1}, {reinterpret_cast<u8*>(text), entry.raw_bytes}, entry.raw_bytes, workspace).ok()) {
        log_write(LogLevel::error, "gpu", "a packed shader does not inflate");
    } else if (!glsl_text_acceptable(text, entry.raw_bytes)) {
        log_write(LogLevel::error, "gpu", "a package shader holds text the host does not accept");
        status = kGpuInvalidArgument;
    } else {
        status = compile_text(device, stage == kGlslStageVertex ? gl::kVertexShader : gl::kFragmentShader, text,
                              entry.raw_bytes, 0xFFFFu, &shader->name, kTexelFetchGuard);
    }
    heap_free(workspace);
    if (!gpu_ok(status)) return status;
    shader->rows = shader->owned_rows;
    shader->row_count = entry.binding_count;
    shader->id = ShaderId::count;
    return kGpuOk;
}

GpuStatus create_compute_program(GpuDevice* device, ShaderId id, GlesShader* shader) noexcept {
    // One program per pack entry: the atlases made on the prestart worker and on the main thread run the same compute
    // shaders, and a driver compiles a program again for each (a pipeline state on Direct3D 12, LLVM code on llvmpipe).
    const u32 index = pack_index(id);
    GlesComputeProgram& shared = device->compute_programs[index];
    const GlesPackedShader& entry = kGlesShaders[index];
    if (shared.refs == 0) {
        gl::Api& gl = device->gl;
        const char* text = nullptr;
        u32 object = 0;
        GpuStatus status = pack_source(*device, entry, &text);
        if (gpu_ok(status))
            status = compile_text(device, gl::kComputeShader, text, entry.raw_bytes, static_cast<u32>(id), &object);
        if (!gpu_ok(status)) return status;
        const u32 program = gl.glCreateProgram();
        gl.glAttachShader(program, object);
        gl.glLinkProgram(program);
        gl.glDetachShader(program, object);
        gl.glDeleteShader(object);
        gl::Int linked = 0;
        gl.glGetProgramiv(program, gl::kLinkStatus, &linked);
        if (!linked) {
            log_info(gl, true, program, "a compute program did not link");
            log_u64(LogLevel::error, "gpu", "shader_id", static_cast<u32>(id));
            gl.glDeleteProgram(program);
            return kGpuFail;
        }
        reserve_zero_uniforms(*device, program);
        shared = {program, 1};
    } else {
        ++shared.refs;
    }
    shader->name = shared.name;
    shader->rows = kGlesBindings + entry.binding_first;
    shader->row_count = entry.binding_count;
    shader->id = id;
    return kGpuOk;
}

} // namespace gles

GpuStatus gpu_vertex_shader_create(GpuDevice* device, ShaderId id, ConstSlice<GpuInputElement> elements,
                                   GpuVertexShader** shader, GpuInputLayout** layout, bool* layout_failed) {
    *shader = nullptr;
    if (layout) *layout = nullptr;
    if (layout_failed) *layout_failed = false;
    GpuVertexShader* result = device->vertex_shaders.allocate();
    if (!result) return kGpuOutOfMemory;
    GpuStatus status = create_shader(device, id, gl::kVertexShader, result);
    if (!gpu_ok(status)) {
        device->vertex_shaders.release(result);
        return status;
    }
    GpuInputLayout* created = nullptr;
    if (elements.count != 0) {
        created = device->layouts.allocate();
        gl::Api& gl = device->gl;
        if (!created) {
            status = kGpuOutOfMemory;
        } else {
            // One vertex buffer binding (0), every attribute a per-instance vec4 at its record offset; the
            // attribute location is the element's position, which the shader tool assigns the same way.
            gl.glGenVertexArrays(1, &created->vertex_array);
            gl.glBindVertexArray(created->vertex_array);
            for (u32 index = 0; index < elements.count; ++index) {
                gl.glEnableVertexAttribArray(index);
                gl.glVertexAttribFormat(index, 4, gl::kFloat, gl::kFalse, elements[index].offset);
                gl.glVertexAttribBinding(index, 0);
            }
            gl.glVertexBindingDivisor(0, 1);
            gl.glBindVertexArray(0);
            gles::context().applied_vertex_array = kUnknown;
            status = gles::check_error("input layout creation");
            if (!gpu_ok(status)) {
                gl.glDeleteVertexArrays(1, &created->vertex_array);
                device->layouts.release(created);
                created = nullptr;
            }
        }
        if (!gpu_ok(status)) {
            if (layout_failed) *layout_failed = true;
            GpuVertexShader* failed = result;
            gpu_release(failed);
            return status;
        }
    }
    *shader = result;
    if (layout) *layout = created;
    else gpu_release(created);
    return kGpuOk;
}

GpuStatus gpu_pixel_shader_create(GpuDevice* device, ShaderId id, GpuPixelShader** shader) {
    return create_in_slab(device->pixel_shaders, shader, [&](GlesShader* result) noexcept {
        return create_shader(device, id, gl::kFragmentShader, result);
    });
}

GpuStatus gpu_vertex_shader_create_blob(GpuDevice* device, ConstSlice<u8> payload, GpuVertexShader** shader) {
    return create_in_slab(device->vertex_shaders, shader, [&](GlesShader* result) noexcept {
        return create_blob_shader(device, payload, kGlslStageVertex, result);
    });
}

GpuStatus gpu_pixel_shader_create_blob(GpuDevice* device, ConstSlice<u8> payload, GpuPixelShader** shader) {
    return create_in_slab(device->pixel_shaders, shader, [&](GlesShader* result) noexcept {
        return create_blob_shader(device, payload, kGlslStagePixel, result);
    });
}

GpuStatus gpu_compute_shader_create(GpuDevice* device, ShaderId id, GpuComputeShader** shader) {
    return create_in_slab(device->compute_shaders, shader, [&](GlesShader* result) noexcept {
        return create_compute_program(device, id, result);
    });
}

namespace {

// Deletes the cached programs that link the released shader, so a reused slab slot never matches a stale pair.
void drop_programs(GpuDevice& device, const void* shader) noexcept {
    u32 kept = 0;
    for (u32 index = 0; index < device.program_count; ++index) {
        const GlesProgram& program = device.programs[index];
        if (program.vertex == shader || program.pixel == shader) {
            if (program.name) device.gl.glDeleteProgram(program.name);
            gles::context().applied_program = kUnknown;
        } else {
            device.programs[kept++] = program;
        }
    }
    device.program_count = kept;
}

template <typename Slab>
bool in_slab(const Slab& slab, const void* pointer) noexcept {
    const u8* start = reinterpret_cast<const u8*>(slab.items);
    const u8* at = static_cast<const u8*>(pointer);
    return at >= start && at < start + sizeof(slab.items);
}

} // namespace

void gpu_release(GpuVertexShader*& handle) noexcept {
    GpuVertexShader* shader = handle;
    handle = nullptr;
    if (!shader) return;
    // The pass executor keeps a graph's vertex and pixel shaders in one union and releases each through the vertex
    // overload (on Direct3D 11 one Release does for both): a pixel shader arriving here goes to its own slab.
    if (in_slab(gles::device().pixel_shaders, shader)) {
        GpuPixelShader* pixel = reinterpret_cast<GpuPixelShader*>(shader);
        gpu_release(pixel);
        return;
    }
    GpuDevice& d = gles::device();
    drop_programs(d, shader);
    d.gl.glDeleteShader(shader->name);
    if (gles::context().vertex_shader == shader) gles::context().vertex_shader = nullptr;
    d.vertex_shaders.release(shader);
}

void gpu_release(GpuPixelShader*& handle) noexcept {
    GpuPixelShader* shader = handle;
    handle = nullptr;
    if (!shader) return;
    if (in_slab(gles::device().vertex_shaders, shader)) {
        GpuVertexShader* vertex = reinterpret_cast<GpuVertexShader*>(shader);
        gpu_release(vertex);
        return;
    }
    GpuDevice& d = gles::device();
    drop_programs(d, shader);
    d.gl.glDeleteShader(shader->name);
    if (gles::context().pixel_shader == shader) gles::context().pixel_shader = nullptr;
    d.pixel_shaders.release(shader);
}

void gpu_release(GpuComputeShader*& handle) noexcept {
    GpuComputeShader* shader = handle;
    handle = nullptr;
    if (!shader) return;
    GpuDevice& d = gles::device();
    GlesComputeProgram& shared = d.compute_programs[pack_index(shader->id)];
    if (shared.refs && shared.name == shader->name && --shared.refs == 0) {
        d.gl.glDeleteProgram(shader->name);
        shared = {};
    }
    GpuContext& c = gles::context();
    if (c.compute_shader == shader) c.compute_shader = nullptr;
    c.applied_program = kUnknown;
    d.compute_shaders.release(shader);
}

} // namespace maicord
