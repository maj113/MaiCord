cbuffer UiFrame : register(b0) {
    float2 coordinate_scale;
    float2 coordinate_translation;
    float group_opacity;
    // The global backdrop gradient's position along its axis for a point in
    // this pass's DIPs: dot(point, xy) + z, clamped to [0, 1]. The axis is the
    // palette direction scaled by the backdrop surface (window caption and
    // content) that the gradient spans.
#if defined(__spirv__)
    // std140 aligns a float3 to 16 bytes, but the host packs it HLSL-style at offset 20: the reference layout
    // tools/check_cbuffer_layout.py compares the GLSL twin's block with (no compiler reads this branch).
    float backdrop_axis_x, backdrop_axis_y, backdrop_axis_z;
#else
    float3 backdrop_gradient_axis;
#endif
    // Target pixels per DIP (the DPI scale times the layer scale): one pixel is the antialiasing width.
    float pixels_per_dip;
};

// D3D11BackgroundConstants: stop colours (colors[1].w flags a light theme),
// then direction XY, stop count (at most five) and segment count (stops - 1).
cbuffer UiBackground : register(b1) {
    float4 background_colors[5];
    float4 background_controls;
};

// R8 coverage written by the icon atlas compute rasterizer.
Texture2D<float> icon_atlas : register(t0);

struct VertexInput {
    float4 rectangle : RECT;
    float4 fill : COLOR0;
    float4 border : COLOR1;
    float4 parameters : TEXCOORD0;
};

struct VertexOutput {
    float4 position : SV_Position;
    // Per-instance colours. Ordinary rectangles (parameters.y >= 0), icons, lines and edge strips arrive
    // premultiplied; every other kind keeps straight colour (see ui_vertex).
    nointerpolation float4 fill : COLOR0;
    nointerpolation float4 border : COLOR1;
    // xy: offset from the rectangle centre; z: the backdrop gradient's position, unclamped (linear in the pixel).
    float3 local_and_backdrop : TEXCOORD0;
    nointerpolation float4 parameters : TEXCOORD1;
    nointerpolation float2 half_size : TEXCOORD2;
};

static const float2 kQuadCorners[4] = {
    float2(0.0f, 0.0f), float2(1.0f, 0.0f), float2(0.0f, 1.0f), float2(1.0f, 1.0f),
};

VertexOutput ui_vertex(VertexInput input, uint vertex_id : SV_VertexID) {
    VertexOutput output;
    const float2 corner = kQuadCorners[vertex_id];
    const float2 position = lerp(input.rectangle.xy, input.rectangle.zw, corner);
    const float2 half_size = (input.rectangle.zw - input.rectangle.xy) * 0.5f;
    output.position = float4(position * coordinate_scale + coordinate_translation, 0.0f, 1.0f);
    const float kind = input.parameters.y;
    // Kind -6 stores gradient stop positions in both alphas.
    const float opacity = kind != -6.0f ? group_opacity : 1.0f;
    const float2 alpha = float2(input.fill.a, input.border.a) * opacity;
    // Kinds whose pixel only scales the premultiplied fill arrive premultiplied: the pixel shader would otherwise
    // repeat these multiplications on every pixel.
    const float2 premultiply = kind >= 0.0f || kind == -9.0f || kind == -1.0f || kind == -10.0f ? alpha : 1.0f;
    output.fill = float4(input.fill.rgb * premultiply.x, alpha.x);
    output.border = float4(input.border.rgb * premultiply.y, alpha.y);
    float2 local = lerp(-half_size, half_size, corner);
    // A turned icon (kind -9, border.a radians clockwise; see ui_icon_paint_turned) samples its square cell
    // along the reverse turn. Unturned icons keep the exact 1:1 pixel-snapped read.
    if (kind == -9.0f && input.border.a != 0.0f) {
        float s, c;
        sincos(input.border.a, s, c);
        local = float2(c * local.x + s * local.y, c * local.y - s * local.x);
    }
    output.local_and_backdrop = float3(local, dot(position, backdrop_gradient_axis.xy) + backdrop_gradient_axis.z);
    output.parameters = input.parameters;
    output.half_size = half_size;
    // An ordinary rectangle's pixel reads no parameters.zw: they take the coverage at its corner circles' centres
    // (half_size less the radius) of the outer edge and of the fill inside the border (the radius less the border
    // width), so the pixel's coverage is one multiply-add of its distance. Its fill arrives less the border: the pixel
    // adds the two over the fill's coverage and the border alone over the outer edge's.
    if (kind >= 0.0f) {
        output.parameters.zw = 0.5f + (input.parameters.x - float2(0.0f, kind)) * pixels_per_dip;
        output.half_size = half_size - input.parameters.x;
        output.fill -= output.border;
    }
    return output;
}

// Interleaved gradient noise (Jimenez 2014) of a pixel centre, in [0, 1).
float background_hash(float2 pixel) {
    return frac(52.9829189f * frac(dot(pixel, float2(0.06711056f, 0.00583715f))));
}

