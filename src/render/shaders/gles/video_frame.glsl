// twin: src/render/shaders/video_frame.hlsl a42904c05c24cd04
// cs_main (STAGE_CS): converts a decoder's luma and chroma planes into RGB at the target (rotation, poster box reduction).
layout(local_size_x = 8, local_size_y = 8) in;

#ifdef EXTERNAL_IMAGE
#extension GL_OES_EGL_image_external_essl3 : require
// Android: a picture is one hardware buffer, sampled as an external texture that the driver converts to RGB with the
// buffer's colour space (nearest filtering: one texel per sample).
layout(binding = 0) uniform highp samplerExternalOES luma_plane; //! t0
#else
// A decoder publishes plain 2D plane textures (dma-buf images, CPU planes), read without a sampler.
layout(binding = 0) uniform highp sampler2D luma_plane; //! t0
layout(binding = 1) uniform highp sampler2D chroma_plane; //! t1
#endif
layout(rgba8, binding = 0) uniform writeonly highp image2D target; //! u0

layout(std140, binding = 0) uniform VideoConstants {
    uvec2 Source;
    uvec2 Size;
    uvec2 Destination;
    // The conversion's coefficients for samples and output in 0..1: YScale, Bias (the luma offset's share), RedCr,
    // -GreenCb, -GreenCr and BlueCb (VideoConstants).
    float YScale, Bias, RedCr, GreenCb, GreenCr, BlueCb;
    // Integer box reduction; Size is the reduced extent and Visible the cropped source extent that bounds every
    // Step x Step block.
    uint Step;
    uint VisibleX, VisibleY;
    // Clockwise quarter turns. Size stays the unrotated extent; odd turns write it transposed at Destination.
    uint Rotation;
    // Threads that share one written pixel's block (large steps), else 1; the host dispatches by it.
    uint Lanes;
};

#ifdef EXTERNAL_IMAGE
vec3 chroma_terms(uvec2 texel) {
    return vec3(0.0);
}

vec3 convert(uvec2 position, vec3 terms) {
    return texture(luma_plane, (vec2(position) + 0.5) / vec2(textureSize(luma_plane, 0))).rgb;
}
#else
// RGB = clamp(YScale Y + Bias + the chroma terms, 0, 1); the rgba8 image rounds. A chroma texel's share is shared by
// its luma samples.
vec3 chroma_terms(uvec2 texel) {
    vec2 uv = texelFetch(chroma_plane, ivec2(texel), 0).xy - 128.0 / 255.0;
    return vec3(RedCr * uv.y, GreenCb * uv.x + GreenCr * uv.y, BlueCb * uv.x) + Bias;
}

vec3 convert(uvec2 position, vec3 terms) {
    return clamp(texelFetch(luma_plane, ivec2(position), 0).x * YScale + terms, 0.0, 1.0);
}
#endif

// Written pixel -> unrotated (reduced) source pixel.
uvec2 source_pixel(uvec2 written) {
    if (Rotation == 1u)
        return uvec2(written.y, Size.y - 1u - written.x);
    if (Rotation == 2u)
        return Size - 1u - written;
    if (Rotation == 3u)
        return uvec2(Size.x - 1u - written.y, written.x);
    return written;
}

// A complete S x S block for a literal S of 2 to 4, unrolled so that every load issues before the first conversion
// waits; it spans at most 2 x 2 chroma texels, and one when S is 2 (an even step starts on one).
vec3 block_unrolled(uvec2 first, uint S) {
    uvec2 phase = (S & 1u) != 0u ? first & 1u : uvec2(0u);
    uvec2 texel = (Source + first) / 2u;
    vec3 t00 = chroma_terms(texel);
    vec3 t10 = t00, t01 = t00, t11 = t00;
    if (S > 2u) {
        t10 = chroma_terms(texel + uvec2(1u, 0u));
        t01 = chroma_terms(texel + uvec2(0u, 1u));
        t11 = chroma_terms(texel + 1u);
    }
    vec3 sum = vec3(0.0);
    for (uint y = 0u; y < S; ++y) {
        bool lower = phase.y + y >= 2u;
        for (uint x = 0u; x < S; ++x) {
            bool right = phase.x + x >= 2u;
            sum += convert(Source + first + uvec2(x, y), lower ? (right ? t11 : t01) : (right ? t10 : t00));
        }
    }
    return sum;
}

