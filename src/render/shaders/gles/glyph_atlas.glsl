// twin: src/render/shaders/glyph_atlas.hlsl 9b4cdb37294f52cc
// glyph_coverage (STAGE_CS): rasterizes glyph and icon outlines into the coverage atlas. Every raster is culled by
// tile: a work group skips each command that cannot reach any sample of its 8 x 8 tile, and takes only the winding of
// one that lies right of it. Measured on the UI's own rasters, that pays at every size.
layout(local_size_x = 8, local_size_y = 8) in;

struct GlyphPathCommand {
    vec2 point1;
    vec2 point2;
    vec2 point3;
    uint kind;
};

layout(std430, binding = 0) readonly buffer RasterData { uint raster_data[]; }; //! t0
// ES 3.1 storage images have no 8-bit single-channel format: the atlas is RGBA8 and coverage is stored in every channel.
layout(rgba8, binding = 0) uniform writeonly highp image2D coverage_atlas; //! u0

// GLYPH_JOBS is the job count a dispatch carries: the job headers fill the first GLYPH_JOBS records of the raster
// data (glyph_raster_batch_limit in C++).
#define GLYPH_JOBS 16

// A crossing right of the sample without a division: the side test's sign against the edge direction replaces the
// crossing abscissa (as colr_paint does). Across the sample row the end and start comparisons differ, and their
// difference is the edge's direction; elsewhere it is zero.
void accumulate_crossing(vec2 sample_position, vec2 line_start, vec2 line_end, inout int winding) {
    vec2 delta = line_end - line_start, offset = sample_position - line_start;
    float side = delta.x * offset.y - offset.x * delta.y;
    winding += side * delta.y > 0.0 ? int(line_end.y > sample_position.y) - int(line_start.y > sample_position.y) : 0;
}

// Filled contours and stroked (icon) centrelines take the same squared distance to the segment.
void accumulate_distance(vec2 sample_position, vec2 line_start, vec2 line_end, inout float minimum_distance_squared) {
    vec2 delta = line_end - line_start;
    // A degenerate segment is a dot; the clamp keeps it at line_start.
    float projection = clamp(dot(sample_position - line_start, delta) / max(dot(delta, delta), 1.0e-12), 0.0, 1.0);
    vec2 distance_vector = sample_position - (line_start + delta * projection);
    minimum_distance_squared = min(minimum_distance_squared, dot(distance_vector, distance_vector));
}

// A filled cubic becomes n equal steps of t, n = ceil(sqrt(0.75 * M / tolerance)) with M the larger second difference
// of its control points in pixels (Wang's bound, as Skia's wangs_formula): no chord lies farther than the tolerance
// from the curve. The tolerance is 1/256 pixel and n rounds up to 4, 8 or 12, so n <= 4 is 0.75 * M * 256 <= 16, that
// is (192 * M)^2 <= 256, and n <= 8 is (192 * M)^2 <= 4096: no square root. The filled loop runs whole groups of 4.
// Text cubics are short (TrueType's quadratics, elevated) and most take 4 or 8; a curve with M of 0.75 pixels or more
// keeps 12 (there 12 steps are farther from it than the tolerance).
// Unlike the HLSL twin, each lane evaluates its point (no table) and 12 steps take the groups of 4 too: on Adreno 619
// a constant table indexed per lane cost more than the evaluation, and these took 20 % less GPU time than the twin's
// shape for text at 12 to 24 pixels per em (12 % for stroked icons, 3 % at 36 and 48).
#define CURVE_STEPS_LIMIT 12u
uint curve_steps(vec2 start, vec2 control1, vec2 control2, vec2 end, float steps_scale) {
    vec2 first = start - 2.0 * control1 + control2, second = control1 - 2.0 * control2 + end;
    float squared = max(dot(first, first), dot(second, second)) * steps_scale;
    return squared <= 256.0 ? 4u : squared <= 4096.0 ? 8u : CURVE_STEPS_LIMIT;
}

GlyphPathCommand load_command(uint index) {
    uint at = 7u * index;
    GlyphPathCommand command;
    command.point1 = uintBitsToFloat(uvec2(raster_data[at], raster_data[at + 1u]));
    command.point2 = uintBitsToFloat(uvec2(raster_data[at + 2u], raster_data[at + 3u]));
    command.point3 = uintBitsToFloat(uvec2(raster_data[at + 4u], raster_data[at + 5u]));
    command.kind = raster_data[at + 6u];
    return command;
}

