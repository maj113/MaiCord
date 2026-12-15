#include "maicord/render/effects/colr_paint.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/gpu/api.hpp"

#include "maicord/render/text/glyph_atlas.hpp"

namespace maicord {
namespace {
// Only an already accumulated destination followed by one shaped source may
// use the stack-free kernel. Nested groups, masks and other composite modes
// keep the general interpreter and its evaluation order. colr_program_build
// links every node and mask inside the program.
bool layered_program(const ColrPaintProgram& p) noexcept {
    u32 at=p.first, depth=0, clipped=0;
    for(u32 i=0;i<p.nodes;++i) {
        const auto& n=*reinterpret_cast<const ColrPaintOp*>(p.storage.base+at);
        if(n.kind>=8&&n.kind<=11) {
            if(clipped||depth==2)return false;
            ++depth;
        } else if(n.kind==6) {
            if(clipped||depth!=2||n.mode!=3||n.count!=1)return false;
            depth=1;
        } else if(n.kind==5) {
            if(depth!=1)return false;
            clipped=1;
        } else return false;
        at=n.next;
    }
    return depth==1;
}
// The plan lists, for every 8x8 tile of the job's rectangle, the nodes that can paint there: a shaped source where its
// mask's rectangle meets the tile, a root clip everywhere. Two passes over the nodes build it, each a few instructions
// for every node a tile lists. Without a target: counts each tile's nodes and returns the plan's size in bytes (0: no
// plan, past 1,024 tiles or 65,536 listed nodes). With the mapped program as target: writes the plan after it from
// those counts, the tiles' lists in node order (as the kernel composes them). Bounds and mask rectangles come from
// glyph_raster_bounds (within 65,600 pixels of the origin).
u32 g_plan_tiles[1024];
__attribute__((minsize))
u32 layer_plan(const ColrPaintProgram& p,const GlyphRasterBounds& b,u16 padding,u8* target) noexcept {
    const i32 columns=(b.width+2*padding+7)/8,rows=(b.height+2*padding+7)/8;
    const u32 tiles=static_cast<u32>(columns*rows);
    u32* indices=nullptr;
    if(target) {
        auto* table=reinterpret_cast<u32*>(target+p.storage.offset);
        indices=table+tiles*2;
        u32 first=0;
        for(u32 tile=0;tile<tiles;++tile) {
            const u32 count=g_plan_tiles[tile];
            table[tile*2]=static_cast<u32>(p.storage.offset)+(tiles*2+first)*4;
            table[tile*2+1]=count;
            g_plan_tiles[tile]=first;
            first+=count;
        }
    } else {
        if(tiles>1024)return 0;
        clear_bytes(g_plan_tiles,tiles*sizeof(u32));
    }
    u32 at=p.first,references=0;
    for(u32 i=0;i<p.nodes;++i) {
        const auto& n=*reinterpret_cast<const ColrPaintOp*>(p.storage.base+at);
        i32 x0=0,x1=columns,y0=0,y1=n.kind==6?0:rows;
        if(n.kind>=8) {
            const auto& mask=*reinterpret_cast<const ColrMask*>(p.storage.base+n.reserved);
            const i32 x=mask.left-b.left+padding,y=mask.top-b.top+padding;
            x0=maximum(x>>3,0);x1=minimum((x+static_cast<i32>(mask.width)+7)>>3,columns);
            y0=maximum(y>>3,0);y1=minimum((y+static_cast<i32>(mask.height)+7)>>3,rows);
        }
        for(i32 y=y0;y<y1;++y)for(i32 x=x0;x<x1;++x) {
            u32& position=g_plan_tiles[y*columns+x];
            if(indices)indices[position]=at;
            ++position;++references;
        }
        // Bound preprocessing and upload growth, including large public media paints.
        if(references>65536)return 0;
        at=n.next;
    }
    return tiles*8+references*4;
}
// The program check above runs per glyph and stays optimized for speed; the plan, binding, resource creation, the
// queue and its dispatch are compiled for size (the job-extent loop stays scalar).
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
void unbind_colr(GpuContext* context) noexcept {
    GpuUav* uav=nullptr;
    GpuSrv* views[2]{};
    GpuBuffer* buffer=nullptr;
    gpu_set_uavs(context,0,1,&uav);
    gpu_set_srvs(context,GpuStage::compute,0,2,views);
    gpu_set_constants(context,GpuStage::compute,0,1,&buffer);
    gpu_set_shader(context,static_cast<GpuComputeShader*>(nullptr));
}
GpuComputeShader* ensure_colr(ColrPaintGpu* g,GpuContext* context,u32 bytes,bool general,bool layers) noexcept {
    auto** shader = layers ? &g->layers_shader : general ? &g->wide_shader : &g->shader;
    const bool resize = !g->constants || bytes > g->capacity || !*shader;
    GpuDevice* device = nullptr;
    if (resize) device = gpu_context_device(context);
    bool ok = !resize || device;
    if (ok && !g->constants) {
        g->append_upload = gpu_caps(device).map_no_overwrite_on_srv;
        ok = SUCCEEDED(gpu_buffer_create(
            device, {sizeof(ColrPaintJob) * kColrPaintBatchJobs, GpuUsage::dynamic, gpu_bind_constant, false}, nullptr,
            &g->constants));
        if (!ok) colr_paint_gpu_release(g);
    }
    if (ok && bytes > g->capacity) {
        // Retain upload slack without doubling a large paint's entire buffer.
        // Programs are bounded by the eight-MiB compilation arena.
        const u32 quantum = 256 * 1024;
        const u32 capacity = (bytes + quantum - 1) & ~(quantum - 1);
        GpuBuffer* buffer = nullptr;
        GpuSrv* view = nullptr;
        ok = SUCCEEDED(gpu_buffer_create(device, {capacity, GpuUsage::dynamic, gpu_bind_srv, true}, nullptr, &buffer)) &&
             SUCCEEDED(gpu_srv_create(device, buffer, {GpuViewKind::buffer_raw, GpuFormat::r32_uint, capacity / 4}, &view));
        if (ok) {
            gpu_release(g->program_view);
            gpu_release(g->program);
            g->program = buffer;
            g->program_view = view;
            g->capacity = capacity;
            g->upload_cursor = 0;
        } else {
            gpu_release(view);
            gpu_release(buffer);
        }
    }
    if (ok && !*shader)
        ok = SUCCEEDED(gpu_compute_shader_create(device, layers ? ShaderId::colr_layers_compute :
            general ? ShaderId::colr_wide_compute : ShaderId::colr_compute, shader));
    return ok ? *shader : nullptr;
}
// One dispatch for `count` jobs: group z selects the job, and groups past a
// smaller job's extent return at once.
bool dispatch_jobs(ColrPaintGpu* g, GpuContext* context, GpuComputeShader* shader,
                   const ColrPaintJob* jobs, u32 count, GpuUav* output) noexcept {
    void* mapped = gpu_map(context, g->constants, GpuMap::discard, nullptr);
    if (!mapped) return false;
    CopyMemory(mapped, jobs, count * sizeof(ColrPaintJob));
    gpu_unmap(context, g->constants);
    u32 columns = 0, rows = 0;
    for (u32 i = 0; i < count; ++i) {
        columns = maximum(columns, (jobs[i].width + 7) / 8);
        rows = maximum(rows, (jobs[i].height + 7) / 8);
    }
    gpu_set_constants(context, GpuStage::compute, 0, 1, &g->constants);
    gpu_set_srvs(context, GpuStage::compute, 0, 1, &g->program_view);
    gpu_set_shader(context, shader);
    gpu_set_uavs(context, 0, 1, &output);
    gpu_dispatch(context, columns, rows, count);
    return true;
}
} // namespace
bool ColrPaintBatch::flush() noexcept {
    if (!pending) return true;
    const u32 count = pending;
    pending = 0;
    bound = true;
    return dispatch_jobs(gpu, context, shader, jobs, count, output);
}
void ColrPaintBatch::reset() noexcept {
    flush();
    if(bound)unbind_colr(context);
    gpu=nullptr;shader=nullptr;pending=0;bound=false;
}
#pragma clang attribute pop
static bool rasterize_colr(ColrPaintGpu* g, GpuContext* context, const ColrPaintProgram& p,
                          const GlyphRasterBounds& bounds, const GlyphAtlasAllocation& a, float scale,
                          u16 extent, u16 target_height, u16 padding, ColrPaintBatch* batch, GpuUav* target) noexcept {
    if (!context || !p.storage.base || !p.nodes || p.stack != 1 || p.peak_stack > 64 ||
        p.first >= p.storage.offset || !a.ok() || a.width != bounds.width || a.height != bounds.height ||
        a.x < padding || a.y < padding || a.x + a.width + padding > extent ||
        a.y + a.height + padding > target_height || !(scale > 0.f) || scale > 1024.f ||
        (batch && batch->context != context))
        return false;
    const bool layers = layered_program(p);
    const u32 plan_capacity=layers?layer_plan(p,bounds,padding,nullptr):0;
    const u32 bytes = static_cast<u32>(p.storage.offset)+plan_capacity;
    const bool general = !layers && p.peak_stack > 8;
    // Without a target the job writes the page of the atlas holding it, in that page's rows.
    const GpuPage page = target ? GpuPage{nullptr, target, nullptr, 0} : gpu_paged_texture_page(g->surface, a.y);
    ColrPaintJob job{static_cast<u32>(a.x - padding), static_cast<u32>(a.y - padding) - page.first_row,
                     static_cast<u32>(a.width + 2 * padding), static_cast<u32>(a.height + 2 * padding),
                     static_cast<float>(bounds.left), static_cast<float>(bounds.top), scale, p.first, padding, p.nodes, 0,
                     plan_capacity ? static_cast<u32>(p.storage.offset) : 0};
    // Queued jobs read the upload buffer and kernel as they stand: a buffer
    // rename or growth, another kernel or owner, a full queue, or a job that
    // paints over a queued job's pixels dispatches them first (jobs in one
    // dispatch run in no order).
    if (batch && batch->pending) {
        const auto* kernel = layers ? &g->layers_shader : general ? &g->wide_shader : &g->shader;
        bool flush = batch->gpu != g || batch->shader != *kernel || batch->pending == kColrPaintBatchJobs ||
                     batch->output != page.uav || !g->append_upload || bytes > g->capacity - g->upload_cursor;
        for (u32 i = 0; !flush && i < batch->pending; ++i) {
            const auto& queued = batch->jobs[i];
            flush = job.x < queued.x + queued.width && queued.x < job.x + job.width && job.y < queued.y + queued.height &&
                    queued.y < job.y + job.height;
        }
        if (flush && !batch->flush()) return false;
    }
    auto* shader=ensure_colr(g,context,bytes,general,layers);
    if(!shader)return false;
    // The job with its gutter lies in backed rows of the atlas.
    GpuUav* const output = page.uav;
    if (!output || (!target && !gpu_paged_texture_backed(g->surface, a.y - padding, a.height + 2u * padding)))
        return false;
    // Append disjoint ranges until full. DISCARD renames the entire resource,
    // so doing it for every tiny glyph after a large one wastes driver memory.
    if (!g->append_upload || bytes > g->capacity - g->upload_cursor) g->upload_cursor = 0;
    const u32 program_base = g->upload_cursor;
    void* mapped = gpu_map(context, g->program, program_base ? GpuMap::no_overwrite : GpuMap::discard, nullptr);
    if (!mapped) return false;
    auto* upload=static_cast<u8*>(mapped)+program_base;
    CopyMemory(upload,p.storage.base,p.storage.offset);
    if(plan_capacity)
        layer_plan(p,bounds,padding,upload);
    gpu_unmap(context, g->program);
    g->upload_cursor = (program_base + bytes + 15) & ~15u;
    job.program_base = program_base;
    if (batch) {
        batch->jobs[batch->pending++] = job;
        batch->gpu = g;
        batch->shader = shader;
        batch->output = output;
        return true;
    }
    const bool dispatched = dispatch_jobs(g, context, shader, &job, 1, output);
    unbind_colr(context);
    return dispatched;
}
bool colr_paint_rasterize(ColrPaintGpu* g, GpuContext* context, const ColrPaintProgram& p,
    const GlyphRasterBounds& bounds, const GlyphAtlasAllocation& allocation, float scale, ColrPaintBatch* batch) noexcept {
    // Without an attached surface the zero size refuses every allocation.
    return rasterize_colr(g,context,p,bounds,allocation,scale,g->width,g->height,g->padding,batch,nullptr);
}
#if !defined(_WIN32)
bool colr_paint_upload_pixels(ColrPaintGpu* g, GpuContext* context, const GlyphAtlasAllocation& a, const u32* pixels,
                              Arena* scratch, ColrPaintBatch* batch) noexcept {
    const u32 padding = g->padding;
    if (!context || !pixels || !scratch->base || !a.ok() || a.x < padding || a.y < padding ||
        a.x + a.width + padding > g->width || a.y + a.height + padding > g->height ||
        (batch && batch->context != context))
        return false;
    // Queued paint jobs write this texture too.
    if (batch && batch->pending && !batch->flush()) return false;
    const u32 width = a.width + 2u * padding;
    const u32 height = a.height + 2u * padding;
    // A glTexSubImage2D straight into the page cost 900 us a 110 x 110 tile on Adreno 619 (the driver copies the page
    // that draws still sample); into this texture and a copy, 65-79 us, and a texture made per tile 111-120 us.
    if (width > g->staging_width || height > g->staging_height) {
        const u32 staging_width = maximum<u32>(width, g->staging_width);
        const u32 staging_height = maximum<u32>(height, g->staging_height);
        gpu_release(g->staging);
        g->staging_width = g->staging_height = 0;
        if (FAILED(gpu_texture_create(gpu_context_device(context),
                                      {staging_width, staging_height, GpuFormat::rgba8, GpuUsage::default_,
                                       gpu_bind_srv},
                                      nullptr, &g->staging)))
            return false;
        g->staging_width = static_cast<u16>(staging_width);
        g->staging_height = static_cast<u16>(staging_height);
    }
    const ArenaMark mark = arena_mark(scratch);
    u32* padded = arena_allocate_zero<u32>(scratch, width * height);
    if (!padded) return false;
    for (u32 y = 0; y < a.height; ++y)
        copy_bytes(padded + (y + padding) * width + padding, pixels + y * a.width, a.width * 4u);
    const bool written = gpu_ok(gpu_texture_write(context, g->staging, 0, 0, width, height, {padded, width * 4u}));
    const GpuPage page = gpu_paged_texture_page(g->surface, a.y);
    if (written && page.texture)
        gpu_copy_region(context, page.texture, a.x - padding, a.y - padding - page.first_row, g->staging,
                        {0, 0, width, height});
    arena_rewind(scratch, mark);
    return written;
}
#endif
// Target bakes and release run once per image: compiled for size.
#pragma clang attribute push(__attribute__((minsize)), apply_to = function)
bool colr_paint_rasterize_target(ColrPaintGpu* g, GpuContext* context, const ColrPaintProgram& p,
    const GlyphAtlasAllocation& allocation, float scale, u16 target_width, u16 target_height, u16 padding,
    GpuUav* target) noexcept {
    const u16 extent = allocation.width;
    const GlyphRasterBounds bounds{0, 0, extent, extent, extent, extent};
    return rasterize_colr(g,context,p,bounds,allocation,scale,target_width,target_height,padding,nullptr,target);
}
bool colr_paint_attach_surface(ColrPaintGpu* g, GpuDevice* device, const GlyphAtlasAllocator& atlas) noexcept {
    if (!device) return false;
    if (!g->surface) {
        if (FAILED(gpu_paged_texture_create(
                device, {atlas.width, atlas.page_rows, atlas.page_count, GpuFormat::rgba8, gpu_bind_srv | gpu_bind_uav},
                &g->surface)))
            return false;
        g->view = gpu_paged_texture_view(g->surface);
        g->width = atlas.width;
        g->height = atlas.height;
        g->padding = atlas.padding;
    }
    return true;
}
void colr_paint_gpu_release(ColrPaintGpu* g) noexcept {
    gpu_release(g->wide_shader);
    gpu_release(g->layers_shader);
    gpu_release(g->shader);
    gpu_release(g->constants);
    gpu_release(g->program_view);
    gpu_release(g->program);
    g->view = nullptr; // The surface's own view.
    gpu_paged_texture_release(&g->surface);
#if !defined(_WIN32)
    gpu_release(g->staging);
#endif
    reset_value(g);
}
#pragma clang attribute pop
} // namespace maicord
