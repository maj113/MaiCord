cbuffer UiFrame : register(b0) {
    float2 coordinate_scale;
    float2 coordinate_translation;
    float group_opacity;
};
struct TextEffectMaterial {
    float4 colors[8];
    float left, width, kind, count;
    float animate; float3 reserved;
};
#if defined(__spirv__)
// std140 aligns a float3 to 16 bytes, but the host packs `reserved` right after `animate`: the reference layout
// tools/check_cbuffer_layout.py compares the GLSL twin's block with (no compiler reads this branch).
struct TextEffectStorage {
    float4 colors[8];
    float left, width, kind, count;
    float animate, reserved_x, reserved_y, reserved_z;
};
#endif
cbuffer TextEffects : register(b1) {
    float effect_seconds, effect_scale; float2 effect_reserved;
#if defined(__spirv__)
    TextEffectStorage effects[128];
#else
    TextEffectMaterial effects[128];
#endif
};

struct GlyphVertexInput {
    float4 rectangle : RECT;
    float4 texture_rectangle : TEXCOORD0;
    float4 color : COLOR0;
};

struct GlyphVertexOutput {
    float4 position : SV_Position;
    float2 texture_coordinate : TEXCOORD0;
    // Constant over the glyph quad: not interpolated.
    nointerpolation float4 color : COLOR0;
    nointerpolation float4 texture_bounds : TEXCOORD1;
    // xy: atlas scale; z: glyph-uniform flash or travel, evaluated per corner.
    nointerpolation float3 glyph_parameters : TEXCOORD2;
};

// Cubic-bezier easing through control points (p.x,p.y) and (p.z,p.w); Newton
// iterations solve the curve parameter for t; Horner form reduces each step.
// Three steps solve both curves below to float precision (2.7e-7).
float curve_ease(float t,float4 p) {
    float2 a=1+3*(p.xy-p.zw),b=3*p.zw-6*p.xy,c=3*p.xy;
    float u=saturate(t);
    [unroll] for(int i=0;i<3;i++) {
        float x=((a.x*u+b.x)*u+c.x)*u;
        float d=(3*a.x*u+2*b.x)*u+c.x;
        u=saturate(u-(x-t)/max(d,.001));
    }
    return ((a.y*u+b.y)*u+c.y)*u;
}
static const float4 kProfileCurve=float4(.44,.29,.48,1);
static const float4 kNeonCurve=float4(.24,.31,.36,.93);
// A move is (from,to,t): its value is lerp(from,to,curve_ease(t)); a held value
// has from==to. A vertex solves at most two curves, one per call site below.
float eased(float3 move,float4 curve) { return lerp(move.x,move.y,curve_ease(move.z,curve)); }
float3 pop_move(float cycle,bool shadow) {
    float3 offsets=shadow?float3(.08,.13,0):float3(0,-.05,.08);
    if(cycle>=.5)return float3(offsets.x,offsets.x,0);
    if(cycle<.18)return float3(offsets.xy,cycle/.18);
    if(cycle<.35)return float3(offsets.yz,(cycle-.18)/.17);
    return float3(offsets.zx,(cycle-.35)/.15);
}
// Four-second cycle shared by the independent front and extrusion transforms.
float profile_cycle(TextEffectMaterial effect) { return frac((effect_seconds-effect.reserved.x+60)/4); }

