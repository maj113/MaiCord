// twin: src/render/shaders/vp8_filter.hlsl 7819b6595ba024f6
// vp8_filter (STAGE_CS): the VP8 loop filter over the reconstructed planes, the vertical edges and then the horizontal.
layout(local_size_x = 16, local_size_y = 32) in;

layout(std140, binding = 0) uniform Vp8FilterConstants {
    uint macroblock_columns;
    uint macroblock_rows;
    uint luma_stride;
    uint chroma_stride;
    uint u_plane_offset;
    uint v_plane_offset;
    uint filter_level;
    uint sharpness;
    uint simple_filter;
    uint segmentation_enabled;
    uint segment_absolute_delta;
    uint use_filter_delta;
    int segment_filter0;
    int segment_filter1;
    int segment_filter2;
    int segment_filter3;
    int reference_delta0;
    int mode_delta0;
    uint mode_record_bytes;
    uint coefficient_record_bytes;
};

layout(std430, binding = 0) readonly buffer Modes { uint vp8_modes[]; }; //! t0
layout(std430, binding = 1) readonly buffer Coefficients { uint vp8_coefficients[]; }; //! t1
layout(std430, binding = 2) buffer Yuv { uint vp8_yuv[]; }; //! u0

// The VP8 loop filter (RFC 6386 section 15) in two passes: every macroblock's vertical edges, then every horizontal
// edge. A lane filters a whole line in order, each macroblock's edge with the one before and then its inner edges, so
// the lines of a pass are independent. Raster order interleaves the passes by macroblock, which differs only in the
// three columns left of a filtered macroblock edge: there the vertical edge's filter comes before the horizontal edges'
// filters, not after them (the output is visible only, AGENTS.md).
shared uint macroblock_info[1024];

int signed_clip1(int value) {
    return clamp(value, -128, 127);
}

int signed_clip2(int value) {
    return clamp(value, -16, 15);
}

// Four samples `step` samples apart from sample `index`.
ivec4 load_run(uint index, uint step) {
    return ivec4(vp8_yuv[index], vp8_yuv[index + step], vp8_yuv[index + 2u * step], vp8_yuv[index + 3u * step]);
}

void store_run(uint index, uint step, ivec4 values) {
    vp8_yuv[index] = uint(values.x);
    vp8_yuv[index + step] = uint(values.y);
    vp8_yuv[index + 2u * step] = uint(values.z);
    vp8_yuv[index + 3u * step] = uint(values.w);
}

// Filters one line across the inner edge between p0 and q0 (RFC 6386 section 15) in place. An edge_limit of -1 leaves
// the line as it is.
void filter_line(int p3, int p2, inout int p1, inout int p0, inout int q0, inout int q1, int q2, int q3,
                 int edge_limit, int interior_limit, int hev_threshold, bool simple) {
    bool apply = 4 * abs(p0 - q0) + abs(p1 - q1) <= 2 * edge_limit + 1;
    bool hev = true;
    if (!simple) {
        int interior = max(max(max(abs(p3 - p2), abs(p2 - p1)), max(abs(p1 - p0), abs(q3 - q2))),
                           max(abs(q2 - q1), abs(q1 - q0)));
        apply = apply && interior <= interior_limit;
        hev = max(abs(p1 - p0), abs(q1 - q0)) > hev_threshold;
    }
    // The common adjustment (the simple filter, and edges of high variance) moves p0 and q0; an edge of low variance
    // moves two samples a side.
    int base = 3 * (q0 - p0) + (hev ? signed_clip1(p1 - q1) : 0);
    int adjustment1 = signed_clip2((base + 4) >> 3);
    int adjustment2 = signed_clip2((base + 3) >> 3);
    p0 = clamp(p0 + (apply ? adjustment2 : 0), 0, 255);
    q0 = clamp(q0 - (apply ? adjustment1 : 0), 0, 255);
    if (!simple) {
        int change1 = apply && !hev ? (adjustment1 + 1) >> 1 : 0;
        p1 = clamp(p1 + change1, 0, 255);
        q1 = clamp(q1 - change1, 0, 255);
    }
}

