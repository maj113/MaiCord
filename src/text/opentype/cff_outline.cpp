#include "cff_internal.hpp"
#include "maicord/core/byte_order.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/sys/simd.hpp"

namespace maicord {
namespace {

#pragma float_control(precise, on, push)
#pragma clang fp contract(off)
inline bool bounded(double value) noexcept { return value >= -1.e12 && value <= 1.e12; }
inline bool integer(double value, i32* out) noexcept {
    if (!(value >= -2147483648.0 && value <= 2147483647.0)) return false;
    *out = static_cast<i32>(value); return *out == value;
}
// The x and y of a point.
using Pair = double __attribute__((ext_vector_type(2)));
using cff_detail::Extent;
using cff_detail::FloatPair;
// Both values are inside the range of the Windows 16.16 transform.
inline bool fixed_range(Pair value) noexcept {
    const auto inside = (value >= -9.e18) & (value <= 9.e18);
    return inside.x & inside.y;
}
// Round to nearest with ties away from zero, as the Windows 16.16 transform does. A zero result can be negative: the
// outline stores no negative zero.
inline Pair rounded(Pair value) noexcept { return __builtin_elementwise_trunc(value + (value < 0 ? Pair(-.5) : Pair(.5))); }

struct VirtualMachine {
    const CffFont& font;
    CffIndex local_subrs;
    GlyphOutline& out;
    u32& work;
    Extent& extent;
    double matrix[6]{};
    double design_scale = 0;
    // 1/units per em, negated for y: the outline's y runs down.
    FloatPair em_scale{};
#if defined(_WIN32)
    static constexpr u32 stack_limit = 48;
    double stack[48]{};
#else
    // decode() points these at its own uncleared arrays: CFF2 allows 513 operands (blend pushes a delta for each
    // region after the default values), CFF1 48. `blend` holds the scalars of the regions of the current item
    // variation data (vsindex), zero at the default instance.
    double* stack = nullptr;
    u32 stack_limit = 48;
    const VariationInstance* variation = nullptr;
    double* blend = nullptr;
    u32 regions = 0;
#endif
    double transient[32]{};
    double x = 0, y = 0;
    Pair translate{};
    double accent_x = 0, accent_y = 0;
    double nominal_width = 0;
    u32 count = 0, stems = 0, random = 1;
    u16 base_code = 0, accent_code = 0;
    bool open = false, drawn = false, ever_drawn = false;
    bool width_seen = false, ended = false, composite = false;
    double oblique_scale = 0;

    // The outline point of the charstring point (a, b): em units with Y down, no negative zero. False when it is out
    // of range.
    bool point(double a, double b, float& px, float& py) noexcept {
        const Pair p = Pair{a, b} + translate;
        FloatPair t;
        if (design_scale) {
            const Pair scaled = p * design_scale;
            if (!fixed_range(scaled)) return false;
            Pair fixed = rounded(scaled) / 65536.0;
            if (oblique_scale) {
                const Pair shift = p.y * oblique_scale;
                if (!fixed_range(shift)) return false;
                fixed.x += rounded(shift).x / 65536.0;
            }
            t = __builtin_convertvector(fixed, FloatPair) * em_scale;
        } else {
            const FloatPair f = __builtin_convertvector(p, FloatPair);
            t = f.x * FloatPair{static_cast<float>(matrix[0]), static_cast<float>(matrix[1])} +
                f.y * FloatPair{static_cast<float>(matrix[2]), static_cast<float>(matrix[3])} +
                FloatPair{static_cast<float>(matrix[4]), static_cast<float>(matrix[5])};
            t.y = -t.y;
        }
        // 1e12f is the largest float up to 1e12.
        const auto inside = __builtin_elementwise_abs(t) <= 1.e12f;
        if (!(inside.x & inside.y)) return false;
        // -0 + 0 is +0, and every other value adds zero unchanged.
        t += 0.f;
        extent.cover(t);
        px = t.x; py = t.y;
        return true;
    }
    // append(), line() and curve() are not inlined: in each drawing operator they grew the client by 8 KB. A closing
    // command has no point, a cubic three and the others one. The unused coordinates stay zero.
    __declspec(noinline) bool append(GlyphPathCommandKind kind, double x1 = 0, double y1 = 0,
                  double x2 = 0, double y2 = 0, double x3 = 0, double y3 = 0) noexcept {
        if (out.count == out.capacity) return false;
        GlyphPathCommand command{}; command.kind = kind;
        if (kind != GlyphPathCommandKind::end_closed && !point(x1, y1, command.x1, command.y1)) return false;
        if (kind == GlyphPathCommandKind::cubic &&
            (!point(x2, y2, command.x2, command.y2) || !point(x3, y3, command.x3, command.y3))) return false;
        out.commands[out.count++] = command;
        return true;
    }

