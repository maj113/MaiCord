#include "maicord/render/effects/colr_program.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/render/text/glyph_raster.hpp"
#include "colr_segment_bounds.hpp"
// Not machine-outlined (see lottie_program.cpp): a colour glyph and a sticker frame compile here.
#pragma clang attribute push([[clang::no_outline]], apply_to = function)
namespace maicord {
namespace {
constexpr u32 none=~0u;
constexpr ColrMatrix identity{1,0,0,1,0,0};
struct Point { float x,y; };
struct Segment { Point a,b; };
static_assert(sizeof(Segment)==16 && alignof(Segment)==4);
struct MaskRow {
    u32 offset, count;
};
struct Builder {
    ColrPaintProgram* p;
    const ColrPaintSource* source;
    float scale;
    u32 mask_buckets[256]{};
    bool composed{}; // The paint just built composed itself onto the paint below it (see children).
};
static_assert(offsetof(ColrPaintElement, paint.linearGradient.x0) ==
                  offsetof(ColrPaintElement, paint.linearGradient.extendMode) + 2 * sizeof(u32) &&
              offsetof(ColrPaintElement, paint.radialGradient.x0) ==
                  offsetof(ColrPaintElement, paint.linearGradient.x0) &&
              offsetof(ColrPaintElement, paint.sweepGradient.centerX) ==
                  offsetof(ColrPaintElement, paint.linearGradient.x0) &&
              offsetof(ColrPaintElement, paint.radialGradient.extendMode) ==
                  offsetof(ColrPaintElement, paint.linearGradient.extendMode) &&
              offsetof(ColrPaintElement, paint.sweepGradient.extendMode) ==
                  offsetof(ColrPaintElement, paint.linearGradient.extendMode) &&
              offsetof(ColrPaintElement, paint.radialGradient.gradientStopCount) ==
                  offsetof(ColrPaintElement, paint.linearGradient.gradientStopCount) &&
              offsetof(ColrPaintElement, paint.sweepGradient.gradientStopCount) ==
                  offsetof(ColrPaintElement, paint.linearGradient.gradientStopCount));
Point transform(const ColrMatrix& m, Point p) noexcept {
    return {p.x * m.m11 + p.y * m.m21 + m.dx, p.x * m.m12 + p.y * m.m22 + m.dy};
}
ColrMatrix multiply(const ColrMatrix& a, const ColrMatrix& b) noexcept {
    const auto offset = transform(b, {a.dx, a.dy});
    return {a.m11 * b.m11 + a.m12 * b.m21,
            a.m11 * b.m12 + a.m12 * b.m22,
            a.m21 * b.m11 + a.m22 * b.m21,
            a.m21 * b.m12 + a.m22 * b.m22,
            offset.x,
            offset.y};
}
void inverse(const ColrMatrix& m, float* output) noexcept {
    const float det = m.m11 * m.m22 - m.m12 * m.m21;
    output[0] = m.m22 / det;
    output[1] = -m.m12 / det;
    output[2] = -m.m21 / det;
    output[3] = m.m11 / det;
    output[4] = -(m.dx * output[0] + m.dy * output[2]);
    output[5] = -(m.dx * output[1] + m.dy * output[3]);
}
ColrPaintOp* emit(Builder& b, u32 kind, const ColrMatrix* m = nullptr,
                  usize bytes = sizeof(ColrPaintOp)) noexcept {
    if (b.p->nodes >= 8192)
        return nullptr;
    auto* n = static_cast<ColrPaintOp*>(arena_allocate_zero(
        &b.p->storage, bytes, alignof(ColrPaintNode)));
    if (!n)
        return nullptr;
    const u32 offset = static_cast<u32>(reinterpret_cast<u8*>(n) - b.p->storage.base);
    if (b.p->last != none)
        reinterpret_cast<ColrPaintOp*>(b.p->storage.base + b.p->last)->next = offset;
    else
        b.p->first = offset;
    b.p->last = offset;
    ++b.p->nodes;
    n->next = none;
    n->kind = kind;
    // tree rejects singular transforms before visiting their paints.
    if (m)
        inverse(*m, static_cast<ColrPaintNode*>(n)->inverse);
    if (kind <= 3 || kind == 7)
        ++b.p->stack;
    if (kind == 6) {
        if (b.p->stack < 2)
            return nullptr;
        --b.p->stack;
    }
    b.p->peak_stack = maximum(b.p->peak_stack, b.p->stack);
    return b.p->stack <= 64 ? n : nullptr;
}
void bounds_point(GlyphOutline& r, Point p) noexcept {
    if (!r.has_bounds) {
        r.minimum_x = r.maximum_x = p.x;
        r.minimum_y = r.maximum_y = p.y;
        r.has_bounds = true;
    } else {
        r.minimum_x = minimum(r.minimum_x, p.x);
        r.minimum_y = minimum(r.minimum_y, p.y);
        r.maximum_x = maximum(r.maximum_x, p.x);
        r.maximum_y = maximum(r.maximum_y, p.y);
    }
}
} // namespace
// The mask being written: its segments go straight to the program arena, past the last record.
struct ColrOutlineWriter {
    Arena& storage;
    u8* next;
    u8* last;
    float scale;
    const ColrMatrix& m;
    ColrMask* job;
    Point current, start;
    const u8* figure;
    u32 commands;
    bool filled;
    ~ColrOutlineWriter() noexcept {
        storage.offset=static_cast<usize>(next-storage.base);
        storage.peak=maximum(storage.peak,storage.offset);
    }
};
namespace {
bool line(ColrOutlineWriter& writer, Point a, Point c) noexcept {
    auto& storage=writer.storage;Segment* segment;
    // All program records and segment sizes preserve four-byte alignment.
    // During this scope no callback or other record allocator can intervene.
    if(writer.next<=writer.last) {
        segment=reinterpret_cast<Segment*>(writer.next);
        writer.next+=sizeof(Segment);
    } else {
        storage.offset=static_cast<usize>(writer.next-storage.base);
        segment=arena_allocate<Segment>(&storage);
        if(!segment)return false;
        writer.next=storage.base+storage.offset;
        writer.last=storage.base+storage.committed-sizeof(Segment);
    }
    *segment={a,c};return true;
}
Point midpoint(Point a, Point b) noexcept {
    return {(a.x + b.x) * .5f, (a.y + b.y) * .5f};
}
float absf(float x) noexcept {
    return x < 0 ? -x : x;
}
// Flatten in device space, so scale/shear/DPI cannot magnify curve error. Each split goes on with its first half
// and keeps the second half on a stack (one entry for each depth below 12): the segments come out in curve order,
// with no call for each split.
bool curve(ColrOutlineWriter& b, Point a, Point c1, Point c2, Point z) noexcept {
    struct Half {
        Point a, c1, c2, z;
        u32 depth;
    } later[12];
    u32 count = 0, depth = 0;
    for (;;) {
        const float dx = z.x - a.x, dy = z.y - a.y;
        const float error =
            absf((c1.x - z.x) * dy - (c1.y - z.y) * dx) + absf((c2.x - z.x) * dy - (c2.y - z.y) * dx);
        const float extent =
            maximum(maximum(absf(c1.x - a.x), absf(c1.y - a.y)),
                    maximum(maximum(absf(c2.x - a.x), absf(c2.y - a.y)), maximum(absf(dx), absf(dy))));
        if (depth == 12 || extent * b.scale <= .125f ||
            (error * error * b.scale * b.scale <= .015625f * (dx * dx + dy * dy) &&
             (dx * dx + dy * dy > 1e-16f))) {
            if (!line(b, a, z))
                return false;
            if (!count)
                return true;
            const Half& half = later[--count];
            a = half.a;
            c1 = half.c1;
            c2 = half.c2;
            z = half.z;
            depth = half.depth;
            continue;
        }
        const auto ab = midpoint(a, c1), bc = midpoint(c1, c2), cd = midpoint(c2, z);
        const auto abc = midpoint(ab, bc), bcd = midpoint(bc, cd), center = midpoint(abc, bcd);
        later[count++] = {center, bcd, cd, z, ++depth};
        c1 = ab;
        c2 = abc;
        z = center;
    }
}
bool emit_mask(Builder& b, u32 job) noexcept {
    if (b.p->last != none) {
        auto* paint = reinterpret_cast<ColrPaintOp*>(b.p->storage.base + b.p->last);
        if (paint->kind <= 3) {
            // A leaf paint clipped by a shape is one operation. Most pixels
            // miss that shape and need no gradient evaluation at all.
            paint->kind += 8;
            paint->reserved = job;
            return true;
        }
    }
    auto* node = emit(b, 4);
    if (!node)
        return false;
    node->data = job;
    return true;
}
// Keeps the mask build out of the recursive tree() frames: mask() calls it on a cache miss.
__declspec(noinline) bool build_mask(Builder& b, u32 glyph, const ColrMatrix& m) noexcept {
    if (glyph > 65535)
        return false;
    auto* job = arena_allocate_zero<ColrMask>(&b.p->storage);
    if (!job)
        return false;
    const u32 at = static_cast<u32>(reinterpret_cast<u8*>(job) - b.p->storage.base);
    if (!emit_mask(b, at))
        return false;
    ++b.p->mask_count;
    job->cache_next = b.mask_buckets[glyph & 255];
    b.mask_buckets[glyph & 255] = at;
    job->glyph = glyph;
    job->transform = m;
    job->fill = 1;
    job->segments = static_cast<u32>(b.p->storage.offset);
    {
        ColrOutlineWriter writer{b.p->storage,b.p->storage.base+b.p->storage.offset,
            b.p->storage.base+b.p->storage.committed-sizeof(Segment),b.scale,m,job,{},{},nullptr,0,false};
        if (!b.source->outline(b.source->context, static_cast<u16>(glyph), &writer))
            return false;
    }
    job->segment_count = static_cast<u32>((b.p->storage.offset - job->segments) / sizeof(Segment));
    const auto* segments = reinterpret_cast<const Segment*>(b.p->storage.base + job->segments);
    if (!job->segment_count)
        return true;
    colr_detail::segment_bounds(segments, job->segment_count, job->bounds);
    const float x0 = job->bounds[0], y0 = job->bounds[1], x1 = job->bounds[2], y1 = job->bounds[3];
    bounds_point(b.p->bounds, {x0, y0});
    bounds_point(b.p->bounds, {x1, y1});
    GlyphRasterBounds rect{};
    if (!glyph_raster_bounds(x0, y0, x1, y1, b.scale, &rect))
        return false;
    job->left = rect.left;
    job->top = rect.top;
    job->width = rect.width;
    job->height = rect.height;
    const u64 pixels = static_cast<u64>(b.p->mask_pixels) + static_cast<u64>(job->width) * job->height;
    if (pixels > 0x3fffffffu)
        return false;
    b.p->mask_pixels = static_cast<u32>(pixels);
    auto* rows = arena_allocate_zero<MaskRow>(&b.p->storage, job->height);
    if (!rows)
        return false;
    job->rows = static_cast<u32>(reinterpret_cast<u8*>(rows) - b.p->storage.base);
    // Bin edges by scanline, including an AA gutter. Edges further away cannot
    // affect either winding or the saturated half-pixel distance coverage.
    for (u32 i = 0; i < job->segment_count; ++i) {
        const auto& e = segments[i];
        const i32 first = maximum(0, static_cast<i32>(minimum(e.a.y, e.b.y) * b.scale - job->top - 1.5f));
        const i32 last = minimum(static_cast<i32>(job->height) - 1,
                                 static_cast<i32>(maximum(e.a.y, e.b.y) * b.scale - job->top + 1.5f));
        if (first <= last) {
            // Until offsets are assigned, the two zeroed row words hold
            // interval starts and ends. Count each edge with two updates.
            ++rows[first].count;
            if (static_cast<u32>(last) + 1 < job->height)
                ++rows[last + 1].offset;
        }
    }
    u32 references = 0, count = 0;
    for (u32 y = 0; y < job->height; ++y) {
        const bool shared = y && !rows[y].count && !rows[y].offset;
        count += rows[y].count;
        count -= rows[y].offset;
        if (shared) rows[y] = {rows[y-1].offset, none};
        else {
            rows[y] = {references * 4, 0};
            if (count > b.p->storage.reserved / sizeof(u32) - references)
                return false;
            references += count;
        }
    }
    auto* indices = arena_allocate<u32>(&b.p->storage, references ? references : 1);
    if (!indices)
        return false;
    u8* const base = b.p->storage.base;
    const u32 first_index = static_cast<u32>(reinterpret_cast<u8*>(indices) - base);
    // The row stores below may alias the job and the program as far as the compiler knows: these stay in registers.
    const i32 top = job->top, height = static_cast<i32>(job->height);
    const u32 segment_count = job->segment_count;
    const float scale = b.scale;
    for (i32 y = 0; y < height; ++y) rows[y].offset += first_index;
    for (u32 i = 0; i < segment_count; ++i) {
        const auto& e = segments[i];
        const i32 first = maximum(0, static_cast<i32>(minimum(e.a.y, e.b.y) * scale - top - 1.5f));
        const i32 last = minimum(height - 1, static_cast<i32>(maximum(e.a.y, e.b.y) * scale - top + 1.5f));
        for (i32 y = first; y <= last; ++y) {
            MaskRow& row = rows[y];
            if (row.count != none)
                reinterpret_cast<u32*>(base + row.offset)[row.count++] = i;
        }
    }
    for (u32 y = 1; y < job->height; ++y)
        if (rows[y].count == none) rows[y].count = rows[y-1].count;
    return true;
}

bool mask(Builder& b, u32 glyph, const ColrMatrix& m) noexcept {
    // Common COLRv1 artwork fills the same shape many times; one mask per bake
    // avoids repeated outline decoding.
    for (u32 at = b.mask_buckets[glyph & 255]; at;) {
        const auto* job = reinterpret_cast<const ColrMask*>(b.p->storage.base + at);
        const auto& a = job->transform;
        if (job->glyph == glyph && a.m11 == m.m11 && a.m12 == m.m12 && a.m21 == m.m21 && a.m22 == m.m22 &&
            a.dx == m.dx && a.dy == m.dy) {
            return emit_mask(b, at);
        }
        at = job->cache_next;
    }
    return build_mask(b, glyph, m);
}

bool clip(Builder& b, const ColrRect& r, const ColrMatrix& m) noexcept {
    if (r.right <= r.left || r.bottom <= r.top)
        return true;
    auto* n = static_cast<ColrPaintNode*>(emit(b, 5, &m, sizeof(ColrPaintNode)));
    if (!n)
        return false;
    n->values[0] = r.left;
    n->values[1] = r.top;
    n->values[2] = r.right;
    n->values[3] = r.bottom;
    return true;
}
// `under`: the paint below is on the stack, and source-over is associative: a layer group reached through it composes
// each of its layers onto that paint in turn (Builder::composed tells the caller), so nested groups stay one chain of
// leaf and composite pairs (the form the stack-free kernel takes) instead of a group value composed afterwards.
bool tree(Builder& b, const ColrPaintElement& e, const ColrMatrix& m, u32 depth, bool under = false) noexcept;
bool children(Builder& b, u32 count, const ColrMatrix& m, u32 depth, bool layers, bool under = false) noexcept {
    ColrPaintElement child{};
    if (!count)
        return emit(b, 7) != nullptr;
    if (!b.source->first_child(b.source->context,&child))
        return false;
    for (u32 i = 0; i < count; ++i) {
        // A group's first layer starts its chain unless the group itself continues one; a transform hands on its own.
        const bool below = under || (layers && i);
        b.composed = false;
        if (!tree(b, child, m, depth + 1, below))
            return false;
        if (layers) {
            if (below && !b.composed) {
                auto* n = emit(b, 6);
                if (!n)
                    return false;
                n->mode = 3;
                n->count = 1;
            }
            b.composed = under;
        }
        if (i + 1 < count && !b.source->next_sibling(b.source->context,&child))
            return false;
    }
    return b.source->parent(b.source->context);
}
bool tree(Builder& b, const ColrPaintElement& e, const ColrMatrix& m, u32 depth, bool under) noexcept {
    if (depth > 64)
        return false;
    const auto& p = e.paint;
    switch (e.kind) {
    case ColrPaintKind::none:
        return emit(b, 7) != nullptr;
    case ColrPaintKind::layers:
        return children(b, p.layers.childCount, m, depth, true, under);
    case ColrPaintKind::transform: {
        const auto transformed = multiply(p.transform, m);
        // Traversal only needs the singularity decision, not six inverse values.
        const float det = transformed.m11 * transformed.m22 - transformed.m12 * transformed.m21;
        if (!(det > 1e-12f || det < -1e-12f))
            return emit(b, 7) != nullptr;
        return children(b, 1, transformed, depth, false, under);
    }
    case ColrPaintKind::glyph:
        return children(b, 1, m, depth, false) && mask(b, p.glyph.glyphIndex, m);
    case ColrPaintKind::color_glyph:
        return children(b, 1, m, depth, false) && clip(b, p.colorGlyph.clipBox, m);
    case ColrPaintKind::composite: {
        if (!children(b, 2, m, depth, false))
            return false;
        auto* n = emit(b, 6);
        if (!n)
            return false;
        n->mode = static_cast<u32>(p.composite.mode);
        return true;
    }
    case ColrPaintKind::solid_glyph:
    case ColrPaintKind::solid: {
        auto* n = static_cast<ColrSolidPaintNode*>(emit(b, 0, nullptr, sizeof(ColrSolidPaintNode)));
        if (!n)
            return false;
        const auto c = e.kind == ColrPaintKind::solid ? p.solid.value : p.solidGlyph.color.value;
        n->values[0] = c.r;
        n->values[1] = c.g;
        n->values[2] = c.b;
        n->values[3] = c.a;
        return e.kind == ColrPaintKind::solid || mask(b, p.solidGlyph.glyphIndex, m);
    }
    case ColrPaintKind::linear_gradient:
    case ColrPaintKind::radial_gradient:
    case ColrPaintKind::sweep_gradient: {
        auto* n = static_cast<ColrPaintNode*>(emit(b, static_cast<u32>(e.kind) - 3, &m, sizeof(ColrPaintNode)));
        if (!n)
            return false;
        // Every gradient starts with {extendMode, stopCount}, then floats in node order, except a
        // radial gradient's radii; a sweep gradient carries four of the six.
        const auto& g = p.linearGradient;
        n->mode = g.extendMode;
        n->count = g.gradientStopCount;
        if (e.kind == ColrPaintKind::sweep_gradient)
            copy_bytes(n->values, &g.x0, 4 * sizeof(float));
        else {
            copy_bytes(n->values, &g.x0, 6 * sizeof(float));
            if (e.kind == ColrPaintKind::radial_gradient) {
                const float radius0 = n->values[2];
                n->values[2] = n->values[3];
                n->values[3] = n->values[4];
                n->values[4] = radius0;
            }
        }
        if (!n->count || n->count > 65536)
            return false;
        auto* stops = arena_allocate<ColrGradientStop>(&b.p->storage, n->count);
        if (!stops)
            return false;
        n->data = static_cast<u32>(reinterpret_cast<u8*>(stops) - b.p->storage.base);
        return b.source->stops(b.source->context,{stops,n->count});
    }
    default:
        return false;
    }
}
} // namespace
bool colr_outline_begin(ColrOutlineWriter* w, float x, float y, bool filled) noexcept {
    w->current = w->start = transform(w->m, {x, y});
    w->filled = filled;
    w->figure = w->next;
    return ++w->commands <= 2048;
}
bool colr_outline_line(ColrOutlineWriter* w, float x, float y) noexcept {
    const auto p = transform(w->m, {x, y});
    if (++w->commands > 2048 || (w->filled && !line(*w, w->current, p)))
        return false;
    w->current = p;
    return true;
}
bool colr_outline_cubic(ColrOutlineWriter* w, float x1, float y1, float x2, float y2, float x3, float y3) noexcept {
    const auto p1 = transform(w->m, {x1, y1}), p2 = transform(w->m, {x2, y2}), p3 = transform(w->m, {x3, y3});
    if (++w->commands > 2048 || (w->filled && !curve(*w, w->current, p1, p2, p3)))
        return false;
    w->current = p3;
    return true;
}
bool colr_outline_close(ColrOutlineWriter* w) noexcept {
    if (++w->commands > 2048 || (w->filled && (w->next == w->figure || w->current.x != w->start.x ||
                                               w->current.y != w->start.y) && !line(*w, w->current, w->start)))
        return false;
    w->current = w->start;
    return true;
}
bool colr_outline_commands(ColrOutlineWriter* w, const GlyphOutline& outline) noexcept {
    w->job->fill = outline.fill_rule == GlyphFillRule::winding ? 1u : 0u;
    for (u32 i = 0; i < outline.count; ++i) {
        const auto& c = outline.commands[i];
        // Close and end commands use the figure start, never their unused points; an open end adds nothing.
        using enum GlyphPathCommandKind;
        if (!(c.kind <= begin_hollow ? colr_outline_begin(w, c.x1, c.y1, c.kind == begin_filled)
              : c.kind == line       ? colr_outline_line(w, c.x1, c.y1)
              : c.kind == cubic      ? colr_outline_cubic(w, c.x1, c.y1, c.x2, c.y2, c.x3, c.y3)
              : c.kind == end_closed ? colr_outline_close(w)
                                     : ++w->commands <= 2048))
            return false;
    }
    return true;
}

bool colr_program_build(ColrPaintProgram* p, const ColrPaintSource& source,
                      const ColrPaintElement& root, ColrRect bounds, float scale) noexcept {
    if (!p || !(scale > 0))
        return false;
    if (!p->storage.base && !arena_initialize(&p->storage, 8 * 1024 * 1024, 0, 4096, ArenaTag::render))
        return false;
    arena_reset(&p->storage);
    p->first = p->last = none;
    p->nodes = p->stack = p->peak_stack = 0;
    reset_value(&p->bounds);
    p->mask_count = p->mask_pixels = 0;
    Builder b{p, &source, scale};
    if (!tree(b, root, identity, 0) || !clip(b, bounds, identity) || p->stack != 1)
        return false;
    if (bounds.right > bounds.left && bounds.bottom > bounds.top) {
        p->bounds.minimum_x = bounds.left;
        p->bounds.minimum_y = bounds.top;
        p->bounds.maximum_x = bounds.right;
        p->bounds.maximum_y = bounds.bottom;
        p->bounds.has_bounds = true;
    }
    p->bounds.count = 1;
    return true;
}

} // namespace maicord
#pragma clang attribute pop