// A luma line (x) and a chroma line (y) at once across a macroblock edge or an inner one: lp and cp hold p3..p0, lq and
// cq q0..q3. A macroblock edge of low variance moves three samples a side. The simple filter sets the chroma limit to
// -1.
void filter_pair(inout ivec4 lp, inout ivec4 lq, inout ivec4 cp, inout ivec4 cq, ivec2 edge_limit, int interior_limit,
                 int hev_threshold, bool macroblock_edge, bool simple) {
    ivec2 p3 = ivec2(lp.x, cp.x), q3 = ivec2(lq.w, cq.w);
    ivec2 p2 = ivec2(lp.y, cp.y), p1 = ivec2(lp.z, cp.z), p0 = ivec2(lp.w, cp.w);
    ivec2 q0 = ivec2(lq.x, cq.x), q1 = ivec2(lq.y, cq.y), q2 = ivec2(lq.z, cq.z);
    bvec2 apply = lessThanEqual(4 * abs(p0 - q0) + abs(p1 - q1), 2 * edge_limit + 1);
    bvec2 hev = bvec2(true);
    if (!simple) {
        ivec2 interior = max(max(max(abs(p3 - p2), abs(p2 - p1)), max(abs(p1 - p0), abs(q3 - q2))),
                             max(abs(q2 - q1), abs(q1 - q0)));
        apply = bvec2(apply.x && interior.x <= interior_limit, apply.y && interior.y <= interior_limit);
        hev = greaterThan(max(abs(p1 - p0), abs(q1 - q0)), ivec2(hev_threshold));
    }
    bvec2 strong = macroblock_edge ? not(hev) : bvec2(false);
    ivec2 base = 3 * (q0 - p0) + mix(ivec2(0), clamp(p1 - q1, -128, 127), macroblock_edge ? bvec2(true) : hev);
    ivec2 adjustment1 = clamp((base + 4) >> 3, -16, 15);
    ivec2 adjustment2 = clamp((base + 3) >> 3, -16, 15);
    ivec2 weight = clamp(base, -128, 127);
    ivec2 strong0 = (27 * weight + 63) >> 7;
    ivec2 p0_change = mix(adjustment2, strong0, strong);
    ivec2 q0_change = mix(adjustment1, strong0, strong);
    ivec2 change1 = mix(mix((adjustment1 + 1) >> 1, ivec2(0), hev), (18 * weight + 63) >> 7, strong);
    ivec2 change2 = mix(ivec2(0), (9 * weight + 63) >> 7, strong);
    p0_change = mix(ivec2(0), p0_change, apply);
    q0_change = mix(ivec2(0), q0_change, apply);
    change1 = mix(ivec2(0), change1, apply);
    change2 = mix(ivec2(0), change2, apply);
    p0 = clamp(p0 + p0_change, 0, 255);
    q0 = clamp(q0 - q0_change, 0, 255);
    if (!simple) {
        p1 = clamp(p1 + change1, 0, 255);
        q1 = clamp(q1 - change1, 0, 255);
        if (macroblock_edge) {
            p2 = clamp(p2 + change2, 0, 255);
            q2 = clamp(q2 - change2, 0, 255);
        }
    }
    lp.yzw = ivec3(p2.x, p1.x, p0.x);
    cp.yzw = ivec3(p2.y, p1.y, p0.y);
    lq.xyz = ivec3(q0.x, q1.x, q2.x);
    cq.xyz = ivec3(q0.y, q1.y, q2.y);
}

int segment_filter(uint segment) {
    return segment == 0u ? segment_filter0 : segment == 1u ? segment_filter1 : segment == 2u ? segment_filter2
                                                                                            : segment_filter3;
}

// A macroblock's filter level (0-63) and luma mode from its mode record.
int macroblock_level(uint macroblock, out uint luma_mode) {
    // Mode and coefficient records are word multiples: luma mode in byte 16, segment in byte 18.
    uint modes = vp8_modes[(macroblock * mode_record_bytes + 16u) >> 2u];
    luma_mode = modes & 255u;
    int level = int(filter_level);
    if (segmentation_enabled != 0u) {
        int strength = segment_filter((modes >> 16) & 255u);
        level = segment_absolute_delta != 0u ? strength : level + strength;
    }
    if (use_filter_delta != 0u) {
        level += reference_delta0;
        if (luma_mode == 10u)
            level += mode_delta0;
    }
    return clamp(level, 0, 63);
}

// What the filter needs of a macroblock, a word of macroblock_info: the macroblock edge's limit + 1 (bits 0-7; 0 when
// the macroblock is not filtered), the inner edges' limit + 1 (bits 8-15; 0 without them), the interior limit (bits
// 16-21) and the high edge variance threshold (bits 22-23).
uint macroblock_word(uint macroblock) {
    uint luma_mode;
    int level = macroblock_level(macroblock, luma_mode);
    if (level == 0)
        return 0u;
    int interior_limit = level;
    if (sharpness != 0u) {
        interior_limit >>= sharpness > 4u ? 2 : 1;
        interior_limit = min(interior_limit, 9 - int(sharpness));
    }
    interior_limit = max(interior_limit, 1);
    bool inner =
        luma_mode == 10u || (vp8_coefficients[(macroblock * coefficient_record_bytes + 768u) >> 2u] & 255u) != 0u;
    uint limit = uint(2 * level + interior_limit) + 1u;
    return (limit + 4u) | (inner ? limit << 8 : 0u) | (uint(interior_limit) << 16) |
           (level >= 40 ? 2u << 22 : level >= 15 ? 1u << 22 : 0u);
}