float3 gummy_move(float cycle) {
    if(cycle>=.35)return float3(1,1,0);
    if(cycle<.07)return float3(1,1.28,cycle/.07);
    if(cycle<.14)return float3(1.28,.82,(cycle-.07)/.07);
    if(cycle<.21)return float3(.82,1.1,(cycle-.14)/.07);
    if(cycle<.28)return float3(1.1,.96,(cycle-.21)/.07);
    return float3(.96,1,(cycle-.28)/.07);
}
float3 neon_move(float cycle) {
    const float stops[10]={.15,.16,.18,.20,.22,.23,.25,.28,.50,.51};
    const float values[10]={0,1,0,0,1,0,0,1,0,0};
    float3 move=0;
    [loop]for(uint i=0;i<9;i++)if(cycle>=stops[i]&&cycle<stops[i+1])
        move=float3(values[i],values[i+1],saturate((cycle-stops[i])/(stops[i+1]-stops[i])));
    return move;
}
GlyphVertexOutput glyph_vertex(GlyphVertexInput input, uint vertex_id : SV_VertexID) {
    GlyphVertexOutput output;
    // Four-corner triangle strip.
    const float2 corner = float2(vertex_id & 1u, vertex_id >> 1);
    float4 rectangle=input.rectangle, uv=input.texture_rectangle;
    const bool color_glyph=uv.x>=2;
    if(color_glyph)uv.xz-=2;
    // Preserve the atlas-kind tag here; color sampling returns before using bounds.
    output.texture_bounds=input.texture_rectangle;
    output.glyph_parameters=0;
    if(input.color.r<0 && input.texture_rectangle.x>=0 && !color_glyph) {
        const TextEffectMaterial effect=effects[min(127u,(uint)(-input.color.r-1))];
        // Neon and a moving role gradient draw a halo past the glyph: the quad grows by its radius.
        if(effect.kind==3 || (effect.kind==9 && effect.animate>0)) {
            output.glyph_parameters.xy=(uv.zw-uv.xy)/max(rectangle.zw-rectangle.xy,float2(.001,.001));
            float radius=effect.kind==3?4+.12*effect.reserved.y:4*effect_scale;
            rectangle+=float4(-radius,-radius,radius,radius);
            uv+=float4(-output.glyph_parameters.xy,output.glyph_parameters.xy)*radius;
        }
    }
    float2 position=lerp(rectangle.xy,rectangle.zw,corner);
    if(input.color.r<0 && !color_glyph) {
        const TextEffectMaterial effect=effects[min(127u,(uint)(-input.color.r-1))];
        const bool neon=effect.kind==3 && input.texture_rectangle.x>=0;
        if(neon || input.color.b<0 || effect.kind==4) {
            float3 move=0;
            if(!neon) {
                float progress=input.color.b<0?profile_cycle(effect)*2:(profile_cycle(effect)-.05)/.5;
                move=float3(0,1,saturate(progress));
            } else move=neon_move(profile_cycle(effect));
            output.glyph_parameters.z=effect.animate*eased(move,neon?kNeonCurve:kProfileCurve);
        }
        const bool gummy=effect.kind==8 && effect.animate>0 && input.texture_rectangle.x>=0;
        if(gummy || effect.kind==5) {
            float3 move;
            if(gummy)move=gummy_move(frac((effect_seconds-effect.reserved.x+60-input.color.g*.05)/4));
            else move=pop_move(effect.animate>0?profile_cycle(effect):.75,input.color.b<0&&input.color.g>1.5);
            const float amount=eased(move,kProfileCurve);
            if(gummy) {
                float2 center=float2(input.color.b,effect.reserved.z+effect.reserved.y*.65);
                position=center+(position-center)*float2(amount,2-amount);
            } else position.y+=amount*effect.reserved.y;
        }
    }
    output.position=float4(position*coordinate_scale+coordinate_translation,0,1);
    output.texture_coordinate=lerp(uv.xy,uv.zw,corner);
    output.color = input.color;
    output.color.a *= group_opacity;
    // A plain colour leaves premultiplied; an effect's negative red is its index.
    if (output.color.r >= 0)
        output.color.rgb *= output.color.a;
    return output;
}

Texture2D<float> glyph_atlas : register(t0);
Texture2D<float4> color_glyph_atlas : register(t1);
SamplerState glyph_sampler : register(s0);