// Per-thread state shared by the helpers below and the command loop.
vec2 sample_position, tile_low, tile_high;
float reach, minimum_distance_squared, stroke_distance_squared;
int winding;

// What a segment or curve whose control points span [low, high] can change for any sample of this group's tile:
// 0 nothing, 1 only the winding, 2 the distance too. A distance beyond `reach` (one pixel past the stroke's half
// width, in em) saturates the coverage whatever its value, and a crossing needs the box to overlap the sample rows
// and reach the sample or lie to its right.
uint relevance(vec2 low, vec2 high) {
    if (tile_low.y - high.y > reach || low.y - tile_high.y > reach || tile_low.x - high.x > reach)
        return 0u;
    return low.x - tile_high.x > reach ? 1u : 2u;
}

// The winding of a filled segment or curve from `start` to `end` that lies right of every sample of the tile: each of
// its segments that spans a sample's row crosses it right of the sample, so the crossings add up to the two ends'
// sides of the row (a curve's last segment ends exactly at the end point).
void accumulate_right(vec2 start, vec2 end) {
    winding += int(end.y > sample_position.y) - int(start.y > sample_position.y);
}

// A relevant curve's segment ends: lane k of the group computes end k once, and every lane reads them all. When each
// lane computed all of them, a raster took 3 to 4 times the GPU time.
shared vec2 curve_points[CURVE_STEPS_LIMIT];