// One luma line and one chroma line through `count` macroblocks: each macroblock's edge with the one before, then its
// inner edges. luma and chroma are the lines' first samples, and each step the distance to the next sample; the
// macroblocks' words are at first, first + next, ... A sample goes to memory when no later edge of the line moves it.
void filter_lines(uint luma, uint luma_step, uint chroma, uint chroma_step, uint first, uint next, uint count,
                  bool simple) {
    ivec4 lp = ivec4(0), cp = ivec4(0); // the previous macroblock's last four samples
    for (uint k = 0u; k < count; ++k) {
        uint word = macroblock_info[first + k * next];
        int edge_limit = k != 0u ? int(word & 255u) - 1 : -1;
        int subblock_limit = int((word >> 8) & 255u) - 1;
        int interior_limit = int((word >> 16) & 63u), hev_threshold = int((word >> 22) & 3u);
        uint l = luma + k * 16u * luma_step, c = chroma + k * 8u * chroma_step;
        ivec4 b = load_run(l, luma_step), lc = load_run(l + 4u * luma_step, luma_step);
        ivec4 d = load_run(l + 8u * luma_step, luma_step), e = load_run(l + 12u * luma_step, luma_step);
        ivec4 cb = load_run(c, chroma_step), cc = load_run(c + 4u * chroma_step, chroma_step);
        filter_pair(lp, b, cp, cb, ivec2(edge_limit, simple ? -1 : edge_limit), interior_limit, hev_threshold, true,
                    simple);
        filter_pair(b, lc, cb, cc, ivec2(subblock_limit, simple ? -1 : subblock_limit), interior_limit, hev_threshold,
                    false, simple);
        filter_line(lc.x, lc.y, lc.z, lc.w, d.x, d.y, d.z, d.w, subblock_limit, interior_limit, hev_threshold, simple);
        filter_line(d.x, d.y, d.z, d.w, e.x, e.y, e.z, e.w, subblock_limit, interior_limit, hev_threshold, simple);
        if (k != 0u) {
            store_run(l - 4u * luma_step, luma_step, lp);
            store_run(c - 4u * chroma_step, chroma_step, cp);
        }
        store_run(l, luma_step, b);
        store_run(l + 4u * luma_step, luma_step, lc);
        store_run(l + 8u * luma_step, luma_step, d);
        store_run(c, chroma_step, cb);
        lp = e;
        cp = cc;
    }
    store_run(luma + (count * 16u - 4u) * luma_step, luma_step, lp);
    store_run(chroma + (count * 8u - 4u) * chroma_step, chroma_step, cp);
}

// Thread (lane, i) filters luma row 16 i + lane and row 8 i + lane % 8 of U (lanes 0-7) or V (lanes 8-15) across the
// picture, then the columns of the same numbers down it.
void main() {
    for (uint k = 0u; k < 2u; ++k) {
        uint macroblock = gl_LocalInvocationIndex * 2u + k;
        if (macroblock < macroblock_columns * macroblock_rows)
            macroblock_info[macroblock] = macroblock_word(macroblock);
    }
    memoryBarrierShared();
    barrier();

    uint lane = gl_LocalInvocationID.x, stripe = gl_LocalInvocationID.y;
    bool simple = simple_filter != 0u;
    uint plane = lane < 8u ? u_plane_offset : v_plane_offset, chroma_line = lane & 7u;
    // Step 0 filters rows (the vertical edges), step 1 columns: a pitch from one line to the next, a step along one.
    for (uint direction = 0u; direction < 2u; ++direction) {
        bool rows = direction == 0u;
        uint luma_pitch = rows ? luma_stride : 1u, chroma_pitch = rows ? chroma_stride : 1u;
        if (stripe < (rows ? macroblock_rows : macroblock_columns)) {
            filter_lines((stripe * 16u + lane) * luma_pitch, rows ? 1u : luma_stride,
                         plane + (stripe * 8u + chroma_line) * chroma_pitch, rows ? 1u : chroma_stride,
                         rows ? stripe * macroblock_columns : stripe, rows ? 1u : macroblock_columns,
                         rows ? macroblock_columns : macroblock_rows, simple);
        }
        memoryBarrierBuffer();
        barrier();
    }
}
