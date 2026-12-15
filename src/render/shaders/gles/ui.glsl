// twin: src/render/shaders/ui.hlsl 15daeae5b26c061c
// Rectangles, borders, gradients, lines and icons of the UI pass: ui_vertex (STAGE_VS) and ui_pixel (STAGE_PS).

// xy: offset from the rectangle centre, z: the backdrop gradient's position (unclamped); parameters: x radius, y kind,
// zw per kind.
layout(location = 0) flat V2F vec4 v_fill;
layout(location = 1) flat V2F vec4 v_border;
layout(location = 2) V2F vec3 v_local_backdrop;
layout(location = 3) flat V2F vec4 v_params;
layout(location = 4) flat V2F vec2 v_half;

#if defined(STAGE_VS)

// Blocks both stages declare carry an instance name: a program holds one global name per member.
layout(std140, binding = 0) uniform UiFrameVs {
    vec2 coordinate_scale;
    vec2 coordinate_translation;
    float group_opacity;
    float backdrop_axis_x, backdrop_axis_y, backdrop_axis_z;
    float pixels_per_dip;
} frame;

layout(location = 0) in vec4 rect;
layout(location = 1) in vec4 fill;
layout(location = 2) in vec4 border;
layout(location = 3) in vec4 params;

void main() {
    vec2 corner = vec2(gl_VertexID & 1, gl_VertexID >> 1);
    vec2 position = mix(rect.xy, rect.zw, corner);
    vec2 half_size = (rect.zw - rect.xy) * 0.5;
    float kind = params.y;
    // Kind -6 stores gradient stop positions in both alphas.
    vec2 alpha = vec2(fill.a, border.a) * (kind != -6.0 ? frame.group_opacity : 1.0);
    // Kinds whose pixel only scales the premultiplied fill arrive premultiplied.
    vec2 premultiply = kind >= 0.0 || kind == -9.0 || kind == -1.0 || kind == -10.0 ? alpha : vec2(1.0);
    vec2 clip = position * frame.coordinate_scale + frame.coordinate_translation;
    gl_Position = vec4(clip.x, -clip.y, -1.0, 1.0);
    v_fill = vec4(fill.rgb * premultiply.x, alpha.x);
    v_border = vec4(border.rgb * premultiply.y, alpha.y);
    vec2 local = mix(-half_size, half_size, corner);
    // A turned icon (kind -9, border.a radians clockwise; see ui_icon_paint_turned) samples its square cell
    // along the reverse turn. Unturned icons keep the exact 1:1 pixel-snapped read.
    if (kind == -9.0 && border.a != 0.0) {
        float s = sin(border.a), c = cos(border.a);
        local = vec2(c * local.x + s * local.y, c * local.y - s * local.x);
    }
    v_local_backdrop = vec3(local, dot(position, vec2(frame.backdrop_axis_x, frame.backdrop_axis_y)) + frame.backdrop_axis_z);
    v_params = params;
    v_half = half_size;
    // An ordinary rectangle's pixel reads no params.zw: they take the coverage at its corner circles' centres (v_half,
    // half_size less the radius) of the outer edge and of the fill inside the border (the radius less the border
    // width), so the pixel's coverage is one multiply-add of its distance. Its fill arrives less the border.
    if (kind >= 0.0) {
        v_params.zw = 0.5 + (params.x - vec2(0.0, kind)) * frame.pixels_per_dip;
        v_half = half_size - params.x;
        v_fill -= v_border;
    }
}

#else

// The first three floats after group_opacity are the host's float3 backdrop axis.
layout(std140, binding = 8) uniform UiFramePs {
    vec4 frame_unused_;
    float group_opacity;
    float backdrop_axis_x, backdrop_axis_y, backdrop_axis_z;
    // Target pixels per DIP: one pixel is the antialiasing width.
    float pixels_per_dip;
} frame;

// Stop colours (background_colors[1].w flags a light theme), direction XY, stop count (at most five), segments.
layout(std140, binding = 9) uniform UiBackground {
    vec4 background_colors[5];
    vec4 background_controls;
};

layout(binding = 0) uniform highp sampler2D icon_atlas; //! t0
layout(location = 0) out vec4 out_color;

// Interleaved gradient noise (Jimenez 2014) of a pixel centre, in [0, 1).
float background_hash(vec2 pixel) {
    return fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715))));
}