    bool close() noexcept {
        if (!open) return true;
        open = false;
        return !drawn || append(GlyphPathCommandKind::end_closed);
    }
    bool begin() noexcept {
        if (!open) return false;
        if (drawn) return true;
        drawn = true; ever_drawn = true;
        return append(GlyphPathCommandKind::begin_filled, x, y);
    }
    bool move(double dx, double dy) noexcept {
        if (!close()) return false;
        x += dx; y += dy; open = true; drawn = false;
        return bounded(x) && bounded(y);
    }
    __declspec(noinline) bool line(double dx, double dy) noexcept {
        if (!begin()) return false;
        x += dx; y += dy;
        return bounded(x) && bounded(y) && append(GlyphPathCommandKind::line, x, y);
    }
    __declspec(noinline) bool curve(double dx1, double dy1, double dx2, double dy2, double dx3, double dy3) noexcept {
        if (!begin()) return false;
        const double ax = x + dx1, ay = y + dy1, bx = ax + dx2, by = ay + dy2;
        x = bx + dx3; y = by + dy3;
        return bounded(x) && bounded(y) && append(GlyphPathCommandKind::cubic, ax, ay, bx, by, x, y);
    }
    // Every pushed value is in range: an encoded number is at most 32768 in magnitude, and the operators push stack
    // values, the random number or results that they check themselves.
    bool push(double value) noexcept {
        if (count == stack_limit) return false;
        stack[count++] = value; return true;
    }
    // The first stack value is the glyph width (relative to the nominal width). hmtx gives the advance, but a width
    // out of range still makes the charstring malformed.
    bool take_width() noexcept {
        if (!bounded(nominal_width + stack[0])) return false;
        for (u32 i = 1; i < count; ++i) stack[i-1] = stack[i];
        --count;
        return true;
    }
    bool width(u32 required) noexcept {
        if (!width_seen && count == required + 1 && !take_width()) return false;
        width_seen = true;
        return count == required;
    }
    SfntStatus geometry_error() const noexcept {
        return out.count == out.capacity ? SfntStatus::output_too_small : SfntStatus::malformed;
    }