// The global gradient spans the whole backdrop surface, so it continues from
// the window caption into the content. One lookup at a position along its axis.
float3 backdrop_gradient(float position) {
    if (background_controls.z <= 1.0f)
        return background_colors[0].rgb;
    const float selected = saturate(position) * background_controls.w;
    const uint first = (uint)min(selected, background_controls.w - 1.0f);
    return lerp(background_colors[first].rgb, background_colors[first + 1u].rgb, selected - first);
}

float3 background_dither(float3 color, float2 pixel_position) {
    // Fixed screen-space noise, no phase term or extra texture. At most half
    // an output byte before composition, never animated sparkling.
    return saturate(color + (background_hash(pixel_position) - 0.5f) / 255.0f);
}

// The same noise on a gradient's premultiplied colour, kept at most alpha (a
// transparent pixel stays transparent): the 8-bit target shows the slope
// between two levels as a mix of both, not as a band edge. A UNORM target
// clamps a negative output to 0 before the blend, so no max is needed.
float4 gradient_dither(float4 color, float2 pixel_position) {
    return float4(min(color.rgb + (background_hash(pixel_position) - 0.5f) / 255.0f, color.a), color.a);
}

float rounded_distance(float2 local, float2 half_size, float radius) {
    const float2 corner_distance = abs(local) - (half_size - radius);
    return length(max(corner_distance, 0.0f)) + min(max(corner_distance.x, corner_distance.y), 0.0f) - radius;
}

// Fill inside the border, then the border ring, antialiased. Both colours are
// premultiplied.
float4 surface_pixel(float4 fill, float4 border, float signed_distance, float border_width, float outer_coverage) {
    const float fill_coverage = saturate(0.5f - (signed_distance + border_width) * pixels_per_dip);
    return fill * fill_coverage + border * (outer_coverage - fill_coverage);
}