// The global gradient spans the whole backdrop surface. One lookup at a position along its axis.
vec3 backdrop_gradient(float position) {
    if (background_controls.z <= 1.0)
        return background_colors[0].rgb;
    float selected = clamp(position, 0.0, 1.0) * background_controls.w;
    uint first = uint(min(selected, background_controls.w - 1.0));
    return mix(background_colors[first].rgb, background_colors[first + 1u].rgb, selected - float(first));
}

// Fixed screen-space noise of at most half an output byte.
vec3 background_dither(vec3 color, vec2 pixel) {
    return clamp(color + (background_hash(pixel) - 0.5) * (1.0 / 255.0), 0.0, 1.0);
}

// The same noise on a gradient's premultiplied colour, at most alpha (a transparent pixel stays transparent). The
// fixed-point target clamps a negative output to 0 before the blend.
vec4 gradient_dither(vec4 color, vec2 pixel) {
    return vec4(min(color.rgb + (background_hash(pixel) - 0.5) * (1.0 / 255.0), vec3(color.a)), color.a);
}

float rounded_distance(vec2 local, vec2 half_size, float radius) {
    vec2 q = abs(local) - (half_size - radius);
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - radius;
}

// Fill inside the border, then the border ring, antialiased; both colours premultiplied.
vec4 surface_pixel(vec4 fill, vec4 border, float dist, float border_width, float outer) {
    float inner = clamp(0.5 - (dist + border_width) * frame.pixels_per_dip, 0.0, 1.0);
    return fill * inner + border * (outer - inner);
}