// Every sample reads mip 0: the sampler's MaxLOD is 0, so an explicit level is
// exact and spares the pixel quad its implicit-derivative (LOD) work inside the
// divergent paths below.
// Keep expanded halo samples within this glyph's allocation, including at atlas edges.
float glyph_mask(float2 uv,float4 bounds) {
    if(any(uv<bounds.xy)||any(uv>bounds.zw))return 0;
    return glyph_atlas.SampleLevel(glyph_sampler,uv,0);
}
float3 toon_color(TextEffectMaterial effect,float t) {
    const float stops[10]={0,.08,.15,.25,.45,.55,.75,.83,.90,1};
    const uint indices[10]={7,2,1,0,2,0,7,2,1,0};
    float3 a=effect.colors[0].rgb,b=a;float blend=0;
    [unroll]for(uint i=0;i<9;i++)if(t>=stops[i]&&t<=stops[i+1]) {
        // The GLSL twin reads each palette index into a variable first (issue #56: Adreno 630 V@0502.0).
        const uint first=indices[i],second=indices[i+1];
        a=first==7?float3(1,1,1):effect.colors[first].rgb;
        b=second==7?float3(1,1,1):effect.colors[second].rgb;
        blend=saturate((t-stops[i])/(stops[i+1]-stops[i]));
    }
    return lerp(a,b,blend);
}
// GLYPH_PLAIN builds the shader of the glyph draws that hold no effect glyph (no negative red): without the effect
// paths the compiler keeps fewer registers, and plain text draws faster (on Adreno 619, a quarter of its time).
float4 glyph_pixel(GlyphVertexOutput input) : SV_Target0 {
    if(input.texture_bounds.x>=2)return color_glyph_atlas.SampleLevel(glyph_sampler,input.texture_coordinate,0)*input.color.a;
    float coverage=1;
    if(input.texture_coordinate.x<=-2) {
        float2 local=float2(input.texture_coordinate.x+3,input.texture_coordinate.y)-.5;
        coverage=1-smoothstep(.16,.25,dot(local,local));
    } else if(input.texture_bounds.x>=0) {
        // Only a neon effect expands the quad past its allocation; a plain
        // glyph's interpolated coordinate never leaves its own rectangle.
#if !defined(GLYPH_PLAIN)
        if(input.color.r<0)coverage=glyph_mask(input.texture_coordinate,input.texture_bounds);
        else
#endif
        coverage=glyph_atlas.SampleLevel(glyph_sampler,input.texture_coordinate,0);
    }
#if !defined(GLYPH_PLAIN)
    if(input.color.r<0) {
        float3 color;
        // Published materials have palette counts in [1,8] and widths >= 1.
        const TextEffectMaterial effect=effects[min(127u,(uint)(-input.color.r-1))];
        if(effect.kind==3 && input.texture_bounds.x>=0) {
            const float2 directions[8]={float2(1,0),float2(-1,0),float2(0,1),float2(0,-1),
                float2(.707,.707),float2(-.707,.707),float2(.707,-.707),float2(-.707,-.707)};
            float stroke=coverage,glow=0;
            float radius=4+.12*effect.reserved.y,edge=.5+.02*effect.reserved.y;
            [unroll]for(uint d=0;d<8;d++) {
                float2 delta=directions[d]*input.glyph_parameters.xy;
                stroke=max(stroke,glyph_mask(input.texture_coordinate+delta*edge,input.texture_bounds));
                glow+=glyph_mask(input.texture_coordinate+delta*radius*.25,input.texture_bounds)*.5;
                glow+=glyph_mask(input.texture_coordinate+delta*radius*.5,input.texture_bounds)*.3;
                glow+=glyph_mask(input.texture_coordinate+delta*radius*.75,input.texture_bounds)*.2;
            }
            glow=saturate(glow*.2);
            float flash=input.glyph_parameters.z;
            // The face flashes to the pale tint in colors[7] (renderer_text_content.cpp), not to the main colour.
            float3 face=lerp(float3(1,1,1),effect.colors[7].rgb,flash);
            float alpha=coverage+(1-coverage)*stroke+(1-coverage)*(1-stroke)*glow;
            float3 rgb=face*coverage+effect.colors[6].rgb*(1-coverage)*stroke+
                effect.colors[0].rgb*(1-coverage)*(1-stroke)*glow;
            return float4(rgb,alpha)*input.color.a;
        }
        // Resolve the final material first. These paths overwrite the generic
        // gradient, so its divisions and palette lookup are unnecessary.
        if(input.color.b<0 && input.color.g<=1.5)
            color=effect.colors[effect.kind==5?4:5].rgb;
        else if(input.color.b>=0 && effect.kind==1)color=effect.colors[0].rgb;
        else if(input.color.b>=0 && effect.kind==5)color=float3(1,1,1);
        else if(input.color.b>=0 && effect.kind==8)
            color=effect.colors[(uint)input.color.g%(uint)effect.count].rgb;
        else if(input.color.b>=0 && effect.kind==9) {
            // Palette cycle: c1,c2,c1 (or c1,c2,c3,c1) every 100 DIPs; a hovered name's moves 100 DIPs right
            // every 1.5 s.
            float shift=effect.animate*(effect_seconds-effect.reserved.x+60)/1.5;
            float segment=frac((input.position.x/effect_scale-effect.left)/100-shift)*effect.count;
            uint a=min((uint)segment,7u),b=a+1u<(uint)effect.count?a+1u:0u;
            color=lerp(effect.colors[a].rgb,effect.colors[b].rgb,frac(segment));
            if(effect.animate>0 && input.texture_bounds.x>=0) {
                // The 4-DIP glow of the gradient at 70% around the moving name.
                const float2 directions[8]={float2(1,0),float2(-1,0),float2(0,1),float2(0,-1),
                    float2(.707,.707),float2(-.707,.707),float2(.707,-.707),float2(-.707,-.707)};
                float glow=0,radius=4*effect_scale;
                [unroll]for(uint d=0;d<8;d++) {
                    float2 delta=directions[d]*input.glyph_parameters.xy*radius;
                    glow+=glyph_mask(input.texture_coordinate+delta*.5,input.texture_bounds)*.6;
                    glow+=glyph_mask(input.texture_coordinate+delta,input.texture_bounds)*.4;
                }
                float alpha=coverage+(1-coverage)*saturate(glow*.25)*.7;
                return float4(color,1)*alpha*input.color.a;
            }
        }
        else {
            float y=saturate((input.position.y/effect_scale-effect.reserved.z)/max(effect.reserved.y,1));
            if(input.color.b>=0 && effect.kind==4)
                color=toon_color(effect,saturate(y*.25+input.glyph_parameters.z*.75));
            else {
                float x=saturate((input.position.x/effect_scale-effect.left)/effect.width);
                if(input.color.b<0)
                    color=lerp(effect.colors[0].rgb,effect.colors[1].rgb,saturate((x+y+input.glyph_parameters.z)*.5));
                else {
                    float phase=effect.animate*(effect_seconds-effect.reserved.x+60);
                    float diagonal=saturate(((x+y)*.5-.1)/.8);
                    float prism_x=(input.position.x/effect_scale-effect.left)/max(effect.colors[7].a,38);
                    float segment=effect.kind==7?frac(prism_x+phase*.5)*effect.count:diagonal*(effect.count-1);
                    uint a=min((uint)segment,7u),b=min(a+1u,(uint)(effect.count-1));
                    if(effect.kind==7)b=a+1u<(uint)effect.count?a+1u:0u;
                    color=lerp(effect.colors[a].rgb,effect.colors[b].rgb,frac(segment));
                }
            }
        }
        return float4(color*input.color.a,input.color.a)*coverage;
    }
#endif
    // A plain colour arrives premultiplied.
    return input.color*coverage;
}