// The block's chroma texels on every `stride`-th quad row from y0 (a source row of even parity), each with its luma
// quad; pixels outside [first, last) weigh 0. A quad past an odd edge stays inside the plane: Source is even and the
// coded extent too.
vec3 block_quads(uvec2 first, uvec2 last, uint y0, uint stride) {
    vec3 sum = vec3(0.0);
    for (uint y = y0; y < last.y; y += stride) {
        float top = float(y >= first.y), bottom = float(y + 1u < last.y);
        for (uint x = first.x & ~1u; x < last.x; x += 2u) {
            float left = float(x >= first.x), right = float(x + 1u < last.x);
            uvec2 p = Source + uvec2(x, y);
            vec3 terms = chroma_terms(p / 2u);
            sum += convert(p, terms) * (top * left) + convert(p + uvec2(1u, 0u), terms) * (top * right) +
                   convert(p + uvec2(0u, 1u), terms) * (bottom * left) + convert(p + 1u, terms) * (bottom * right);
        }
    }
    return sum;
}

void store_average(uvec2 written, vec3 sum, uvec2 first, uvec2 last) {
    uvec2 count = last - first;
    imageStore(target, ivec2(Destination + written), vec4(sum / (float(count.x) * float(count.y)), 1.0));
}

shared vec3 Partial[64];

// Poster thumbnails and small tiles average Step x Step blocks, clipped at the visible edge; each RGB value is
// clamped before the sum.
void main() {
    uvec2 id = gl_GlobalInvocationID.xy;
    uint index = gl_LocalInvocationIndex;
    uvec2 written_extent = (Rotation & 1u) != 0u ? Size.yx : Size;
    if (Lanes > 1u) {
        // Large steps: Lanes threads split one written pixel's block by quad rows, 64 / Lanes pixels a group.
        uint lane = index % Lanes;
        uvec2 written = uvec2(gl_WorkGroupID.x * (64u / Lanes) + index / Lanes, gl_WorkGroupID.y);
        bool inside = all(lessThan(written, written_extent));
        uvec2 first = uvec2(0u), last = uvec2(1u);
        vec3 sum = vec3(0.0);
        if (inside) {
            first = source_pixel(written) * Step;
            last = min(first + Step, uvec2(VisibleX, VisibleY));
            sum = block_quads(first, last, (first.y & ~1u) + 2u * lane, 2u * Lanes);
        }
        Partial[index] = sum;
        memoryBarrierShared();
        barrier();
        if (inside && lane == 0u) {
            for (uint i = 1u; i < Lanes; ++i)
                sum += Partial[index + i];
            store_average(written, sum, first, last);
        }
        return;
    }
    if (any(greaterThanEqual(id, written_extent)))
        return;
    uvec2 pixel = source_pixel(id);
    if (Step <= 1u) {
        uvec2 p = Source + pixel;
        imageStore(target, ivec2(Destination + id), vec4(convert(p, chroma_terms(p / 2u)), 1.0));
        return;
    }
    uvec2 first = pixel * Step;
    uvec2 last = min(first + Step, uvec2(VisibleX, VisibleY));
    vec3 sum;
    if (Step <= 4u && all(equal(last - first, uvec2(Step)))) {
        if (Step == 2u)
            sum = block_unrolled(first, 2u);
        else if (Step == 3u)
            sum = block_unrolled(first, 3u);
        else
            sum = block_unrolled(first, 4u);
    } else {
        sum = block_quads(first, last, first.y & ~1u, 2u);
    }
    store_average(id, sum, first, last);
}