float4 ui_pixel(VertexOutput input) : SV_Target0 {
    const float2 local = input.local_and_backdrop.xy;
    const float backdrop = input.local_and_backdrop.z;
    const float2 half_size = input.half_size;
    // A non-negative y is an ordinary rounded rectangle's border width: most
    // of every frame's pixels skip the special kinds (negative y) below.
    if (input.parameters.y >= 0.0f) {
        // PaintStream already clamps both values to the rectangle's half extent; ui_vertex took the radius off
        // half_size (rounded_distance without its two radius terms).
        const float2 corner_distance = abs(local) - half_size;
        const float distance =
            length(max(corner_distance, 0.0f)) + min(max(corner_distance.x, corner_distance.y), 0.0f);
        // x: the outer edge's coverage, y: the fill's (inside the border).
        const float2 coverage = saturate(input.parameters.zw - distance * pixels_per_dip);
        return input.border * coverage.x + input.fill * coverage.y;
    }
    // Every paint producer emits only the kinds tested below (PaintStream and
    // the surface, icon and gradient helpers); the last one, -2, needs no test.
    // Kinds are ordered by the pixels they cover: the canvas shapes nothing,
    // and the surfaces before it share the rounded rectangle below.
    if (input.parameters.y == -3.0f) {
        return float4(background_dither(backdrop_gradient(backdrop), input.position.xy) * input.fill.a,
                      input.fill.a);
    }
    // The rounded rectangle every remaining kind but the icon, line and edge
    // strip shapes itself with.
    const float radius = min(input.parameters.x, min(half_size.x, half_size.y));
    const float signed_distance = rounded_distance(local, half_size, radius);
    if (input.parameters.y == -7.0f || input.parameters.y == -8.0f) {
        // Panels (-7) always tint toward the backdrop; plain surfaces (-8) only
        // while a backdrop gradient is active. Stars, Comets and plugin effects
        // draw in their own pass over the finished canvas (background_fx.hlsl).
        const bool panel = input.parameters.y == -7.0f;
        const bool light = background_colors[1].w > 0.5f;
        float3 fill = input.fill.rgb;
        if (panel || background_controls.z >= 1.0f) {
            const float3 mode_color = light ? float3(1, 1, 1) : float3(0, 0, 0);
            fill = lerp(mode_color, backdrop_gradient(backdrop), saturate(input.parameters.w));
        }
        fill = background_dither(fill, input.position.xy);
        float3 border = input.border.rgb;
        if (panel && input.parameters.z < 0.0f) {
            const float3 edge_tone = light ? float3(0, 0, 0) : float3(1, 1, 1);
            border = lerp(fill, edge_tone, 0.12f);
        }
        return surface_pixel(float4(fill * input.fill.a, input.fill.a),
                             float4(border * input.border.a, input.border.a), signed_distance,
                             min(panel ? abs(input.parameters.z) : 0.0f, min(half_size.x, half_size.y)),
                             saturate(0.5f - signed_distance * pixels_per_dip));
    }
    if (input.parameters.y == -9.0f) {
        // Pixel-snapped icon, read 1:1 from its atlas cell. A negative origin
        // marks an icon the atlas could not resolve this frame.
        if (input.parameters.z < 0.0f)
            discard;
        const float2 extent = floor(half_size * 2.0f * input.parameters.x + 0.5f);
        const float2 texel = clamp(floor((local + half_size) * input.parameters.x), 0.0f, extent - 1.0f);
        const float coverage = icon_atlas.Load(int3(input.parameters.zw + texel, 0));
        return input.fill * coverage;
    }
    if (input.parameters.y == -1.0f) {
        const float2 a = -input.parameters.zw, segment = input.parameters.zw * 2.0f;
        const float t = saturate(dot(local - a, segment) / max(dot(segment, segment), 0.00001f));
        const float distance = length(local - a - t * segment) - input.parameters.x;
        const float coverage = saturate(0.5f - distance / max(fwidth(distance), 0.0001f));
        return input.fill * coverage;
    }
    if (input.parameters.y == -10.0f) {
        // The leading strip of a rounded rectangle parameters.z wide (an
        // accent border): the shape extends past the quad's right edge.
        const float2 shape_half = float2(input.parameters.z * 0.5f, half_size.y);
        const float distance =
            rounded_distance(float2(local.x + half_size.x - shape_half.x, local.y), shape_half,
                             min(input.parameters.x, min(shape_half.x, shape_half.y)));
        const float coverage = saturate(0.5f - distance * pixels_per_dip);
        return input.fill * coverage;
    }
    if (input.parameters.y == -4.0f) {
        const float2 uv = saturate((local + half_size) / max(half_size * 2.0f, 0.0001f));
        const float3 color = lerp(float3(1, 1, 1), input.fill.rgb, uv.x) * (1.0f - uv.y);
        const float alpha = input.fill.a * saturate(0.5f - signed_distance * pixels_per_dip);
        return gradient_dither(float4(color * alpha, alpha), input.position.xy);
    }
    if (input.parameters.y == -5.0f) {
        const float u = saturate((local.x + half_size.x) / max(half_size.x * 2.0f, 0.0001f));
        const float3 color =
            saturate(abs(frac(u + float3(0, 2.0f / 3.0f, 1.0f / 3.0f)) * 6.0f - 3.0f) - 1.0f);
        const float alpha = input.fill.a * saturate(0.5f - signed_distance * pixels_per_dip);
        return float4(color * alpha, alpha);
    }
    if (input.parameters.y == -6.0f) {
        const float2 direction = input.parameters.zw;
        const float position =
            saturate(0.5f + dot(local, direction) / max(dot(half_size, abs(direction)) * 2.0f, 0.0001f));
        if (position < input.fill.a || (position >= input.border.a && input.border.a < 1.0f))
            discard;
        const float3 color =
            lerp(input.fill.rgb, input.border.rgb,
                 saturate((position - input.fill.a) / max(input.border.a - input.fill.a, 0.0001f)));
        const float alpha = group_opacity * saturate(0.5f - signed_distance * pixels_per_dip);
        return gradient_dither(float4(color * alpha, alpha), input.position.xy);
    }
    if (input.parameters.y == -11.0f) {
        // Server profile banner: radial-gradient(105.43% 127.05% at 50.1% 127.05%, border 20.65%, fill 85.16%)
        // over the quad's width and its top parameters.z DIPs.
        const float width = half_size.x * 2.0f, height = input.parameters.z;
        const float2 offset = local + half_size - float2(width * 0.501f, height * 1.2705f);
        const float t = length(offset / max(float2(width * 1.0543f, height * 1.2705f), 0.0001f));
        const float4 color = lerp(input.border, input.fill, saturate((t - 0.2065f) / (0.8516f - 0.2065f)));
        const float alpha = color.a * saturate(0.5f - signed_distance * pixels_per_dip);
        return gradient_dither(float4(color.rgb * alpha, alpha), input.position.xy);
    }
    if (input.parameters.y == -12.0f) {
        // Drop shadow: parameters.w plates of fill.a, parameters.z DIPs apart, composed as their over-blends would.
        // Plate i covers `coverage - i * step` of the pixel: the first `full` plates cover all of it and each lets
        // 1 - fill.a through; the plates from `full` to `edge` cover a part, and the rest nothing.
        const float coverage = 0.5f - signed_distance * pixels_per_dip, step = input.parameters.z * pixels_per_dip;
        const float full = clamp(floor((coverage - 1.0f) / step) + 1.0f, 0.0f, input.parameters.w);
        const float edge = min(ceil(coverage / step), input.parameters.w);
        float clear = exp2(full * log2(1.0f - input.fill.a));
        [loop] for (float i = full; i < edge; ++i)
            clear *= 1.0f - input.fill.a * saturate(coverage - i * step);
        return float4(input.fill.rgb, 1.0f) * (1.0f - clear);
    }
    // -2: vertical two-colour gradient.
    const float4 gradient =
        lerp(input.fill, input.border, saturate((local.y + half_size.y) / max(half_size.y * 2.0f, 0.0001f)));
    const float alpha = gradient.a * saturate(0.5f - signed_distance * pixels_per_dip);
    return gradient_dither(float4(gradient.rgb * alpha, alpha), input.position.xy);
}
