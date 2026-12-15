#pragma once
#include "maicord/media/video/hevc_slice_detail.hpp"
#include "hevc_bits.hpp"

// The slice segment header syntax of H.265 7.3.6.1, written once. The picture parser (hevc_parse_slice) keeps the
// picture-level fields in a HevcSlice; the slice parameter parser (hevc_parse_slice_detail, VA-API) keeps what a
// driver takes in a HevcSliceDetail. Detail selects which of them `output` is. Both read the same bits and apply the
// same checks, so a slice one accepts the other accepts.
namespace maicord {
namespace hevc_slice_header {

// pred_weight_table(): the coded weights and offsets, ChromaOffset derived by 7-56. `d` is null for the picture parser.
template <bool Detail>
inline void weights(HevcBits& b, HevcSliceDetail* d, u32 l0, u32 l1, bool bipred) noexcept {
    const u32 luma = b.ue(7);
    const i32 chroma = static_cast<i32>(luma) + b.se(-7, 7);
    if (chroma < 0 || chroma > 7) {
        b.error = HevcError::malformed;
        return;
    }
    if constexpr (Detail) {
        d->weighted = true;
        d->luma_log2_weight_denom = static_cast<u8>(luma);
        d->delta_chroma_log2_weight_denom = static_cast<i8>(chroma - static_cast<i32>(luma));
    }
    for (u32 list = 0; list < (bipred ? 2u : 1u); ++list) {
        const u32 count = list ? l1 : l0;
        bool y[15]{}, uv[15]{};
        for (u32 i = 0; i < count; ++i) y[i] = b.bit();
        for (u32 i = 0; i < count; ++i) uv[i] = b.bit();
        for (u32 i = 0; i < count; ++i) {
            if (y[i]) {
                const i32 weight = b.se(-128, 127), offset = b.se(-128, 127);
                if constexpr (Detail) {
                    d->delta_luma_weight[list][i] = static_cast<i8>(weight);
                    d->luma_offset[list][i] = static_cast<i8>(offset);
                }
            }
            for (u32 c = 0; c < 2; ++c) {
                i32 delta_weight = 0, delta_offset = 0;
                if (uv[i]) {
                    delta_weight = b.se(-128, 127);
                    delta_offset = b.se(-512, 511);
                }
                if constexpr (Detail) {
                    const i32 weight = (1 << chroma) + delta_weight;
                    i32 offset = 128 + delta_offset - ((128 * weight) >> chroma);
                    offset = offset < -128 ? -128 : offset > 127 ? 127 : offset;
                    d->delta_chroma_weight[list][i][c] = static_cast<i8>(delta_weight);
                    d->chroma_offset[list][i][c] = static_cast<i8>(offset);
                }
            }
        }
    }
}

// The emulation prevention bytes among the first `bytes` payload bytes.
inline u32 escapes_in(const u8* data, u32 bytes) noexcept {
    u32 count = 0, zeroes = 0;
    for (u32 i = 0; i < bytes; ++i) {
        if (zeroes >= 2 && data[i] == 3) {
            ++count;
            zeroes = 0;
            ++i; // the byte after an emulation prevention byte is data
            if (i < bytes) zeroes = data[i] == 0 ? 1u : 0u;
            continue;
        }
        zeroes = data[i] == 0 ? zeroes + 1u : 0u;
    }
    return count;
}

// Where the short-term set goes: into the header of the picture parser, else into `scratch`.
inline HevcReferenceSet& hevc_short_term(HevcSlice& slice, HevcReferenceSet&) noexcept {
    return slice.header.short_term;
}
inline HevcReferenceSet& hevc_short_term(HevcSliceDetail&, HevcReferenceSet& scratch) noexcept {
    return scratch;
}

// `previous` is the header (picture parser) or the detail (slice parameter parser) of the previous segment, which a
// dependent segment inherits. Parses in place: the caller reads *output only after success.
template <bool Detail, class Previous, class Output>
HevcError parse(const HevcNal& n, const HevcConfiguration& c, const Previous* previous, Output* output) noexcept {
    const auto& s = c.sps;
    const auto& p = c.pps;
    auto b = hevc_payload(n.bytes, n.type);
    Output& o = *output;
    const bool irap = n.type >= 16 && n.type <= 23;
    const bool idr = n.type == 19 || n.type == 20;
    if constexpr (!Detail) {
        HevcPictureHeader& v = o.header;
        v.nal_type = n.type;
        v.temporal_id = n.temporal_id;
        v.irap = irap;
        v.idr = idr;
        v.reference = n.type >= 16 || (n.type & 1u);
    }
    o.first = b.bit();
    if (irap) {
        const bool no_output_prior = b.bit();
        if constexpr (!Detail)
            o.header.no_output_prior = no_output_prior;
    }
    const u32 pps_id = b.ue(63);
    if constexpr (!Detail)
        o.header.pps_id = static_cast<u8>(pps_id);
    if (pps_id != p.id) return HevcError::unsupported;
    const u32 ctb = 1u << (s.log2_min_cb_minus3 + 3 + s.log2_diff_cb),
              width = (s.coded_width + ctb - 1) / ctb, height = (s.coded_height + ctb - 1) / ctb,
              total = width * height;
    if (!o.first) {
        o.dependent = p.dependent_slices && b.bit();
        o.address = b.read(hevc_ceil_log2(total));
        if (!o.address || o.address >= total) b.error = HevcError::malformed;
    }
    if (o.dependent) {
        if (!previous) return HevcError::malformed;
        if constexpr (Detail) {
            const u32 address = o.address;
            o = *previous;
            o.address = address;
            o.first = false;
            o.dependent = true;
        } else {
            o.header = *previous;
        }
    } else {
        for (u32 i = 0; i < p.extra_slice_bits; ++i) b.bit();
        const u8 slice_type = static_cast<u8>(b.ue(2));
        if constexpr (Detail)
            o.slice_type = slice_type;
        else o.header.slice_type = slice_type;
        if (p.output_flag_present) {
            const bool output_flag = b.bit();
            if constexpr (!Detail)
                o.header.output = output_flag;
        }
        u32 current = 0;
        bool temporal_mvp = false;
        if (!idr) {
            const u32 poc_lsb = b.read(s.poc_bits);
            if constexpr (!Detail)
                o.header.poc_lsb = static_cast<u16>(poc_lsb);
            HevcReferenceSet scratch{};
            HevcReferenceSet& set = hevc_short_term(o, scratch);
            if (!b.bit()) {
                if constexpr (Detail) {
                    hevc_parse_reference_set(b, s.short_term, s.short_term_count, s.short_term_count, &set);
                } else {
                    const u32 start = b.position;
                    hevc_parse_reference_set(b, s.short_term, s.short_term_count, s.short_term_count, &set,
                                             &o.header.reference_rps_delta_count);
                    const u32 bits = b.position - start;
                    if (bits > 65535) b.error = HevcError::unsupported;
                    o.header.short_term_bits = static_cast<u16>(bits);
                }
            } else {
                if (!s.short_term_count) return HevcError::malformed;
                const u32 index = s.short_term_count > 1 ? b.read(hevc_ceil_log2(s.short_term_count)) : 0;
                if (index >= s.short_term_count) return HevcError::malformed;
                set = s.short_term[index];
            }
            for (u32 i = 0; i < u32{set.negative} + set.positive; ++i)
                if (set.used & (1u << i)) ++current;
            if (s.long_term_present) {
                const u32 from_sps_count = s.long_term_count ? b.ue(s.long_term_count) : 0,
                          explicit_count = b.ue(15);
                if (from_sps_count + explicit_count > 15) return HevcError::unsupported;
                if constexpr (!Detail)
                    o.header.long_term_count = static_cast<u8>(from_sps_count + explicit_count);
                u64 cycles{};
                for (u32 i = 0; i < from_sps_count + explicit_count; ++i) {
                    u16 lsb;
                    bool used;
                    if (i < from_sps_count) {
                        const u32 index =
                            s.long_term_count > 1 ? b.read(hevc_ceil_log2(s.long_term_count)) : 0;
                        if (index >= s.long_term_count) return HevcError::malformed;
                        lsb = s.long_term_lsb[index];
                        used = (s.long_term_used & (1u << index)) != 0;
                    } else {
                        lsb = static_cast<u16>(b.read(s.poc_bits));
                        used = b.bit();
                    }
                    if (used) ++current;
                    const bool delta_msb_present = b.bit();
                    if constexpr (!Detail) {
                        auto& ref = o.header.long_term[i];
                        ref.poc_lsb = lsb;
                        ref.used = used;
                        ref.delta_msb_present = delta_msb_present;
                    }
                    if (delta_msb_present) {
                        const u32 delta = b.ue(65535);
                        if constexpr (!Detail) {
                            cycles = (i == 0 || i == from_sps_count) ? delta : cycles + delta;
                            if (cycles > 0xffffffffu) return HevcError::malformed;
                            o.header.long_term[i].delta_msb_cycles = static_cast<u32>(cycles);
                        }
                    }
                }
            }
            if (s.temporal_mvp) temporal_mvp = b.bit();
        }
        bool sao_luma = false, sao_chroma = false;
        if (s.sao) {
            sao_luma = b.bit();
            sao_chroma = b.bit();
        }
        if constexpr (Detail) {
            o.temporal_mvp = temporal_mvp;
            o.sao_luma = sao_luma;
            o.sao_chroma = sao_chroma;
        }
        if (slice_type != 2) {
            u32 l0 = p.references_l0, l1 = p.references_l1;
            if (b.bit()) {
                l0 = b.ue(14) + 1;
                if (slice_type == 0) l1 = b.ue(14) + 1;
            }
            if constexpr (Detail) {
                o.active[0] = static_cast<u8>(l0);
                o.active[1] = slice_type == 0 ? static_cast<u8>(l1) : u8{0};
            }
            if (!current) return HevcError::malformed;
            if (p.lists_modification && current > 1) {
                const u32 bits = hevc_ceil_log2(current);
                for (u32 list = 0; list < (slice_type == 0 ? 2u : 1u); ++list) {
                    const bool modified = b.bit();
                    if constexpr (Detail)
                        o.modified[list] = modified;
                    if (modified)
                        for (u32 i = 0; i < (list ? l1 : l0); ++i) {
                            const u32 entry = b.read(bits);
                            if (entry >= current) b.error = HevcError::malformed;
                            if constexpr (Detail)
                                o.list_entry[list][i] = static_cast<u8>(entry);
                        }
                }
            }
            if (slice_type == 0) {
                const bool mvd_l1_zero = b.bit();
                if constexpr (Detail)
                    o.mvd_l1_zero = mvd_l1_zero;
            }
            if (p.cabac_init) {
                const bool cabac_init = b.bit();
                if constexpr (Detail)
                    o.cabac_init = cabac_init;
            }
            bool from_l0 = true;
            if (temporal_mvp) {
                if (slice_type == 0) from_l0 = b.bit();
                const u32 list_size = from_l0 ? l0 : l1;
                if (list_size > 1) {
                    const u32 index = b.ue(list_size - 1);
                    if constexpr (Detail)
                        o.collocated_ref_idx = static_cast<u8>(index);
                }
            }
            if constexpr (Detail)
                o.collocated_from_l0 = from_l0;
            if ((p.weighted_pred && slice_type == 1) || (p.weighted_bipred && slice_type == 0)) {
                if constexpr (Detail)
                    weights<true>(b, &o, l0, l1, slice_type == 0);
                else weights<false>(b, nullptr, l0, l1, slice_type == 0);
            }
            const u32 merge_candidates = b.ue(4);
            if constexpr (Detail)
                o.five_minus_max_num_merge_cand = static_cast<u8>(merge_candidates);
        }
        const i32 qp_delta = b.se(-51, 51);
        const i32 qp = 26 + p.initial_qp_minus26 + qp_delta;
        if (qp < 0 || qp > 51) b.error = HevcError::malformed;
        if constexpr (Detail)
            o.qp_delta = static_cast<i8>(qp_delta);
        if (p.slice_chroma_offsets) {
            const i32 cb = b.se(-12, 12), cr = b.se(-12, 12);
            if (p.cb_qp_offset + cb < -12 || p.cb_qp_offset + cb > 12 || p.cr_qp_offset + cr < -12 ||
                p.cr_qp_offset + cr > 12)
                b.error = HevcError::malformed;
            if constexpr (Detail) {
                o.cb_qp_offset = static_cast<i8>(cb);
                o.cr_qp_offset = static_cast<i8>(cr);
            }
        }
        bool disabled = p.deblocking_disabled;
        i8 beta_offset_div2 = p.beta_offset_div2, tc_offset_div2 = p.tc_offset_div2;
        if (p.deblocking_override && b.bit()) {
            disabled = b.bit();
            if (!disabled) {
                beta_offset_div2 = static_cast<i8>(b.se(-6, 6));
                tc_offset_div2 = static_cast<i8>(b.se(-6, 6));
            }
        }
        bool across_slices = p.loop_filter_slices;
        if (p.loop_filter_slices && (sao_luma || sao_chroma || !disabled)) across_slices = b.bit();
        if constexpr (Detail) {
            o.deblocking_disabled = disabled;
            o.beta_offset_div2 = beta_offset_div2;
            o.tc_offset_div2 = tc_offset_div2;
            o.loop_filter_across_slices = across_slices;
        }
    }
    u32 entry_points = 0;
    if (p.tiles || p.entropy_sync) {
        const u32 entries = b.ue(4096);
        entry_points = entries;
        if (entries) {
            const u32 bits = b.ue(31) + 1;
            u64 offsets{};
            for (u32 i = 0; i < entries && b.error == HevcError::none; ++i)
                offsets += u64{b.read(bits)} + 1;
            if (offsets >= n.bytes.count) b.error = HevcError::malformed;
        }
    }
    if constexpr (Detail)
        o.entry_points = static_cast<u16>(entry_points);
    if (p.slice_header_extension) {
        const u32 bytes = b.ue(256);
        for (u32 i = 0; i < bytes; ++i) b.read(8);
    }
    if (!b.bit()) b.error = HevcError::malformed;
    while (b.remaining && b.error == HevcError::none)
        if (b.bit()) b.error = HevcError::malformed;
    if (b.error == HevcError::none && b.cursor >= b.source.count) b.error = HevcError::truncated;
    if (b.error != HevcError::none) return b.error;
    if constexpr (Detail) {
        const u32 escapes = escapes_in(b.source.data, b.cursor);
        o.escape_bytes = static_cast<u16>(escapes);
        o.data_byte_offset = 2u + b.position / 8u;
    }
    return HevcError::none;
}

} // namespace hevc_slice_header
} // namespace maicord
