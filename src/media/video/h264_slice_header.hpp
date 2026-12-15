#pragma once
#include "maicord/media/video/h264_slice_detail.hpp"
#include "h264_bits.hpp"

// The slice header syntax of H.264 7.3.3, written once. The picture parser (h264_parse_slice) keeps what the stream
// state machines compare in an H264Slice; the slice parameter parser (h264_parse_slice_detail, VA-API) keeps what a
// driver takes in an H264SliceDetail. Detail selects which of them the output is. Both read the same bits; each keeps
// the checks it always made (the picture parser also checks the picture-level fields).
namespace maicord {
namespace h264_slice_header {

template <bool Detail>
void list_changes(H264Bits* b, u32 max_frame_num, H264SliceDetail* d, u32 list) noexcept {
    if (!b->bit()) return;
    for (u32 count = 0; b->error == H264Error::none; ++count) {
        const u32 operation = b->ue(3);
        if (operation == 3) {
            if (!count) b->error = H264Error::malformed;
            return;
        }
        if (count == kH264MaximumListChanges - 1) {
            b->error = H264Error::unsupported;
            return;
        }
        const u32 value = b->ue(operation == 2 ? 15u : max_frame_num - 1u);
        if constexpr (Detail) {
            d->changes[list][count] = {static_cast<u8>(operation), value};
            d->change_count[list] = static_cast<u8>(count + 1);
        }
    }
}

// pred_weight_table() of one list. The detail's entries without a coded weight hold the default weight and offset 0.
template <bool Detail>
void weights(H264Bits* b, H264SliceDetail* d, u32 list, u32 count) noexcept {
    i16 luma_default = 0, chroma_default = 0;
    if constexpr (Detail) {
        luma_default = static_cast<i16>(1 << d->luma_log2_weight_denom);
        chroma_default = static_cast<i16>(1 << d->chroma_log2_weight_denom);
    }
    for (u32 i = 0; i < count && b->error == H264Error::none; ++i) {
        if constexpr (Detail) {
            d->luma_weight[list][i] = luma_default;
            d->luma_offset[list][i] = 0;
            d->chroma_weight[list][i][0] = d->chroma_weight[list][i][1] = chroma_default;
            d->chroma_offset[list][i][0] = d->chroma_offset[list][i][1] = 0;
        }
        if (b->bit()) {
            const i32 weight = b->se(-128, 127), offset = b->se(-128, 127);
            if constexpr (Detail) {
                d->luma_flag[list] = true;
                d->luma_weight[list][i] = static_cast<i16>(weight);
                d->luma_offset[list][i] = static_cast<i16>(offset);
            }
        }
        if (b->bit()) {
            if constexpr (Detail)
                d->chroma_flag[list] = true;
            for (u32 component = 0; component < 2; ++component) {
                const i32 weight = b->se(-128, 127), offset = b->se(-128, 127);
                if constexpr (Detail) {
                    d->chroma_weight[list][i][component] = static_cast<i16>(weight);
                    d->chroma_offset[list][i][component] = static_cast<i16>(offset);
                }
            }
        }
    }
}

// dec_ref_pic_marking(): the picture parser keeps the operations, the slice parameter parser only their length.
template <bool Detail>
void marking(H264Bits* b, u32 max_frame_num, bool idr, H264Slice* slice) noexcept {
    if (idr) {
        const bool discard_prior = b->bit(), long_term = b->bit();
        if constexpr (!Detail) {
            slice->discard_prior = discard_prior;
            slice->long_term = long_term;
        }
        return;
    }
    const bool adaptive = b->bit();
    if constexpr (!Detail)
        slice->adaptive_marking = adaptive;
    if (!adaptive) return;
    u32 operations = 0;
    while (b->error == H264Error::none) {
        H264Marking item{};
        item.operation = static_cast<u8>(b->ue(6));
        if (!item.operation) return;
        if (++operations > 32) {
            b->error = H264Error::unsupported;
            return;
        }
        if (item.operation == 1 || item.operation == 3)
            item.difference_minus1 = static_cast<u16>(b->ue(max_frame_num - 1u));
        if (item.operation == 2 || item.operation == 3 || item.operation == 6)
            item.long_term = static_cast<u8>(b->ue(15));
        if (item.operation == 4) item.long_term = static_cast<u8>(b->ue(16));
        if constexpr (!Detail)
            slice->marking[slice->marking_count++] = item;
    }
}

// The emulation prevention bytes among the first `bytes` of nal (the bytes the slice header takes in the stream).
inline u32 escape_bytes(ConstSlice<u8> nal, u32 bytes) noexcept {
    u32 escapes = 0, zeroes = 0;
    for (u32 i = 0; i < bytes && i < nal.count; ++i) {
        const u8 value = nal.data[i];
        if (zeroes >= 2 && value == 3) {
            ++escapes;
            zeroes = 0;
            continue;
        }
        zeroes = value ? 0u : zeroes + 1u;
    }
    return escapes;
}

// The output as the detail the helpers above fill (null for the picture parser) or as the picture parser's slice.
template <bool Detail, class Output>
constexpr H264SliceDetail* detail_of(Output* output) noexcept {
    if constexpr (Detail)
        return output;
    else return nullptr;
}
template <bool Detail, class Output>
constexpr H264Slice* slice_of(Output* output) noexcept {
    if constexpr (Detail)
        return nullptr;
    else return output;
}

// Only success writes output.
template <bool Detail, class Output>
H264Error parse(ConstSlice<u8> nal, const H264Sps& sps, const H264Pps& pps, Output* output) noexcept {
    if (nal.count < 2 || sps.id != pps.sps_id) return H264Error::invalid_input;
    const u8 nal_type = nal.data[0] & 31u;
    if (nal.data[0] & 0x80u) return H264Error::malformed;
    if (nal_type != 1 && nal_type != 5) return H264Error::unsupported;
    const bool idr = nal_type == 5;
    const u8 reference = (nal.data[0] >> 5u) & 3u;
    if (idr && !reference) return H264Error::malformed;
    H264Bits b{{nal.data + 1, nal.count - 1}};
    Output o{};
    if constexpr (!Detail) {
        o.reference = reference;
        o.idr = idr;
    }
    const u32 max_frame_num = 1u << sps.frame_num_bits;
    const u32 macroblocks = (sps.coded_width / 16u) * (sps.coded_height / 16u);
    o.first_mb = b.ue(macroblocks ? macroblocks - 1u : 0);
    const u32 type = b.ue(9);
    if (b.error != H264Error::none) return b.error;
    if (type % 5u > 2) return H264Error::unsupported;
    o.type = static_cast<H264SliceType>(type % 5u);
    if constexpr (!Detail)
        o.all_same_type = type >= 5;
    const u32 pps_id = b.ue(255);
    if constexpr (!Detail)
        o.pps_id = static_cast<u8>(pps_id);
    if (pps_id != pps.id) return H264Error::malformed;
    const u32 frame_num = b.read(sps.frame_num_bits);
    if constexpr (!Detail)
        o.frame_num = static_cast<u16>(frame_num);
    if (!sps.frame_only && b.bit()) return H264Error::unsupported;
    if constexpr (!Detail) {
        if (sps.mbaff && o.first_mb >= macroblocks / 2u) return H264Error::malformed;
    }
    if (idr) {
        if constexpr (!Detail) {
            if (o.type != H264SliceType::i || o.frame_num) return H264Error::malformed;
        }
        const u32 idr_id = b.ue(65'535);
        if constexpr (!Detail)
            o.idr_id = static_cast<u16>(idr_id);
    }
    if (sps.poc_type == 0) {
        const u32 poc_lsb = b.read(sps.poc_bits);
        if constexpr (!Detail)
            o.poc_lsb = static_cast<u16>(poc_lsb);
        if (pps.bottom_poc_present) {
            const i32 delta_bottom = b.se();
            if constexpr (!Detail)
                o.delta_bottom = delta_bottom;
        }
    } else if (sps.poc_type == 1 && !sps.delta_always_zero) {
        const i32 delta_poc0 = b.se();
        if constexpr (!Detail)
            o.delta_poc0 = delta_poc0;
        if (pps.bottom_poc_present) {
            const i32 delta_poc1 = b.se();
            if constexpr (!Detail)
                o.delta_poc1 = delta_poc1;
        }
    }
    if (pps.redundant_count && b.ue(127)) return H264Error::unsupported;
    const bool inter = o.type != H264SliceType::i;
    const bool bipred = o.type == H264SliceType::b;
    if (bipred) {
        const bool direct_spatial_mv_pred = b.bit(); // the picture parser leaves it in the compressed data
        if constexpr (Detail)
            o.direct_spatial_mv_pred = direct_spatial_mv_pred;
    }
    u8 active0 = 0, active1 = 0;
    if (inter) {
        active0 = pps.references_l0;
        active1 = bipred ? pps.references_l1 : 0;
        if (b.bit()) {
            active0 = static_cast<u8>(b.ue(15) + 1u);
            if (bipred) active1 = static_cast<u8>(b.ue(15) + 1u);
        }
        if (!active0 || active0 > 16 || (bipred && (!active1 || active1 > 16))) return H264Error::malformed;
        if constexpr (Detail) {
            o.active[0] = active0;
            o.active[1] = active1;
        } else {
            o.references_l0 = active0;
            o.references_l1 = active1;
        }
        list_changes<Detail>(&b, max_frame_num, detail_of<Detail>(&o), 0);
        if (bipred) list_changes<Detail>(&b, max_frame_num, detail_of<Detail>(&o), 1);
    }
    if ((o.type == H264SliceType::p && pps.weighted_pred) || (bipred && pps.weighted_bipred == 1)) {
        const u32 luma_denominator = b.ue(7), chroma_denominator = b.ue(7); // 4:2:0 only
        if constexpr (Detail) {
            o.weighted = true;
            o.luma_log2_weight_denom = static_cast<u8>(luma_denominator);
            o.chroma_log2_weight_denom = static_cast<u8>(chroma_denominator);
        }
        weights<Detail>(&b, detail_of<Detail>(&o), 0, active0);
        if (bipred) weights<Detail>(&b, detail_of<Detail>(&o), 1, active1);
    }
    if (reference) marking<Detail>(&b, max_frame_num, idr, slice_of<Detail>(&o));
    if (pps.cabac && inter) {
        const u32 cabac_init_idc = b.ue(2);
        if constexpr (Detail)
            o.cabac_init_idc = static_cast<u8>(cabac_init_idc);
    }
    const i32 qp = 26 + pps.initial_qp;
    const i32 qp_delta = b.se(-qp, 51 - qp);
    if constexpr (Detail)
        o.qp_delta = static_cast<i8>(qp_delta);
    if (pps.deblocking_control) {
        const u32 idc = b.ue(2);
        if constexpr (Detail)
            o.disable_deblocking_filter_idc = static_cast<u8>(idc);
        if (idc != 1) {
            const i32 alpha = b.se(-6, 6), beta = b.se(-6, 6);
            if constexpr (Detail) {
                o.alpha_c0_offset_div2 = static_cast<i8>(alpha);
                o.beta_offset_div2 = static_cast<i8>(beta);
            }
        }
    }
    // CABAC byte alignment belongs to slice_data, but checking it here avoids submitting a truncated header to a
    // driver. CAVLC remains bit-aligned.
    if (pps.cabac)
        while (b.remaining && b.error == H264Error::none)
            if (!b.bit()) b.error = H264Error::malformed;
    if (b.error != H264Error::none) return b.error;
    if (!b.remaining && b.offset == b.source.count) return H264Error::truncated;
    if constexpr (Detail)
        o.data_bit_offset = 8u + (b.offset - escape_bytes(b.source, b.offset)) * 8u - b.remaining;
    *output = o;
    return H264Error::none;
}

} // namespace h264_slice_header
} // namespace maicord
