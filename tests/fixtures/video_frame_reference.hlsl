// Frozen per-pixel NV12 converter (before the shared-chroma fast path). Test reference only.
// Resource types follow the production views (one-slice arrays).
Texture2DArray<float> Luma : register(t0);
Texture2DArray<float2> Chroma : register(t1);
RWTexture2D<unorm float4> Target : register(u0);

cbuffer VideoConstants : register(b0) {
    uint2 Source;
    uint2 Size;
    uint2 Destination;
    // The host's integer coefficients over 256 (VideoConstants): YScale, -YOffset * YScale over 256 * 255, RedCr,
    // -GreenCb, -GreenCr and BlueCb.
    float YScale, Bias, RedCr, GreenCb, GreenCr, BlueCb;
    // Integer box reduction; Size is the reduced extent and Visible the
    // cropped source extent that bounds every Step x Step block.
    uint Step;
    uint2 Visible;
    uint Reserved;
    // video_frame_gpu_lanes(Step): above 1 the host dispatches one row of
    // 64 / Lanes written pixels per group (the shader's split blocks).
    uint Lanes;
};

float3 convert(uint2 position) {
    int luma = int(Luma.Load(int4(position, 0, 0)) * 255.0 + 0.5);
    int2 uv = int2(Chroma.Load(int4(position / 2, 0, 0)) * 255.0 + 0.5) - 128;
    int y = luma * int(YScale * 256.0) + 128 + int(round(Bias * 65280.0));
    int3 rgb = int3(y + int(RedCr * 256.0) * uv.y,
                   y + int(GreenCb * 256.0) * uv.x + int(GreenCr * 256.0) * uv.y,
                   y + int(BlueCb * 256.0) * uv.x);
    return float3(clamp(rgb >> 8, 0, 255));
}

[numthreads(8, 8, 1)]
void cs_main(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID, uint index : SV_GroupIndex) {
    // Only the dispatch geometry follows the host: one thread converts each pixel.
    uint2 pixel = id.xy;
    if (Lanes > 1) {
        if (index % Lanes != 0) return;
        pixel = uint2(group.x * (64 / Lanes) + index / Lanes, group.y);
    }
    if (any(pixel >= Size)) return;
    if (Step <= 1) {
        Target[Destination + pixel] = float4(convert(Source + pixel) / 255.0, 1.0);
        return;
    }
    // Poster thumbnails: average the block, clipped at the visible edge.
    const uint2 first = pixel * Step;
    const uint2 last = min(first + Step, Visible);
    float3 sum = 0;
    [loop] for (uint y = first.y; y < last.y; ++y)
        [loop] for (uint x = first.x; x < last.x; ++x)
            sum += convert(Source + uint2(x, y));
    const uint2 count = last - first;
    Target[Destination + pixel] = float4(sum / (255.0 * count.x * count.y), 1.0);
}
