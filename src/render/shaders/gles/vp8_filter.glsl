// twin: src/render/shaders/vp8_filter.hlsl 88785ebbfc4192cd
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

// Four samples `step` samples apart from sample `index`. The driver merges a row's four loads (HLSL issues one).
ivec4 load_run(uint index, uint step) {
    return ivec4(vp8_yuv[index], vp8_yuv[index + step], vp8_yuv[index + 2u * step], vp8_yuv[index + 3u * step]);
}

void store_run(uint index, uint step, ivec4 values) {
    vp8_yuv[index] = uint(values.x);
    vp8_yuv[index + step] = uint(values.y);
    vp8_yuv[index + 2u * step] = uint(values.z);
    vp8_yuv[index + 3u * step] = uint(values.w);
}

// Filters one line across the edge between p (p3..p0) and q (q0..q3) in place (RFC 6386 section 15). The common
// adjustment (the simple filter, and edges of high variance) moves p0 and q0; an edge of low variance moves two samples
// a side, three at a macroblock edge. An edge_limit of -1 leaves the line as it is.
void filter_edge(inout ivec4 p, inout ivec4 q, int edge_limit, int interior_limit, int hev_threshold,
                 bool macroblock_edge, bool simple) {
    bool apply = 4 * abs(p.w - q.x) + abs(p.z - q.y) <= 2 * edge_limit + 1;
    bool hev = true;
    if (!simple) {
        int interior = max(max(max(abs(p.x - p.y), abs(p.y - p.z)), max(abs(p.z - p.w), abs(q.w - q.z))),
                           max(abs(q.z - q.y), abs(q.y - q.x)));
        apply = apply && interior <= interior_limit;
        hev = max(abs(p.z - p.w), abs(q.y - q.x)) > hev_threshold;
    }
    bool strong = macroblock_edge && !hev;
    int base = 3 * (q.x - p.w) + (hev || macroblock_edge ? clamp(p.z - q.y, -128, 127) : 0);
    int adjustment1 = clamp((base + 4) >> 3, -16, 15), adjustment2 = clamp((base + 3) >> 3, -16, 15);
    int weight = clamp(base, -128, 127), strong0 = (27 * weight + 63) >> 7;
    int change1 = apply ? (strong ? (18 * weight + 63) >> 7 : hev ? 0 : (adjustment1 + 1) >> 1) : 0;
    int change2 = apply && strong ? (9 * weight + 63) >> 7 : 0;
    p.w = clamp(p.w + (apply ? (strong ? strong0 : adjustment2) : 0), 0, 255);
    q.x = clamp(q.x - (apply ? (strong ? strong0 : adjustment1) : 0), 0, 255);
    if (!simple) {
        p.yz = clamp(p.yz + ivec2(change2, change1), 0, 255);
        q.yz = clamp(q.yz - ivec2(change1, change2), 0, 255);
    }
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
// 16-21), the high edge variance threshold (bits 22-23) and the simple filter (bit 24). The simple filter is in the word
// and not read from the constants where filter_lines needs it: the Adreno 730 compiler of driver V@0615 reloads such a
// flag from the constants as a 32-bit move to rN and a 16-bit compare of hrN, which with merged registers is half of
// another register: the move overwrites a live register and the compare reads an unrelated value.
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
           (level >= 40 ? 2u << 22 : level >= 15 ? 1u << 22 : 0u) | (simple_filter != 0u ? 1u << 24 : 0u);
}

// One luma line and one chroma line through `count` macroblocks: each macroblock's edge with the one before, then its
// inner edges. luma and chroma are the lines' first samples, and each step the distance to the next sample; the
// macroblocks' words are at first, first + next, ... A sample goes to memory when no later edge of the line moves it.
void filter_lines(uint luma, uint luma_step, uint chroma, uint chroma_step, uint first, uint next, uint count) {
    // Word indices: four samples of luma (l4) or chroma (c4) a run.
    uint l = luma, c = chroma;
    uint l4 = 4u * luma_step, c4 = 4u * chroma_step;
    ivec4 lp = ivec4(0), cp = ivec4(0); // the previous macroblock's last four samples
    for (uint k = 0u; k < count; ++k, l += 4u * l4, c += 2u * c4) {
        uint word = macroblock_info[first + k * next];
        int edge_limit = k != 0u ? int(word & 255u) - 1 : -1;
        int subblock_limit = int((word >> 8) & 255u) - 1;
        int interior_limit = int((word >> 16) & 63u), hev_threshold = int((word >> 22) & 3u);
        bool simple = (word >> 24) != 0u;
        ivec4 b = load_run(l, luma_step), lc = load_run(l + l4, luma_step);
        ivec4 d = load_run(l + 2u * l4, luma_step), e = load_run(l + 3u * l4, luma_step);
        ivec4 cb = load_run(c, chroma_step), cc = load_run(c + c4, chroma_step);
        // Luma and chroma across the macroblock edge and the first inner edge, then luma's other two. The simple
        // filter leaves chroma alone.
        int chroma_edge = simple ? -1 : edge_limit, chroma_subblock = simple ? -1 : subblock_limit;
        filter_edge(lp, b, edge_limit, interior_limit, hev_threshold, true, simple);
        filter_edge(cp, cb, chroma_edge, interior_limit, hev_threshold, true, simple);
        filter_edge(b, lc, subblock_limit, interior_limit, hev_threshold, false, simple);
        filter_edge(cb, cc, chroma_subblock, interior_limit, hev_threshold, false, simple);
        filter_edge(lc, d, subblock_limit, interior_limit, hev_threshold, false, simple);
        filter_edge(d, e, subblock_limit, interior_limit, hev_threshold, false, simple);
        if (k != 0u) {
            store_run(l - l4, luma_step, lp);
            store_run(c - c4, chroma_step, cp);
        }
        store_run(l, luma_step, b);
        store_run(l + l4, luma_step, lc);
        store_run(l + 2u * l4, luma_step, d);
        store_run(c, chroma_step, cb);
        lp = e;
        cp = cc;
    }
    store_run(l - l4, luma_step, lp);
    store_run(c - c4, chroma_step, cp);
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
    uint plane = lane < 8u ? u_plane_offset : v_plane_offset, chroma_line = lane & 7u;
    // Step 0 filters rows (the vertical edges), step 1 columns: a pitch from one line to the next, a step along one.
    for (uint direction = 0u; direction < 2u; ++direction) {
        bool rows = direction == 0u;
        uint luma_pitch = rows ? luma_stride : 1u, chroma_pitch = rows ? chroma_stride : 1u;
        if (stripe < (rows ? macroblock_rows : macroblock_columns)) {
            filter_lines((stripe * 16u + lane) * luma_pitch, rows ? 1u : luma_stride,
                         plane + (stripe * 8u + chroma_line) * chroma_pitch, rows ? 1u : chroma_stride,
                         rows ? stripe * macroblock_columns : stripe, rows ? 1u : macroblock_columns,
                         rows ? macroblock_columns : macroblock_rows);
        }
        memoryBarrierBuffer();
        barrier();
    }
}
