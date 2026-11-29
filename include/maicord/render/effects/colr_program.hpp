#pragma once
#include "maicord/core/arena.hpp"
#include "maicord/text/opentype/outline.hpp"
#include <stddef.h>

namespace maicord {
struct ColrMatrix { float m11,m12,m21,m22,dx,dy; };
struct ColrRect { float left,top,right,bottom; };
struct ColrColor { float r,g,b,a; };
struct ColrGradientStop { float position; ColrColor color; };
enum class ColrPaintKind : u32 {
    none,layers,solid_glyph,solid,linear_gradient,radial_gradient,sweep_gradient,
    glyph,color_glyph,transform,composite
};
struct ColrPaintColor { ColrColor value; };
// Geometry is in em units, with Y down. Colors are straight-alpha sRGB.
// Sweep angles use counter-clockwise degrees from +X; extend and composite
// modes carry the COLRv1 numeric values. Children preserve paint order.
struct ColrPaintElement {
    ColrPaintKind kind;
    union {
        struct { u32 childCount; } layers;
        struct { u32 glyphIndex; ColrPaintColor color; } solidGlyph;
        ColrPaintColor solid;
        struct { u32 extendMode,gradientStopCount; float x0,y0,x1,y1,x2,y2; } linearGradient;
        struct { u32 extendMode,gradientStopCount; float x0,y0,radius0,x1,y1,radius1; } radialGradient;
        struct { u32 extendMode,gradientStopCount; float centerX,centerY,startAngle,endAngle; } sweepGradient;
        struct { u32 glyphIndex; } glyph;
        struct { u32 glyphIndex; ColrRect clipBox; } colorGlyph;
        ColrMatrix transform;
        struct { u32 mode; } composite;
    } paint;
};

// Postfix program records uploaded to the COLR compute shader; the layout is a GPU contract.
struct ColrPaintOp {
    u32 next,kind,data,count;
    u32 mode,reserved;
};
struct ColrSolidPaintNode : ColrPaintOp {
    float values[4];
};
// Gradients and rectangular clips also carry an inverse transform.
struct ColrPaintNode : ColrPaintOp {
    float values[6],inverse[6];
};
struct ColrMask {
    u32 segments,segment_count,fill,rows;
    i32 left,top;
    u32 width,height;
    float bounds[4];
    u32 glyph,cache_next;
    ColrMatrix transform;
};
static_assert(sizeof(ColrMask)==80);
static_assert(offsetof(ColrMask,rows)==12);
static_assert(offsetof(ColrMask,left)==16);
static_assert(offsetof(ColrMask,bounds)==32);
struct ColrPaintProgram {
    Arena storage;
    u32 first,last,nodes,stack,peak_stack;
    GlyphOutline bounds;
    u32 mask_count,mask_pixels;
};
static_assert(sizeof(ColrPaintOp)==24);
static_assert(sizeof(ColrSolidPaintNode)==40);
static_assert(offsetof(ColrSolidPaintNode,values)==24);
static_assert(sizeof(ColrPaintNode)==72);
static_assert(offsetof(ColrPaintNode,inverse)==48);
static_assert(offsetof(ColrPaintNode,values)==24);
static_assert(offsetof(ColrPaintNode,mode)==16);
static_assert(offsetof(ColrPaintNode,reserved)==20);
static_assert(sizeof(ColrGradientStop)==20);

// A mask's outline goes straight into the program: the source's outline callback gives its figures (em units, Y
// down) to these calls, which place them by the paint's transform and flatten them. A figure starts with begin
// (filled or hollow); close adds the closing edge of a filled figure. Each call is one command; more than 2,048
// commands, or a full program, return false, and the callback then returns false.
struct ColrOutlineWriter;
bool colr_outline_begin(ColrOutlineWriter* writer,float x,float y,bool filled) noexcept;
bool colr_outline_line(ColrOutlineWriter* writer,float x,float y) noexcept;
bool colr_outline_cubic(ColrOutlineWriter* writer,float x1,float y1,float x2,float y2,float x3,float y3) noexcept;
bool colr_outline_close(ColrOutlineWriter* writer) noexcept;
// Gives `outline`'s commands and fill rule (the default is winding).
bool colr_outline_commands(ColrOutlineWriter* writer,const GlyphOutline& outline) noexcept;

// A traversal borrows one source, initially positioned at the supplied root.
// Stops belong to the current leaf. Callbacks must not mutate the program
// arena or re-enter the same source.
struct ColrPaintSource {
    void* context;
    bool (*first_child)(void*,ColrPaintElement*) noexcept;
    bool (*next_sibling)(void*,ColrPaintElement*) noexcept;
    bool (*parent)(void*) noexcept;
    bool (*stops)(void*,Slice<ColrGradientStop>) noexcept;
    bool (*outline)(void*,u16,ColrOutlineWriter*) noexcept;
};
// Failed output must not be submitted; the same program arena can be reset and reused.
bool colr_program_build(ColrPaintProgram* program,const ColrPaintSource& source,
                        const ColrPaintElement& root,ColrRect clip,float pixels_per_em) noexcept;
} // namespace maicord