vec4 shade() {
    vec2 local = v_local_backdrop.xy;
    float backdrop = v_local_backdrop.z;
    vec2 half_size = v_half;
    float kind = v_params.y;
    // A non-negative kind is an ordinary rounded rectangle's border width.
    if (kind >= 0.0) {
        // ui_vertex took the radius off v_half (rounded_distance without its two radius terms).
        vec2 q = abs(local) - half_size;
        float dist = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0);
        // x: the outer edge's coverage, y: the fill's (inside the border).
        vec2 coverage = clamp(v_params.zw - dist * frame.pixels_per_dip, 0.0, 1.0);
        return v_border * coverage.x + v_fill * coverage.y;
    }
    if (kind == -3.0)
        return vec4(background_dither(backdrop_gradient(backdrop), gl_FragCoord.xy) * v_fill.a, v_fill.a);
    // The rounded rectangle every remaining kind but the icon, line and edge strip shapes itself with.
    float radius = min(v_params.x, min(half_size.x, half_size.y));
    float dist = rounded_distance(local, half_size, radius);
    if (kind == -7.0 || kind == -8.0) {
        // Panels (-7) always tint toward the backdrop; plain surfaces (-8) only while a backdrop gradient is active.
        bool panel = kind == -7.0;
        bool light = background_colors[1].w > 0.5;
        vec3 fill = v_fill.rgb;
        if (panel || background_controls.z >= 1.0)
            fill = mix(light ? vec3(1.0) : vec3(0.0), backdrop_gradient(backdrop), clamp(v_params.w, 0.0, 1.0));
        fill = background_dither(fill, gl_FragCoord.xy);
        vec3 border = v_border.rgb;
        if (panel && v_params.z < 0.0)
            border = mix(fill, light ? vec3(0.0) : vec3(1.0), 0.12);
        return surface_pixel(vec4(fill * v_fill.a, v_fill.a), vec4(border * v_border.a, v_border.a), dist,
                             min(panel ? abs(v_params.z) : 0.0, min(half_size.x, half_size.y)),
                             clamp(0.5 - dist * frame.pixels_per_dip, 0.0, 1.0));
    }
    if (kind == -9.0) {
        // Pixel-snapped icon read 1:1 from its atlas cell; a negative origin is an icon the atlas could not resolve.
        if (v_params.z < 0.0)
            discard;
        vec2 extent = floor(half_size * 2.0 * v_params.x + 0.5);
        vec2 texel = clamp(floor((local + half_size) * v_params.x), vec2(0.0), extent - 1.0);
        float coverage = texelFetch(icon_atlas, ivec2(v_params.zw + texel), 0).x;
        return v_fill * coverage;
    }
    if (kind == -1.0) {
        vec2 a = -v_params.zw, segment = v_params.zw * 2.0;
        float t = clamp(dot(local - a, segment) / max(dot(segment, segment), 0.00001), 0.0, 1.0);
        float d = length(local - a - t * segment) - v_params.x;
        float coverage = clamp(0.5 - d / max(fwidth(d), 0.0001), 0.0, 1.0);
        return v_fill * coverage;
    }
    if (kind == -10.0) {
        // The leading strip of a rounded rectangle v_params.z wide (an accent border); the shape extends past the quad.
        vec2 shape_half = vec2(v_params.z * 0.5, half_size.y);
        float d = rounded_distance(vec2(local.x + half_size.x - shape_half.x, local.y), shape_half,
                                   min(v_params.x, min(shape_half.x, shape_half.y)));
        float coverage = clamp(0.5 - d * frame.pixels_per_dip, 0.0, 1.0);
        return v_fill * coverage;
    }
    if (kind == -4.0) {
        vec2 uv = clamp((local + half_size) / max(half_size * 2.0, 0.0001), 0.0, 1.0);
        vec3 color = mix(vec3(1.0), v_fill.rgb, uv.x) * (1.0 - uv.y);
        float alpha = v_fill.a * clamp(0.5 - dist * frame.pixels_per_dip, 0.0, 1.0);
        return gradient_dither(vec4(color * alpha, alpha), gl_FragCoord.xy);
    }
    if (kind == -5.0) {
        float u = clamp((local.x + half_size.x) / max(half_size.x * 2.0, 0.0001), 0.0, 1.0);
        vec3 color = clamp(abs(fract(u + vec3(0.0, 2.0 / 3.0, 1.0 / 3.0)) * 6.0 - 3.0) - 1.0, 0.0, 1.0);
        float alpha = v_fill.a * clamp(0.5 - dist * frame.pixels_per_dip, 0.0, 1.0);
        return vec4(color * alpha, alpha);
    }
    if (kind == -6.0) {
        vec2 direction = v_params.zw;
        float position = clamp(0.5 + dot(local, direction) / max(dot(half_size, abs(direction)) * 2.0, 0.0001), 0.0, 1.0);
        if (position < v_fill.a || (position >= v_border.a && v_border.a < 1.0))
            discard;
        vec3 color = mix(v_fill.rgb, v_border.rgb,
                         clamp((position - v_fill.a) / max(v_border.a - v_fill.a, 0.0001), 0.0, 1.0));
        float alpha = frame.group_opacity * clamp(0.5 - dist * frame.pixels_per_dip, 0.0, 1.0);
        return gradient_dither(vec4(color * alpha, alpha), gl_FragCoord.xy);
    }
    if (kind == -11.0) {
        // Server profile banner: radial-gradient(105.43% 127.05% at 50.1% 127.05%, border 20.65%, fill 85.16%)
        // over the quad's width and its top v_params.z DIPs.
        float width = half_size.x * 2.0, height = v_params.z;
        vec2 offset = local + half_size - vec2(width * 0.501, height * 1.2705);
        float t = length(offset / max(vec2(width * 1.0543, height * 1.2705), vec2(0.0001)));
        vec4 color = mix(v_border, v_fill, clamp((t - 0.2065) / (0.8516 - 0.2065), 0.0, 1.0));
        float alpha = color.a * clamp(0.5 - dist * frame.pixels_per_dip, 0.0, 1.0);
        return gradient_dither(vec4(color.rgb * alpha, alpha), gl_FragCoord.xy);
    }
    if (kind == -12.0) {
        // Drop shadow: v_params.w plates of v_fill.a, v_params.z DIPs apart, composed as their over-blends would.
        // Plate i covers `coverage - i * plate_step` of the pixel: the first `full` plates cover all of it and each
        // lets 1 - v_fill.a through; the plates from `full` to `edge` cover a part, and the rest nothing.
        float coverage = 0.5 - dist * frame.pixels_per_dip, plate_step = v_params.z * frame.pixels_per_dip;
        float full = clamp(floor((coverage - 1.0) / plate_step) + 1.0, 0.0, v_params.w);
        float edge = min(ceil(coverage / plate_step), v_params.w);
        float clear = exp2(full * log2(1.0 - v_fill.a));
        for (float i = full; i < edge; ++i)
            clear *= 1.0 - v_fill.a * clamp(coverage - i * plate_step, 0.0, 1.0);
        return vec4(v_fill.rgb, 1.0) * (1.0 - clear);
    }
    // -2: vertical two-colour gradient.
    vec4 gradient = mix(v_fill, v_border, clamp((local.y + half_size.y) / max(half_size.y * 2.0, 0.0001), 0.0, 1.0));
    float alpha = gradient.a * clamp(0.5 - dist * frame.pixels_per_dip, 0.0, 1.0);
    return gradient_dither(vec4(gradient.rgb * alpha, alpha), gl_FragCoord.xy);
}

void main() {
    out_color = shade();
}

#endif