    SfntStatus arithmetic(u8 op) noexcept {
        double a = 0, b = 0;
        i32 index = 0;
        if (op == 0) return count ? SfntStatus::malformed : SfntStatus::ok; // deprecated dotsection
        if (op == 23) {
            random ^= random << 13; random ^= random >> 17; random ^= random << 5;
            return push((static_cast<double>(random) + 1) / 4294967296.0) ? SfntStatus::ok : SfntStatus::malformed;
        }
        if (!count) return SfntStatus::malformed;
        switch (op) {
        case 5: stack[count-1] = stack[count-1] == 0 ? 1 : 0; break;
        case 9: stack[count-1] = absolute_value<double>(stack[count-1]); break;
        case 14: stack[count-1] = -stack[count-1]; break;
        case 18: --count; break;
        case 26:
            if (stack[count-1] < 0) return SfntStatus::malformed;
            stack[count-1] = _mm_cvtsd_f64(_mm_sqrt_sd(_mm_setzero_pd(), _mm_set_sd(stack[count-1]))); break;
        case 27: if (!push(stack[count-1])) return SfntStatus::malformed; break;
        case 21:
            if (!integer(stack[count-1], &index) || index < 0 || index >= 32) return SfntStatus::malformed;
            stack[count-1] = transient[index]; break;
        case 29:
            if (!integer(stack[--count], &index)) return SfntStatus::malformed;
            if (index < 0) index = 0;
            if (static_cast<u32>(index) >= count || !push(stack[count-1-index])) return SfntStatus::malformed;
            break;
        case 22:
            if (count < 4) return SfntStatus::malformed;
            a = stack[count-2] <= stack[count-1] ? stack[count-4] : stack[count-3];
            count -= 4; push(a); break;
        case 30: {
            if (count < 2) return SfntStatus::malformed;
            i32 size = 0, shift = 0;
            if (!integer(stack[count-2], &size) || !integer(stack[count-1], &shift) || size < 0 ||
                static_cast<u32>(size) > count-2) return SfntStatus::malformed;
            count -= 2;
            if (size) {
                shift %= size; if (shift < 0) shift += size;
                double* items = stack + count - size;
                const auto reverse = [](double* p, i32 n) noexcept {for (i32 i = 0, j = n - 1; i < j; ++i, --j) {const double t = p[i]; p[i] = p[j]; p[j] = t;}};
                reverse(items, size); reverse(items, shift); reverse(items + shift, size - shift);
            }
            break;
        }
        default:
            if (count < 2) return SfntStatus::malformed;
            b = stack[count-1]; a = stack[count-2];
            switch (op) {
            case 3: a = a != 0 && b != 0 ? 1 : 0; break;
            case 4: a = a != 0 || b != 0 ? 1 : 0; break;
            case 10: a += b; break;
            case 11: a -= b; break;
            case 12: if (b == 0) return SfntStatus::malformed; a /= b; break;
            case 15: a = a == b ? 1 : 0; break;
            case 20:
                if (!integer(b, &index) || index < 0 || index >= 32) return SfntStatus::malformed;
                transient[index] = a; count -= 2; return SfntStatus::ok;
            case 24: a *= b; break;
            case 28: stack[count-1] = a; stack[count-2] = b; return SfntStatus::ok;
            default: return SfntStatus::unsupported;
            }
            if (!bounded(a)) return SfntStatus::malformed;
            --count; stack[count-1] = a;
        }
        return SfntStatus::ok;
    }

    SfntStatus flex(u8 op) noexcept {
        const double* s = stack;
        bool ok = false;
        if (op == 34 && count == 7) {
            ok = curve(s[0],0,s[1],s[2],s[3],0) && curve(s[4],0,s[5],-s[2],s[6],0);
        } else if (op == 35 && count == 13) {
            ok = curve(s[0],s[1],s[2],s[3],s[4],s[5]) && curve(s[6],s[7],s[8],s[9],s[10],s[11]);
        } else if (op == 36 && count == 9) {
            ok = curve(s[0],s[1],s[2],s[3],s[4],0) && curve(s[5],0,s[6],s[7],s[8],-(s[1]+s[3]+s[7]));
        } else if (op == 37 && count == 11) {
            const double dx = s[0]+s[2]+s[4]+s[6]+s[8], dy = s[1]+s[3]+s[5]+s[7]+s[9];
            ok = curve(s[0],s[1],s[2],s[3],s[4],s[5]) &&
                 curve(s[6],s[7],s[8],s[9],absolute_value<double>(dx)>absolute_value<double>(dy)?s[10]:-dx,absolute_value<double>(dx)>absolute_value<double>(dy)?-dy:s[10]);
        } else return SfntStatus::malformed;
        count = 0;
        return ok ? SfntStatus::ok : geometry_error();
    }

#if !defined(_WIN32)
    // vsindex: blend uses item variation data `index`, its region count and the scalar of each of its regions.
    SfntStatus select_variation(u32 index) noexcept {
        if (index > 0xffff) return SfntStatus::malformed;
        ItemVariationData data;
        const auto status = item_variation_data(font.variations, static_cast<u16>(index), &data);
        if (status != SfntStatus::ok) return status == SfntStatus::invalid_input ? SfntStatus::malformed : status;
        if (data.region_count > 64) return SfntStatus::unsupported;
        regions = data.region_count;
        for (u32 i = 0; i < regions; ++i)
            blend[i] = variation ? variation->scalars[byte_load_be16(data.region_indices.data + i * 2)] : 0;
        return SfntStatus::ok;
    }
    // blend: n default values, then the n * regions deltas (region order within each value), then n. It leaves the
    // n values at the instance.
    SfntStatus apply_blend() noexcept {
        i32 n = 0;
        if (!count || !integer(stack[--count], &n) || n < 0 || static_cast<u64>(n) * (regions + 1) > count)
            return SfntStatus::malformed;
        const u32 values = static_cast<u32>(n), base = count - values * (regions + 1);
        const double* deltas = stack + base + values;
        for (u32 i = 0; i < values; ++i) {
            double value = stack[base + i];
            for (u32 j = 0; j < regions; ++j) value += deltas[i * regions + j] * blend[j];
            if (!bounded(value)) return SfntStatus::malformed;
            stack[base + i] = value;
        }
        count = base + values;
        return SfntStatus::ok;
    }
#endif