void main() {
    uvec3 id = gl_GlobalInvocationID;
    uint offset = gl_WorkGroupID.z * 7u;
    uvec4 raster = uvec4(raster_data[offset], raster_data[offset + 1u], raster_data[offset + 2u],
                         raster_data[offset + 3u]);
    vec3 values = uintBitsToFloat(uvec3(raster_data[offset + 4u], raster_data[offset + 5u], raster_data[offset + 6u]));
    uvec2 destination_origin = uvec2(raster.x & 65535u, raster.x >> 16u);
    uvec2 destination_size = uvec2(raster.y & 65535u, raster.y >> 16u);
    uint command_count = raster.z & 65535u, fill_rule = (raster.z >> 16u) & 1u, allocation_padding = raster.w >> 16u;
    // Stroke half-width in 1/256 pixels; zero (all text) leaves coverage unchanged.
    float stroke_half_width = float(raster.z >> 17u) * (1.0 / 256.0);
    bool stroking = stroke_half_width > 0.0;
    float pixels_per_em = values.x;
    vec2 outline_origin = values.yz;
    // The whole group leaves together: every lane that stays reaches each barrier below.
    if (any(greaterThanEqual(gl_WorkGroupID.xy * 8u, destination_size)))
        return;
    // Linear filtering can reach outside the glyph's UV rectangle. Initialize the allocator-owned gutter on every
    // raster, including recycled shelves.
    bool gutter = any(lessThan(id.xy, uvec2(allocation_padding))) ||
                  any(greaterThanEqual(id.xy, destination_size - allocation_padding));

    sample_position = outline_origin + (vec2(id.xy - allocation_padding) + 0.5) / pixels_per_em;
    winding = 0;
    // Infinity keeps the reduction valid even when sample coordinates are large.
    minimum_distance_squared = uintBitsToFloat(0x7f800000u);
    stroke_distance_squared = uintBitsToFloat(0x7f800000u);
    // Sample positions grow monotonically with the pixel, so these bound every sample of the group; the reach absorbs
    // rounding. A stroke's coverage ends half a pixel past its half-width.
    ivec2 first_pixel = ivec2(gl_WorkGroupID.xy * 8u) - int(allocation_padding);
    tile_low = outline_origin + (vec2(first_pixel) + 0.5) / pixels_per_em;
    tile_high = outline_origin + (vec2(first_pixel + 7) + 0.5) / pixels_per_em;
    reach = (1.0 + stroke_half_width) / pixels_per_em;
    // (0.75 / (1/256 pixel))^2 per em^2 of squared second difference.
    float steps_scale = (192.0 * pixels_per_em) * (192.0 * pixels_per_em);
    vec2 current = vec2(0.0);
    bool contour_filled = false;

    // Contours arrive closed: GlyphRasterBatch::add uploads each end_closed as a line back to its contour's first
    // point, and end markers draw nothing.
    for (uint index = 0u; index < command_count; ++index) {
        GlyphPathCommand command = load_command(uint(GLYPH_JOBS) + (raster.w & 65535u) + index);
        if (command.kind == 2u || command.kind == 3u) {
            bool curve = command.kind == 3u;
            vec2 control = curve ? command.point2 : command.point1;
            vec2 end = curve ? command.point3 : command.point1;
            uint relevant = relevance(min(min(current, command.point1), min(control, end)),
                                      max(max(current, command.point1), max(control, end)));
            // Relevance, the command and the contour state are uniform over the group, so every lane takes the same
            // branches and reaches the barriers.
            if (relevant == 2u) {
                if (curve) {
                    // A stroke (icons) keeps 12 steps: icons are few.
                    uint steps = CURVE_STEPS_LIMIT;
                    if (!stroking) steps = curve_steps(current, command.point1, control, end, steps_scale);
                    if (contour_filled || stroking) {
                        memoryBarrierShared();
                        barrier();
                        uint lane = gl_LocalInvocationIndex;
                        if (lane < steps) {
                            // The last end is the curve's own end exactly (the next command starts there).
                            float t = float(lane + 1u) / float(steps), s = 1.0 - t;
                            curve_points[lane] = lane + 1u == steps
                                                     ? end
                                                     : s * s * s * current + 3.0 * s * s * t * command.point1 +
                                                           3.0 * s * t * t * control + t * t * t * end;
                        }
                        memoryBarrierShared();
                        barrier();
                    }
                    // A loop of each (2.7 % faster than one loop that branches per segment), so a filled contour
                    // computes no stroke distance.
                    vec2 segment_start = current;
                    if (contour_filled) {
                        for (uint first = 0u; first < steps; first += 4u) {
                            for (uint segment = 0u; segment < 4u; ++segment) {
                                vec2 segment_end = curve_points[first + segment];
                                accumulate_distance(sample_position, segment_start, segment_end,
                                                    minimum_distance_squared);
                                accumulate_crossing(sample_position, segment_start, segment_end, winding);
                                segment_start = segment_end;
                            }
                        }
                    } else if (stroking) {
                        for (uint segment = 0u; segment < CURVE_STEPS_LIMIT; ++segment) {
                            vec2 segment_end = curve_points[segment];
                            accumulate_distance(sample_position, segment_start, segment_end, stroke_distance_squared);
                            segment_start = segment_end;
                        }
                    }
                } else if (contour_filled) {
                    // A line is one segment to its end point.
                    accumulate_distance(sample_position, current, end, minimum_distance_squared);
                    accumulate_crossing(sample_position, current, end, winding);
                } else if (stroking) {
                    accumulate_distance(sample_position, current, end, stroke_distance_squared);
                }
            } else if (relevant != 0u && contour_filled) {
                accumulate_right(current, end);
            }
            current = end;
        } else if (command.kind <= 1u) {
            current = command.point1;
            contour_filled = command.kind == 0u;
        }
    }

    bool inside = fill_rule == 0u ? (winding & 1) != 0 : winding != 0;
    // Square root and the positive pixel scale are monotonic, so they apply once to the minimum rather than per
    // segment.
    float dist = sqrt(minimum_distance_squared) * pixels_per_em;
    float signed_distance = inside ? -dist : dist;
    float coverage = clamp(0.5 - signed_distance, 0.0, 1.0);
    if (stroking) {
        // Filled contours are stroked too, giving round joins on solid shapes.
        float stroke_distance = sqrt(min(minimum_distance_squared, stroke_distance_squared)) * pixels_per_em;
        coverage = max(coverage, clamp(0.5 + stroke_half_width - stroke_distance, 0.0, 1.0));
    }
    if (all(lessThan(id.xy, destination_size)))
        imageStore(coverage_atlas, ivec2(destination_origin + id.xy), vec4(gutter ? 0.0 : coverage));
}