    SfntStatus run(ConstSlice<u8> program, u32 depth) noexcept {
        if (depth > 10) return SfntStatus::resource_limit;
        // The program and the work budget in locals: a stack store may alias the parameter's memory or the budget
        // (clang-cl assumes no strict aliasing), which reloaded them for each byte. The budget returns to `work` on
        // each exit and around each subroutine call.
        const u8* const code = program.data;
        const u32 length = program.count;
        u32 budget = work;
        struct Keep { u32& work; const u32& budget; ~Keep() noexcept { work = budget; } } keep{work, budget};
        u32 at = 0;
        while (at < length) {
            if (!budget) return SfntStatus::resource_limit;
            --budget;
            const u8 byte = code[at++];
            if (byte >= 32) {
                double value = static_cast<i32>(byte)-139;
                if (byte == 255) {
                    if (4 > length-at) return SfntStatus::truncated;
                    value = static_cast<i32>(byte_load_be32(code+at))/65536.0;
                    at += 4;
                } else if (byte >= 247) {
                    if (at == length) return SfntStatus::truncated;
                    const u8 next = code[at++];
                    value = byte <= 250 ? (byte-247)*256+next+108 : -(byte-251)*256-next-108;
                }
                if (!push(value)) return SfntStatus::malformed;
                continue;
            }
            bool ok = true;
            const auto* s = stack;
            switch (byte) {
            case 28:
                if (2 > length-at) return SfntStatus::truncated;
                if (!push(static_cast<i16>(byte_load_be16(code+at)))) return SfntStatus::malformed;
                at += 2;
                continue;
            case 12: {
                if (at == length) return SfntStatus::truncated;
                const u8 op = code[at++];
                const auto status = op >= 34 && op <= 37 ? flex(op) : arithmetic(op);
                if (status != SfntStatus::ok) return status;
                continue;
            }
            case 10: case 29: {
                i32 index = 0;
                if (!count || !integer(stack[--count], &index)) return SfntStatus::malformed;
                const auto& subrs = byte == 10 ? local_subrs : font.global_subrs;
                // A negative index wraps to more than any count.
                const u32 actual = static_cast<u32>(index) + subrs.bias;
                if (actual >= subrs.count) return SfntStatus::malformed;
                work = budget;
                const auto status = run(cff_detail::index_object(subrs, actual), depth+1);
                budget = work;
                // Only a subroutine that reaches endchar ends this program early.
                if (status != SfntStatus::ok || ended) return status;
                continue;
            }
#if !defined(_WIN32)
            case 16: {
                if (!font.cff2) return SfntStatus::unsupported;
                const auto status = apply_blend();
                if (status != SfntStatus::ok) return status;
                continue;
            }
            case 15: {
                if (!font.cff2) return SfntStatus::unsupported;
                i32 index = 0;
                if (count != 1 || !integer(stack[0], &index) || index < 0) return SfntStatus::malformed;
                count = 0;
                const auto status = select_variation(static_cast<u32>(index));
                if (status != SfntStatus::ok) return status;
                continue;
            }
#endif
            case 11: return depth ? SfntStatus::ok : SfntStatus::malformed;
            case 14:
                if (!width_seen && (count == 1 || count == 5) && !take_width()) return SfntStatus::malformed;
                if (count == 4) {
                    i32 base = 0, accent = 0;
                    if (font.cid || ever_drawn || !integer(stack[2],&base) || !integer(stack[3],&accent) ||
                        base < 0 || base > 255 || accent < 0 || accent > 255) return SfntStatus::malformed;
                    composite = true; accent_x=stack[0]; accent_y=stack[1];
                    base_code=static_cast<u16>(base); accent_code=static_cast<u16>(accent);
                } else if (count) return SfntStatus::malformed;
                ended = true;
                return close() ? SfntStatus::ok : geometry_error();
            case 1: case 3: case 18: case 23: case 19: case 20:
                if (!width_seen && (count & 1u) && !take_width()) return SfntStatus::malformed;
                width_seen = true;
                if (count & 1u) return SfntStatus::malformed;
                stems += count/2; count=0;
                if (stems > 96) return SfntStatus::malformed;
                if (byte == 19 || byte == 20) {
                    const u32 mask=(stems+7)/8;
                    if (mask > length-at) return SfntStatus::truncated;
                    at += mask;
                }
                continue;
            case 4: if (!width(1)) return SfntStatus::malformed; ok=move(0,s[0]); break;
            case 21: if (!width(2)) return SfntStatus::malformed; ok=move(s[0],s[1]); break;
            case 22: if (!width(1)) return SfntStatus::malformed; ok=move(s[0],0); break;
            case 5:
                if (!count || count%2) return SfntStatus::malformed;
                for (u32 i=0;ok && i<count;i+=2) ok=line(s[i],s[i+1]); break;
            case 6: case 7:
                if (!count) return SfntStatus::malformed;
                for (u32 i=0;ok && i<count;++i) {
                    const bool horizontal=(byte==6) != ((i&1u)!=0);
                    ok=line(horizontal?s[i]:0,horizontal?0:s[i]);
                }
                break;
            case 8:
                if (!count || count%6) return SfntStatus::malformed;
                for (u32 i=0;ok && i<count;i+=6) ok=curve(s[i],s[i+1],s[i+2],s[i+3],s[i+4],s[i+5]); break;
            case 24:
                if (count<8 || (count-2)%6) return SfntStatus::malformed;
                for (u32 i=0;ok && i<count-2;i+=6) ok=curve(s[i],s[i+1],s[i+2],s[i+3],s[i+4],s[i+5]);
                if (ok) ok=line(s[count-2],s[count-1]); break;
            case 25:
                if (count<8 || (count-6)%2) return SfntStatus::malformed;
                for (u32 i=0;ok && i<count-6;i+=2) ok=line(s[i],s[i+1]);
                if (ok) ok=curve(s[count-6],s[count-5],s[count-4],s[count-3],s[count-2],s[count-1]); break;
            case 26: case 27: {
                if (count<4 || (count%4>1)) return SfntStatus::malformed;
                u32 i=count&1u; double extra=i?s[0]:0;
                for (;ok && i<count;i+=4) {
                    ok=byte==26 ? curve(extra,s[i],s[i+1],s[i+2],0,s[i+3])
                                : curve(s[i],extra,s[i+1],s[i+2],s[i+3],0);
                    extra=0;
                }
                break;
            }
            case 30: case 31: {
                if (count<4 || (count%4>1)) return SfntStatus::malformed;
                bool horizontal=byte==31;
                for (u32 i=0;ok && i+3<count;i+=4) {
                    const double extra=count-i==5?s[i+4]:0;
                    ok=horizontal ? curve(s[i],0,s[i+1],s[i+2],extra,s[i+3])
                                  : curve(0,s[i],s[i+1],s[i+2],s[i+3],extra);
                    horizontal=!horizontal;
                }
                break;
            }
            default: return SfntStatus::unsupported;
            }
            count=0;
            if (!ok) return geometry_error();
        }
#if !defined(_WIN32)
        // A CFF2 charstring has no endchar: it ends with its bytes, and a subroutine returns at the end of its bytes.
        if (font.cff2 && !ended) {
            if (depth) return SfntStatus::ok;
            ended = true;
            return close() ? SfntStatus::ok : geometry_error();
        }
#endif
        return ended ? SfntStatus::ok : SfntStatus::truncated;
    }
};

// `variation` (CFF2 only) holds the region scalars of the instance; null draws the default instance.
SfntStatus decode(const CffFont& font, u16 glyph, double dx, double dy,
                    GlyphOutline& output, u32& work, Extent& extent, u32 depth, bool oblique
#if !defined(_WIN32)
                    ,const VariationInstance* variation=nullptr
#endif
                    ) noexcept {
    if (glyph >= font.glyph_count) return SfntStatus::glyph_out_of_range;
    if (depth > 8) return SfntStatus::resource_limit;
    VirtualMachine vm{font, {}, output, work, extent};
#if defined(_WIN32)
    auto status=cff_detail::select_dict(font,glyph,&vm.local_subrs,vm.matrix,&vm.random,&vm.nominal_width);
    if (status!=SfntStatus::ok) return status;
#else
    double stack[513], blend[64];
    vm.stack=stack; vm.blend=blend;
    u32 vsindex=0;
    auto status=cff_detail::select_dict(font,glyph,&vm.local_subrs,vm.matrix,&vm.random,&vm.nominal_width,&vsindex);
    if (status!=SfntStatus::ok) return status;
    if (font.cff2) {
        // CFF2 charstrings carry no width: hmtx and HVAR give the advance.
        vm.stack_limit=513; vm.width_seen=true; vm.variation=variation;
        if (font.variations.table.data) {
            status=vm.select_variation(vsindex);
            if (status!=SfntStatus::ok) return status;
        }
    }
#endif
    if (vm.matrix[0]>0 && vm.matrix[0]==vm.matrix[3] && !vm.matrix[1] && !vm.matrix[2] && !vm.matrix[4] && !vm.matrix[5]) {
        // Windows quantizes uniform scaling in design space to 16.16 before the
        // final single-precision em conversion; a rounded reciprocal alone differs.
        const double scaled=vm.matrix[0]*font.units_per_em*65536.0;
        if (scaled<=2147483647.0) {
            vm.design_scale=static_cast<i32>(scaled+.5);
            const float em=1.0f/font.units_per_em;
            vm.em_scale=FloatPair{em,-em};
        }
    }
    if (!vm.random) vm.random=0x7384a119u;
    if(oblique&&!vm.design_scale)return SfntStatus::unsupported;
    // The shear is resolved once per glyph in the same 16.16 matrix as the font scale.
    if(oblique)vm.oblique_scale=static_cast<i32>(vm.design_scale*(87.0/256.0)+.5);
    vm.translate=Pair{dx,dy};
    status=vm.run(cff_detail::index_object(font.charstrings,glyph),0);
    if (status!=SfntStatus::ok || !vm.composite) return status;
    u16 base=0,accent=0;
    status=cff_detail::standard_glyph(font,vm.base_code,&base); if(status!=SfntStatus::ok)return status;
    status=cff_detail::standard_glyph(font,vm.accent_code,&accent); if(status!=SfntStatus::ok)return status;
    status=decode(font,accent,dx+vm.accent_x,dy+vm.accent_y,output,work,extent,depth+1,oblique); if(status!=SfntStatus::ok)return status;
    return decode(font,base,dx,dy,output,work,extent,depth+1,oblique);
}
#pragma float_control(pop)

SfntStatus outline(const CffFont& font, u16 glyph, GlyphOutline* output, u32 work_limit, bool oblique
#if !defined(_WIN32)
                   ,const VariationInstance* variation=nullptr
#endif
                   ) noexcept {
    glyph_outline_reset(output);
    if (!output->commands || !font.table.data || !font.charstrings.count) return SfntStatus::invalid_input;
    Extent extent;
#if defined(_WIN32)
    auto status=decode(font,glyph,0,0,*output,work_limit,extent,0,oblique);
#else
    auto status=decode(font,glyph,0,0,*output,work_limit,extent,0,oblique,variation);
#endif
    if(status!=SfntStatus::ok) {glyph_outline_reset(output); output->rejected=1;}
    else extent.store(output);
    return status;
}
} // namespace

SfntStatus cff_outline(const CffFont& font, u16 glyph, GlyphOutline* output, u32 work_limit, bool oblique) noexcept {
    return outline(font,glyph,output,work_limit,oblique);
}

#if !defined(_WIN32)
SfntStatus cff2_outline(const CffFont& font, u16 glyph, GlyphOutline* output, ConstSlice<double> coordinates,
                        u32 work_limit, bool oblique) noexcept {
    if (!font.cff2 || !font.variations.table.data || !coordinates.count)
        return outline(font,glyph,output,work_limit,oblique);
    // The scalars of the store's regions, once per glyph: Noto Sans CJK has one region.
    double scalars[64];
    VariationInstance instance{};
    const auto status=font.variations.region_count>64?SfntStatus::unsupported:
        variation_instance_prepare(font.variations,coordinates,{scalars,64},&instance,work_limit);
    if (status!=SfntStatus::ok) {
        glyph_outline_reset(output); output->rejected=1;
        return status;
    }
    return outline(font,glyph,output,work_limit,oblique,&instance);
}
#endif

SfntStatus cff_glyph_ink(const CffFont& font, u16 glyph, ConstSlice<double> coordinates, bool* ink) noexcept {
    constexpr u32 work_limit = 1000000;
    *ink = false;
    if (!font.table.data || !font.charstrings.count) return SfntStatus::invalid_input;
#if defined(_WIN32)
    (void)coordinates;
#else
    double scalars[64];
    VariationInstance instance{};
    const VariationInstance* variation = nullptr;
    if (font.cff2 && font.variations.table.data && coordinates.count) {
        if (font.variations.region_count > 64) return SfntStatus::unsupported;
        const auto status = variation_instance_prepare(font.variations, coordinates, {scalars, 64}, &instance, work_limit);
        if (status != SfntStatus::ok) return status;
        variation = &instance;
    }
#endif
    // The decoder stops when the buffer is full, so most glyphs answer after three commands. A box that is still flat
    // then needs the longer buffer. A glyph that stays flat for longer than that counts as ink.
    GlyphPathCommand commands[128];
    constexpr u32 capacities[]{3, 128};
    for (const u32 capacity : capacities) {
        GlyphOutline out{};
        out.commands = commands; out.capacity = capacity;
        u32 work = work_limit;
        Extent extent;
#if defined(_WIN32)
        const auto status = decode(font, glyph, 0, 0, out, work, extent, 0, false);
#else
        const auto status = decode(font, glyph, 0, 0, out, work, extent, 0, false, variation);
#endif
        if (status != SfntStatus::ok && status != SfntStatus::output_too_small) return status;
        *ink = extent.high.x > extent.low.x && extent.high.y > extent.low.y;
        if (*ink || status == SfntStatus::ok) return SfntStatus::ok;
    }
    *ink = true;
    return SfntStatus::ok;
}

} // namespace maicord
