// H.264 parsing: parameter sets, slice headers and configurations, picture order and references, and the Annex B
// stream decoder; the HEVC stream decoder runs in the same entry (hevc_stream_test.cpp).
#include "maicord/media/video/h264_parameters.hpp"
#include "maicord/media/video/h264_slice.hpp"
#include "maicord/core/memory.hpp"
#include "../../../src/media/video/h264_bits.hpp"
#include "maicord/core/win32_kernel.hpp"
#include "maicord/core/virtual_memory.hpp"
#include "../../support/test_output.hpp"
#include "maicord/media/video/h264_references.hpp"
#include "maicord/media/video/h264_output_queue.hpp"
#include "maicord/media/video/h264_stream.hpp"
#include "maicord/media/video/gpu_video_frame.hpp"
#include "../../support/h264_stream_fixture.hpp"

namespace maicord {
int hevc_stream_tests() noexcept;
namespace {

struct BitsWriter {
    u8 bytes[4'096]{};
    u32 count{};
    bool ok{true};
    void put(u32 value, u32 bits) noexcept {
        if (bits > 32 || count + bits > sizeof(bytes) * 8u) { ok = false; return; }
        for (u32 i = bits; i; --i, ++count)
            bytes[count / 8u] |= static_cast<u8>(((value >> (i - 1u)) & 1u) << (7u - count % 8u));
    }
    void ue(u64 value) noexcept {
        const u64 code = value + 1u;
        u32 length = 0;
        for (u64 n = code; n > 1; n >>= 1u) ++length;
        put(0, length); put(1, 1); put(static_cast<u32>(code), length);
    }
    void se(i32 value) noexcept {
        ue(value <= 0 ? static_cast<u64>(-static_cast<i64>(value) * 2) : static_cast<u64>(value) * 2u - 1u);
    }
    void end() noexcept { put(1, 1); if (count % 8u) put(0, 8u - count % 8u); }
};
struct NalWriter {
    u8 bytes[8'192]{};
    u32 count{};
    void encode(const BitsWriter& bits, u8 header) noexcept {
        count = 0;
        if (!bits.ok || bits.count % 8u) return;
        bytes[count++] = header;
        u32 zeroes = 0;
        for (u32 i = 0; i < bits.count / 8u; ++i) {
            const u8 byte = bits.bytes[i];
            if (zeroes == 2 && byte <= 3) { bytes[count++] = 3; zeroes = 0; }
            bytes[count++] = byte;
            zeroes = byte ? 0 : zeroes + 1u;
        }
    }
    ConstSlice<u8> view() const noexcept { return {bytes, count}; }
};

void make_sps(NalWriter* nal, bool high, bool matrix, bool custom,
              u32 poc, bool fields, bool vui, u32 reorder = 2, u32 buffering = 4) noexcept {
    BitsWriter b;
    b.put(high ? 100 : 66, 8); b.put(0, 8); b.put(31, 8); b.ue(3);
    if (high) {
        b.ue(1); b.ue(0); b.ue(0); b.put(0, 1); b.put(matrix, 1);
        if (matrix) for (u32 i = 0; i < 8; ++i) {
            b.put(custom && i == 0, 1);
            if (custom && i == 0) { b.se(56); b.se(-64); }
        }
    }
    b.ue(0); b.ue(poc);
    if (poc == 0) b.ue(2);
    if (poc == 1) { b.put(0, 1); b.se(-2); b.se(1); b.ue(3); b.se(-1); b.se(2); b.se(-3); }
    b.ue(4); b.put(0, 1); b.ue(4); b.ue(3);
    b.put(!fields, 1); if (fields) b.put(1, 1); b.put(1, 1);
    b.put(1, 1); b.ue(1); b.ue(2); b.ue(1); b.ue(3);
    b.put(vui, 1);
    if (vui) {
        b.put(1, 1); b.put(255, 8); b.put(297, 16); b.put(296, 16);
        b.put(0, 1); // no overscan
        b.put(1, 1); b.put(5, 3); b.put(1, 1); b.put(1, 1);
        b.put(1, 8); b.put(1, 8); b.put(1, 8);
        b.put(0, 1); b.put(1, 1); b.put(1'001, 32); b.put(60'000, 32); b.put(1, 1);
        b.put(0, 1); b.put(0, 1); b.put(0, 1); // no HRD/pic_struct
        b.put(1, 1); b.put(1, 1); b.ue(2); b.ue(1); b.ue(16); b.ue(16);
        b.ue(reorder); b.ue(buffering);
    }
    b.end(); nal->encode(b, 0x67);
}

void make_pps(NalWriter* nal, bool extension, bool matrix, u32 groups = 0) noexcept {
    BitsWriter b;
    b.ue(7); b.ue(3); b.put(1, 1); b.put(0, 1); b.ue(groups);
    b.ue(3); b.ue(1); b.put(1, 1); b.put(2, 2);
    b.se(-3); b.se(0); b.se(-2); b.put(1, 1); b.put(0, 1); b.put(0, 1);
    if (extension) { b.put(1, 1); b.put(matrix, 1); if (matrix) b.put(0, 8); b.se(3); }
    b.end(); nal->encode(b, 0x68);
}

void make_slice(NalWriter* nal, const H264Sps& sps, const H264Pps& pps, H264Slice slice,
                bool extra_marking = false) noexcept {
    BitsWriter b;
    b.ue(slice.first_mb); b.ue(static_cast<u32>(slice.type) + (slice.all_same_type ? 5u : 0u)); b.ue(pps.id);
    b.put(slice.frame_num, sps.frame_num_bits);
    if (!sps.frame_only) b.put(0, 1);
    if (slice.idr) b.ue(slice.idr_id);
    if (sps.poc_type == 0) { b.put(slice.poc_lsb, sps.poc_bits); if (pps.bottom_poc_present) b.se(slice.delta_bottom); }
    if (sps.poc_type == 1 && !sps.delta_always_zero) {
        b.se(slice.delta_poc0); if (pps.bottom_poc_present) b.se(slice.delta_poc1);
    }
    const bool inter = slice.type != H264SliceType::i, bipred = slice.type == H264SliceType::b;
    if (bipred) b.put(1, 1);
    if (inter) {
        b.put(1, 1); b.ue(1); if (bipred) b.ue(0); // override 2 / 1 references
        b.put(1, 1); b.ue(0); b.ue(0); b.ue(2); b.ue(0); b.ue(3);
        if (bipred) { b.put(1, 1); b.ue(1); b.ue(1); b.ue(3); }
    }
    if ((slice.type == H264SliceType::p && pps.weighted_pred) || (bipred && pps.weighted_bipred == 1)) {
        b.ue(7); b.ue(1);
        for (u32 i = 0; i < (bipred ? 3u : 2u); ++i) {
            b.put(1, 1); b.se(-128); b.se(127); b.put(1, 1);
            b.se(-128); b.se(127); b.se(126); b.se(-127);
        }
    }
    if (slice.reference) {
        if (slice.idr) { b.put(slice.discard_prior, 1); b.put(slice.long_term, 1); }
        else {
            b.put(slice.adaptive_marking, 1);
            if (slice.adaptive_marking) {
                for (u32 i = 0; i < slice.marking_count; ++i) {
                    const auto m = slice.marking[i]; b.ue(m.operation);
                    if (m.operation == 1 || m.operation == 3) b.ue(m.difference_minus1);
                    if (m.operation == 2 || m.operation == 3 || m.operation == 4 || m.operation == 6) b.ue(m.long_term);
                }
                if (extra_marking) { b.ue(1); b.ue(0); }
                b.ue(0);
            }
        }
    }
    if (pps.cabac && inter) b.ue(2);
    b.se(0);
    if (pps.deblocking_control) { b.ue(0); b.se(-6); b.se(6); }
    if (pps.cabac) while (b.count % 8u) b.put(1, 1);
    b.put(0xAB, 8); b.end(); // opaque slice data; parser must not read it.
    nal->encode(b, static_cast<u8>((slice.reference << 5u) | (slice.idr ? 5u : 1u)));
}

int slice_tests() noexcept {
    NalWriter nal;
    H264Sps sps{};
    sps.coded_width = 64; sps.coded_height = 64; sps.frame_num_bits = 4; sps.poc_bits = 4;
    sps.id = 3; sps.profile = 100;
    H264Pps pps{};
    pps.id = 7; pps.sps_id = 3; pps.references_l0 = pps.references_l1 = 4;
    pps.bottom_poc_present = true; pps.weighted_pred = true; pps.weighted_bipred = 1;
    pps.deblocking_control = true;
    H264Slice wanted{};
    wanted.pps_id = 7; wanted.frame_num = 3; wanted.poc_lsb = 6; wanted.delta_bottom = -2;
    wanted.delta_poc0 = -3; wanted.delta_poc1 = 2; wanted.all_same_type = true;
    auto* pages = static_cast<u8*>(pages_allocate(8'192));
    if (!pages) return 30;
    if (!pages_protect(pages + 4'096, 4'096, PageAccess::none)) { pages_release(pages); return 31; }
    bool ok = true;
    for (u32 mode = 0; mode < 72; ++mode) {
        wanted.type = static_cast<H264SliceType>(mode % 3);
        sps.poc_type = static_cast<u8>((mode / 3) % 3);
        pps.cabac = (mode / 9) % 2 != 0;
        sps.frame_only = (mode / 18) % 2 != 0; sps.mbaff = !sps.frame_only;
        wanted.reference = mode / 36 ? 3 : 0;
        wanted.adaptive_marking = wanted.reference != 0;
        wanted.marking_count = wanted.reference ? 6 : 0;
        for (u32 i = 0; i < 6; ++i) wanted.marking[i] = {0, 0, static_cast<u8>(i + 1)};
        make_slice(&nal, sps, pps, wanted);
        u8* input = pages + 4'096 - nal.count;
        copy_bytes(input, nal.bytes, nal.count);
        H264Slice actual{};
        u8 selected_id = 255;
        ok = ok && h264_slice_parameter_id({input, nal.count}, &selected_id) == H264Error::none && selected_id == 7;
        ok = ok && h264_parse_slice({input, nal.count}, sps, pps, &actual) == H264Error::none &&
            actual.type == wanted.type && actual.frame_num == wanted.frame_num && actual.reference == wanted.reference &&
            actual.pps_id == 7 && actual.all_same_type && actual.marking_count == wanted.marking_count &&
            (!actual.marking_count || bytes_equal(actual.marking, wanted.marking, 6 * sizeof(H264Marking))) &&
            (sps.poc_type != 0 || (actual.poc_lsb == 6 && actual.delta_bottom == -2)) &&
            (sps.poc_type != 1 || (actual.delta_poc0 == -3 && actual.delta_poc1 == 2)) &&
            h264_same_picture(actual, actual);
        if (wanted.type != H264SliceType::i) ok = ok && actual.references_l0 == 2;
        for (u32 count = 0; count < nal.count; ++count) {
            input = pages + 4'096 - count; copy_bytes(input, nal.bytes, count);
            H264Slice result = actual;
            const auto error = h264_parse_slice({input, count}, sps, pps, &result);
            // A slice header may be complete before the final payload byte.
            if (error != H264Error::none) ok = ok && bytes_equal(&actual, &result, sizeof(result));
        }
        for (u32 bit = 0; bit < nal.count * 8u; ++bit) {
            input = pages + 4'096 - nal.count; copy_bytes(input, nal.bytes, nal.count);
            input[bit / 8u] ^= static_cast<u8>(1u << (bit % 8u));
            H264Slice result = actual;
            const auto error = h264_parse_slice({input, nal.count}, sps, pps, &result);
            if (error != H264Error::none) ok = ok && bytes_equal(&actual, &result, sizeof(result));
            else ok = ok && result.marking_count <= 32 && result.references_l0 <= 16 && result.references_l1 <= 16;
        }
    }
    pages_release(pages);
    if (!ok) return 32;
    wanted = {}; wanted.type = H264SliceType::i; wanted.reference = 3; wanted.idr = true;
    wanted.idr_id = 65'535; wanted.discard_prior = true; wanted.long_term = true;
    make_slice(&nal, sps, pps, wanted);
    H264Slice result{};
    if (h264_parse_slice(nal.view(), sps, pps, &result) != H264Error::none ||
        !result.idr || !result.long_term || !result.discard_prior || result.idr_id != 65'535) return 33;
    H264Slice other = result; other.idr_id = 1;
    if (h264_same_picture(result, other)) return 34;
    wanted = {}; wanted.type = H264SliceType::i; wanted.reference = 3;
    wanted.frame_num = 3; wanted.adaptive_marking = true; wanted.marking_count = 32;
    for (auto& item : wanted.marking) item.operation = 1;
    make_slice(&nal, sps, pps, wanted);
    if (h264_parse_slice(nal.view(), sps, pps, &result) != H264Error::none || result.marking_count != 32) return 60;
    const auto saved = result;
    make_slice(&nal, sps, pps, wanted, true);
    if (h264_parse_slice(nal.view(), sps, pps, &result) != H264Error::unsupported ||
        !bytes_equal(&result, &saved, sizeof(result))) return 61;
    // Generic multi-slice access units: mixed I/P is legal unless slice_type
    // explicitly states that all slices share its type. No per-slice storage.
    u8 unit[512]{};
    auto append = [&](u32 offset) noexcept {
        unit[offset] = static_cast<u8>(nal.count >> 24u);
        unit[offset + 1] = static_cast<u8>(nal.count >> 16u);
        unit[offset + 2] = static_cast<u8>(nal.count >> 8u);
        unit[offset + 3] = static_cast<u8>(nal.count);
        copy_bytes(unit + offset + 4, nal.bytes, nal.count);
        return offset + 4 + nal.count;
    };
    wanted = {};
    wanted.type = H264SliceType::i;
    wanted.reference = 3;
    wanted.frame_num = 3;
    make_slice(&nal, sps, pps, wanted);
    u32 bytes = append(0);
    wanted.type = H264SliceType::p;
    wanted.first_mb = 1;
    make_slice(&nal, sps, pps, wanted);
    bytes = append(bytes);
    H264Picture picture{};
    if (h264_parse_picture({unit, bytes}, 4, sps, pps, &picture) != H264Error::none ||
        picture.slice_count != 2 || picture.all_intra || picture.bitstream_bytes != bytes - 2)
        return 67;
    const auto saved_picture = picture;
    const u32 picture_bytes = bytes;
    u8 saved_unit[512]{};
    copy_bytes(saved_unit, unit, picture_bytes);
    const auto restore_picture = [&]() noexcept {
        copy_bytes(unit, saved_unit, picture_bytes);
        bytes = picture_bytes;
    };
    bytes = append(bytes); // Repeated first_mb, not an additional valid slice.
    if (h264_parse_picture({unit, bytes}, 4, sps, pps, &picture) != H264Error::unsupported ||
        !bytes_equal(&picture, &saved_picture, sizeof(picture)))
        return 68;
    // A real sequence boundary can append a header-only type10 marker to
    // the last predictive picture, then begin the next sample with an IDR.
    // Terminal NALs must not inflate the DXVA slice or compressed budgets.
    const auto terminal = [&](u8 header, bool payload = false) noexcept {
        unit[bytes++] = 0;
        unit[bytes++] = 0;
        unit[bytes++] = 0;
        unit[bytes++] = payload ? 2 : 1;
        unit[bytes++] = header;
        if (payload) unit[bytes++] = 0x80;
    };
    constexpr u8 endings[] = {10, 11};
    for (const u8 ending : endings) {
        restore_picture();
        terminal(ending);
        if (h264_parse_picture({unit, bytes}, 4, sps, pps, &picture) != H264Error::none ||
            !bytes_equal(&picture, &saved_picture, sizeof(picture)))
            return 77;
        if (ending == 10) {
            terminal(11);
            if (h264_parse_picture({unit, bytes}, 4, sps, pps, &picture) != H264Error::none ||
                !bytes_equal(&picture, &saved_picture, sizeof(picture)))
                return 78;
        }
        bytes = 0;
        terminal(ending);
        if (h264_parse_picture({unit, bytes}, 4, sps, pps, &picture) != H264Error::malformed ||
            !bytes_equal(&picture, &saved_picture, sizeof(picture)))
            return 79;
        for (u32 malformed = 0; malformed < 3; ++malformed) {
            restore_picture();
            terminal(static_cast<u8>(ending | (malformed == 0   ? 0x20
                                               : malformed == 1 ? 0x80
                                                                : 0)),
                     malformed == 2);
            if (h264_parse_picture({unit, bytes}, 4, sps, pps, &picture) != H264Error::malformed ||
                !bytes_equal(&picture, &saved_picture, sizeof(picture)))
                return 80;
        }
        restore_picture();
        terminal(ending);
        terminal(ending);
        if (h264_parse_picture({unit, bytes}, 4, sps, pps, &picture) != H264Error::malformed ||
            !bytes_equal(&picture, &saved_picture, sizeof(picture)))
            return 81;
        restore_picture();
        terminal(ending);
        bytes = append(bytes);
        if (h264_parse_picture({unit, bytes}, 4, sps, pps, &picture) != H264Error::malformed ||
            !bytes_equal(&picture, &saved_picture, sizeof(picture)))
            return 82;
    }
    return 0;
}

int configuration_tests() noexcept {
    NalWriter sequence, picture;
    make_sps(&sequence, true, true, false, 0, false, true);
    make_pps(&picture, true, true);
    H264Sps expected_sps{};
    H264Pps expected_pps{};
    if (h264_parse_sps(sequence.view(), &expected_sps) != H264Error::none ||
        h264_parse_pps(picture.view(), expected_sps, &expected_pps) != H264Error::none)
        return 36;
    u8 avcc[512]{1, 100, 0, 31, 255, 225};
    u32 count = 6;
    avcc[count++] = static_cast<u8>(sequence.count >> 8u);
    avcc[count++] = static_cast<u8>(sequence.count);
    copy_bytes(avcc + count, sequence.bytes, sequence.count);
    count += sequence.count;
    avcc[count++] = 1;
    avcc[count++] = static_cast<u8>(picture.count >> 8u);
    avcc[count++] = static_cast<u8>(picture.count);
    copy_bytes(avcc + count, picture.bytes, picture.count); count += picture.count;
    auto* pages = static_cast<u8*>(pages_allocate(8'192));
    if (!pages) return 37;
    if (!pages_protect(pages + 4'096, 4'096, PageAccess::none)) { pages_release(pages); return 37; }
    bool ok = true;
    for (u32 bytes = 0; bytes <= count; ++bytes) {
        u8* input = pages + 4'096 - bytes; copy_bytes(input, avcc, bytes);
        H264Sps sps{}; H264Pps pps{};
        sps.id = 31; pps.id = 255;
        const auto saved_sps = sps; const auto saved_pps = pps;
        const auto error = h264_select_parameters({input, bytes}, 7, &sps, &pps);
        if (bytes == count) ok = ok && error == H264Error::none &&
            bytes_equal(&sps, &expected_sps, sizeof(sps)) && bytes_equal(&pps, &expected_pps, sizeof(pps));
        else ok = ok && error != H264Error::none && bytes_equal(&sps, &saved_sps, sizeof(sps)) &&
            bytes_equal(&pps, &saved_pps, sizeof(pps));
    }
    pages_release(pages);
    if (!ok) return 38;
    H264Sps sps{}; H264Pps pps{};
    if (h264_select_parameters({avcc, count}, 8, &sps, &pps) != H264Error::malformed) return 39;
    // Parameter repeats at initial and later IDRs must not become slices or
    // inflate DXVA compressed/slice budgets. No changed parameters are adopted.
    u8 repeated[2048]{};
    u32 repeated_count = 0;
    const auto append_repeat = [&](ConstSlice<u8> input) noexcept {
        if (input.count > sizeof(repeated) - repeated_count - 4) return false;
        repeated[repeated_count++] = static_cast<u8>(input.count >> 24);
        repeated[repeated_count++] = static_cast<u8>(input.count >> 16);
        repeated[repeated_count++] = static_cast<u8>(input.count >> 8);
        repeated[repeated_count++] = static_cast<u8>(input.count);
        copy_bytes(repeated + repeated_count, input.data, input.count);
        repeated_count += input.count;
        return true;
    };
    NalWriter idr;
    H264Slice wanted{};
    wanted.type = H264SliceType::i;
    wanted.reference = 3;
    wanted.idr = true;
    H264Picture accepted{};
    for (u16 gop = 0; gop < 2; ++gop) {
        wanted.idr_id = gop;
        make_slice(&idr, expected_sps, expected_pps, wanted);
        repeated_count = 0;
        if (!append_repeat(sequence.view()) || !append_repeat(picture.view()) ||
            !append_repeat(idr.view()) ||
            h264_parse_picture({repeated, repeated_count}, 4, expected_sps, expected_pps, &accepted,
                               {avcc, count}) != H264Error::none ||
            accepted.slice_count != 1 || accepted.bitstream_bytes != idr.count + 3 ||
            accepted.first.idr_id != gop)
            return 69;
    }
    const auto accepted_saved = accepted;
    if (h264_parse_picture({repeated, repeated_count}, 4, expected_sps, expected_pps, &accepted) !=
            H264Error::unsupported ||
        !bytes_equal(&accepted, &accepted_saved, sizeof(accepted)))
        return 70;
    NalWriter changed;
    make_sps(&changed, true, true, false, 0, false, true, 1, 4);
    repeated_count = 0;
    if (!append_repeat(changed.view()) || !append_repeat(idr.view()) ||
        h264_parse_picture({repeated, repeated_count}, 4, expected_sps, expected_pps, &accepted,
                           {avcc, count}) != H264Error::unsupported ||
        !bytes_equal(&accepted, &accepted_saved, sizeof(accepted)))
        return 71;
    make_pps(&changed, true, false);
    repeated_count = 0;
    if (!append_repeat(changed.view()) || !append_repeat(idr.view()) ||
        h264_parse_picture({repeated, repeated_count}, 4, expected_sps, expected_pps, &accepted,
                           {avcc, count}) != H264Error::unsupported ||
        !bytes_equal(&accepted, &accepted_saved, sizeof(accepted)))
        return 72;
    constexpr u8 parameter_types[]{0x67, 0x68};
    for (const u8 parameter_type : parameter_types) {
        repeated_count = 0;
        // Public parameter parsers require a header plus RBSP byte; this
        // header-only source is invalid_input, not a changed configuration.
        const u8 truncated[]{parameter_type};
        if (!append_repeat({truncated, 1}) || !append_repeat(idr.view())) return 73;
        const auto error = h264_parse_picture({repeated, repeated_count}, 4, expected_sps, expected_pps,
                                              &accepted, {avcc, count});
        if (error != H264Error::invalid_input || !bytes_equal(&accepted, &accepted_saved, sizeof(accepted)))
            return 74;
    }
    repeated_count = 0;
    if (!append_repeat(sequence.view()) || !append_repeat(idr.view())) return 75;
    repeated[4] |= 0x80; // Forbidden NAL header bit, not a changed configuration.
    if (h264_parse_picture({repeated, repeated_count}, 4, expected_sps, expected_pps, &accepted,
                           {avcc, count}) != H264Error::malformed ||
        !bytes_equal(&accepted, &accepted_saved, sizeof(accepted)))
        return 76;
    return 0;
}

int run() noexcept {
    // Independent bit writer: full unsigned/signed boundary values and EPBs.
    BitsWriter b;
    constexpr u32 unsigned_values[] = {0, 1, 2, 31, 32, 65'535, 0xFFFF'FFFFu};
    constexpr i32 signed_values[] = {0, 1, -1, 127, -128, 2'147'483'647, (-2'147'483'647 - 1)};
    for (u32 n : unsigned_values) b.ue(n);
    for (i32 n : signed_values) b.se(n);
    b.put(0, 32);
    b.put(1, 32);
    b.end();
    NalWriter nal;
    nal.encode(b, 0x67);
    H264Bits reader{{nal.bytes + 1, nal.count - 1}};
    for (u32 n : unsigned_values) if (reader.ue() != n) return 1;
    for (i32 n : signed_values) if (reader.se() != n) return 2;
    if (reader.read(32) || reader.read(32) != 1 || !reader.finish()) return 3;
    constexpr u8 bad_epb[] = {0,0,3,4};
    H264Bits bad{{bad_epb, sizeof(bad_epb)}};
    bad.read(24); if (bad.error != H264Error::malformed) return 4;
    constexpr u8 missing_epb[] = {0,0,1};
    bad = {{missing_epb, sizeof(missing_epb)}};
    bad.read(24); if (bad.error != H264Error::malformed) return 5;
    constexpr u8 dangling_epb[] = {0,0,3};
    bad = {{dangling_epb, sizeof(dangling_epb)}};
    bad.read(24); if (bad.error != H264Error::truncated) return 6;

    H264Sps sps{};
    constexpr bool field_modes[] = {false, true};
    for (u32 poc = 0; poc < 3; ++poc) for (bool fields : field_modes) {
        make_sps(&nal, false, false, false, poc, fields, true);
        if (h264_parse_sps(nal.view(), &sps) != H264Error::none ||
            sps.id != 3 || sps.width != 74 || sps.height != (fields ? 112u : 56u) ||
            sps.coded_width != 80 || sps.coded_height != (fields ? 128u : 64u) ||
            sps.crop_x != 2 || sps.crop_y != (fields ? 4u : 2u) ||
            sps.sar_width != 297 || sps.sar_height != 296 || !sps.full_range ||
            sps.matrix != 1 || sps.units_in_tick != 1'001 || sps.time_scale != 60'000 ||
            sps.max_references != 4 || sps.max_reorder != 2 || sps.frame_num_bits != 4 ||
            sps.poc_type != poc || (poc == 1 && sps.cycle_delta != -2)) return 10;
    }
    make_sps(&nal, true, true, true, 0, false, false);
    if (h264_parse_sps(nal.view(), &sps) != H264Error::none) return 11;
    for (u32 i = 0; i < 16; ++i) if (sps.scaling.list4x4[0][i] != 64 || sps.scaling.list4x4[1][i] != 64) return 12;
    if (sps.scaling.list4x4[3][0] != 10 || sps.scaling.list8x8[0][63] != 42) return 13;
    H264Pps pps{};
    NalWriter pps_nal;
    make_pps(&pps_nal, true, true);
    if (h264_parse_pps(pps_nal.view(), sps, &pps) != H264Error::none ||
        pps.id != 7 || pps.sps_id != 3 || !pps.cabac || !pps.transform_8x8 ||
        pps.initial_qp != -3 || pps.chroma_qp != -2 || pps.second_chroma_qp != 3 ||
        pps.references_l0 != 4 || pps.references_l1 != 2 ||
        !bytes_equal(&sps.scaling, &pps.scaling, sizeof(pps.scaling))) return 14;
    make_pps(&pps_nal, false, false, 1);
    if (h264_parse_pps(pps_nal.view(), sps, &pps) != H264Error::unsupported) return 15;

    // Every truncated SPS/PPS leaves caller state unchanged, with the source
    // ending directly at an inaccessible page (no implicit decoder padding).
    make_pps(&pps_nal, true, true);
    auto* pages = static_cast<u8*>(pages_allocate(8'192));
    if (!pages) return 16;
    if (!pages_protect(pages + 4'096, 4'096, PageAccess::none)) { pages_release(pages); return 17; }
    bool guarded_ok = true;
    const H264Sps saved = sps;
    for (u32 count = 0; count < nal.count; ++count) {
        copy_bytes(pages + 4'096 - count, nal.bytes, count);
        guarded_ok = guarded_ok && h264_parse_sps({pages + 4'096 - count, count}, &sps) != H264Error::none &&
            bytes_equal(&saved, &sps, sizeof(sps));
    }
    const H264Pps saved_pps = pps;
    for (u32 count = 0; count < pps_nal.count; ++count) {
        copy_bytes(pages + 4'096 - count, pps_nal.bytes, count);
        guarded_ok = guarded_ok && h264_parse_pps({pages + 4'096 - count, count}, sps, &pps) != H264Error::none &&
            bytes_equal(&saved_pps, &pps, sizeof(pps));
    }
    // Also exercise complete and single-bit-mutated syntax at the guard page.
    // Mutations may describe valid streams; only errors must be transactional.
    for (u32 i = 0; i <= nal.count * 8u; ++i) {
        u8* input = pages + 4'096 - nal.count;
        copy_bytes(input, nal.bytes, nal.count);
        if (i < nal.count * 8u) input[i / 8u] ^= static_cast<u8>(1u << (i % 8u));
        H264Sps result = saved;
        const auto error = h264_parse_sps({input, nal.count}, &result);
        if (error == H264Error::none) {
            guarded_ok = guarded_ok && result.width && result.height && result.id < 32 &&
                result.crop_x + result.width <= result.coded_width &&
                result.crop_y + result.height <= result.coded_height && result.max_references <= 16;
        } else guarded_ok = guarded_ok && bytes_equal(&saved, &result, sizeof(result));
        if (i == nal.count * 8u) guarded_ok = guarded_ok && error == H264Error::none;
    }
    for (u32 i = 0; i <= pps_nal.count * 8u; ++i) {
        u8* input = pages + 4'096 - pps_nal.count;
        copy_bytes(input, pps_nal.bytes, pps_nal.count);
        if (i < pps_nal.count * 8u) input[i / 8u] ^= static_cast<u8>(1u << (i % 8u));
        H264Pps result = saved_pps;
        const auto error = h264_parse_pps({input, pps_nal.count}, saved, &result);
        if (error == H264Error::none) {
            guarded_ok = guarded_ok && result.sps_id == saved.id && result.references_l0 &&
                result.references_l0 <= 32 && result.references_l1 && result.references_l1 <= 32;
        } else guarded_ok = guarded_ok && bytes_equal(&saved_pps, &result, sizeof(result));
        if (i == pps_nal.count * 8u) guarded_ok = guarded_ok && error == H264Error::none;
    }
    pages_release(pages);
    if (!guarded_ok) return 18;
    make_sps(&nal, false, false, false, 0, false, true, 5, 4);
    if (h264_parse_sps(nal.view(), &sps) != H264Error::malformed) return 19;

    // Length parsing is transactional; malformed/truncated input cannot advance.
    constexpr u8 access_unit[] = {0,0,0,2,0x65,0x88,0,0,0,1,0x09};
    H264NalCursor cursor{{access_unit, sizeof(access_unit)}, 0, 4};
    const H264Nal first = h264_next_nal(&cursor), second = h264_next_nal(&cursor);
    if (first.error != H264Error::none || first.type != 5 || first.reference != 3 ||
        first.bytes.data != access_unit + 4 || second.type != 9 ||
        h264_next_nal(&cursor).error != H264Error::end) return 20;
    cursor = {{access_unit, 5}, 0, 4};
    if (h264_next_nal(&cursor).error != H264Error::truncated || cursor.offset) return 21;
    cursor.length_bytes = 3;
    if (h264_next_nal(&cursor).error != H264Error::invalid_input || cursor.offset) return 22;
    constexpr u8 lengths[] = {1,2,4};
    for (u8 length : lengths) {
        u8 sample[6]{};
        sample[length - 1u] = 2; sample[length] = 0x65; sample[length + 1u] = 0x88;
        cursor = {{sample, static_cast<u32>(length) + 2u}, 0, length};
        if (h264_next_nal(&cursor).error != H264Error::none ||
            h264_next_nal(&cursor).error != H264Error::end) return 23;
        cursor.offset = 0; sample[length - 1u] = 0;
        if (h264_next_nal(&cursor).error != H264Error::malformed || cursor.offset) return 24;
        sample[length - 1u] = 2; sample[length] |= 0x80u;
        if (h264_next_nal(&cursor).error != H264Error::malformed || cursor.offset) return 25;
    }
    return 0;
}

} // namespace

namespace {
H264Sps parameters(u8 type = 0) noexcept {
    H264Sps s{};
    s.frame_num_bits = 4; s.poc_bits = 4; s.poc_type = type; s.max_references = 4;
    s.frame_only = true;
    return s;
}
H264Slice picture(u16 frame, u16 lsb, bool reference = true) noexcept {
    H264Slice p{};
    p.frame_num = frame; p.poc_lsb = lsb; p.reference = reference ? 3 : 0;
    p.type = reference ? H264SliceType::p : H264SliceType::b;
    return p;
}
H264Slice idr() noexcept { H264Slice p = picture(0, 0); p.idr = true; p.type = H264SliceType::i; return p; }
bool accept(H264PocState* state, const H264Sps& sps, const H264Slice& slice, i32 top, i32 bottom) noexcept {
    H264PictureOrder order{};
    return h264_picture_order(*state, sps, slice, &order) == H264Error::none &&
        order.top == top && order.bottom == bottom &&
        h264_picture_order_commit(state, slice, &order) == H264Error::none;
}
bool reference_accept(H264ReferenceState* state, const H264Sps& sps, const H264Slice& slice, u8 surface) noexcept {
    H264ReferencePlan plan{};
    if (h264_reference_plan(*state, sps, slice, surface, &plan) != H264Error::none) return false;
    *state = plan.after; return true;
}
}

int h264_state_tests() noexcept {
    H264Sps sps = parameters();
    H264PocState state{};
    // Decode order I0 P6 B2 B4 P12 B8 B10 P18 (POC LSB wrap).
    if (!accept(&state, sps, idr(), 0, 0) ||
        !accept(&state, sps, picture(1, 6), 6, 6) ||
        !accept(&state, sps, picture(2, 2, false), 2, 2) ||
        !accept(&state, sps, picture(2, 4, false), 4, 4) ||
        !accept(&state, sps, picture(2, 12), 12, 12) ||
        !accept(&state, sps, picture(3, 8, false), 8, 8) ||
        !accept(&state, sps, picture(3, 10, false), 10, 10) ||
        !accept(&state, sps, picture(3, 2), 18, 18)) return 40;
    // Exactly half the modulus wraps in the decreasing direction only.
    state = {0, 8, 0, 1, true};
    if (!accept(&state, sps, picture(2, 0), 16, 16)) return 41;
    state = {0, 0, 0, 1, true};
    if (!accept(&state, sps, picture(2, 8), 8, 8)) return 42;
    state = {};
    sps = parameters(1); sps.cycle_count = 2; sps.cycle_offsets[0] = 2;
    sps.cycle_offsets[1] = 3; sps.cycle_delta = 5; sps.offset_non_reference = -1;
    sps.offset_top_to_bottom = 1;
    if (!accept(&state, sps, idr(), 0, 1) || !accept(&state, sps, picture(1, 0), 2, 3) ||
        !accept(&state, sps, picture(2, 0, false), 1, 2) ||
        !accept(&state, sps, picture(2, 0), 5, 6)) return 43;
    state = {0, 0, 0, 15, true};
    if (!accept(&state, sps, picture(0, 0), 40, 41)) return 44;
    state = {}; sps = parameters(2);
    if (!accept(&state, sps, idr(), 0, 0) || !accept(&state, sps, picture(1, 0), 2, 2) ||
        !accept(&state, sps, picture(2, 0, false), 3, 3)) return 45;
    state = {0, 0, 0, 15, true};
    if (!accept(&state, sps, picture(0, 0), 32, 32)) return 46;

    // MMCO5 renumbers the retained picture and the following frame history.
    sps = parameters(); state = {0, 6, 0, 3, true};
    H264Slice reset = picture(4, 8); reset.delta_bottom = -2;
    reset.adaptive_marking = true; reset.marking_count = 1; reset.marking[0].operation = 5;
    H264PictureOrder order{};
    if (h264_picture_order(state, sps, reset, &order) != H264Error::none || order.top != 8 || order.bottom != 6 ||
        h264_picture_order_commit(&state, reset, &order) != H264Error::none ||
        order.top != 2 || order.bottom || state.frame_num || state.frame_offset || state.reference_lsb != 2 ||
        !accept(&state, sps, picture(1, 4), 4, 4)) return 47;
    // Arithmetic failure must not mutate output or history.
    const H264PocState saved = state;
    H264PictureOrder sentinel{1,2,3,4}; order = sentinel;
    H264Slice overflow = picture(2, 6); overflow.delta_bottom = 2'147'483'647;
    if (h264_picture_order(state, sps, overflow, &order) != H264Error::malformed ||
        !bytes_equal(&sentinel, &order, sizeof(order)) || !bytes_equal(&saved, &state, sizeof(state))) return 48;
    state = {2'147'483'640, 12, 0, 3, true};
    if (h264_picture_order(state, sps, picture(4, 0), &order) != H264Error::malformed) return 49;

    H264ReferenceState refs{};
    sps = parameters(2); sps.max_references = 2;
    if (!reference_accept(&refs, sps, idr(), 0) ||
        !reference_accept(&refs, sps, picture(1, 0), 1) ||
        !reference_accept(&refs, sps, picture(2, 0, false), 2) || refs.count != 2 ||
        !reference_accept(&refs, sps, picture(2, 0), 2) || refs.count != 2 ||
        refs.pictures[0].frame_num != 1 || refs.pictures[1].frame_num != 2) return 50;
    // Long-term conversion/removal and replacement; all six MMCO operations.
    H264Slice adaptive = picture(3, 0); adaptive.adaptive_marking = true;
    adaptive.marking_count = 3;
    adaptive.marking[0] = {0, 2, 4}; // allow indices 0..1
    adaptive.marking[1] = {1, 0, 1}; // remove frame 1
    adaptive.marking[2] = {0, 1, 3}; // frame 2 -> long index 1
    if (!reference_accept(&refs, sps, adaptive, 0) || !refs.pictures[0].long_term() ||
        refs.pictures[0].long_term_index != 1) return 51;
    adaptive = picture(4, 0); adaptive.adaptive_marking = true; adaptive.marking_count = 2;
    adaptive.marking[0] = {0, 1, 2}; // remove long index 1
    adaptive.marking[1] = {0, 0, 6}; // current -> long index 0
    if (!reference_accept(&refs, sps, adaptive, 1) || refs.count != 2 ||
        !refs.pictures[1].long_term() || refs.pictures[1].long_term_index != 0) return 52;
    adaptive = picture(5, 0); adaptive.adaptive_marking = true; adaptive.marking_count = 1;
    adaptive.marking[0] = {0, 0, 5};
    if (!reference_accept(&refs, sps, adaptive, 2) || refs.count != 1 || refs.poc.frame_num ||
        refs.pictures[0].frame_num || refs.max_long_term_plus1 ||
        !reference_accept(&refs, sps, picture(1, 0), 0)) return 53;
    const auto saved_refs = refs;
    H264ReferencePlan plan{}, saved_plan{};
    plan.after.count = saved_plan.after.count = 13;
    if (h264_reference_plan(refs, sps, picture(4, 0), 1, &plan) != H264Error::malformed ||
        !bytes_equal(&plan, &saved_plan, sizeof(plan)) || !bytes_equal(&refs, &saved_refs, sizeof(refs))) return 54;
    sps.gaps = true;
    if (h264_reference_plan(refs, sps, picture(4, 0), 1, &plan) != H264Error::unsupported) return 56;
    sps.gaps = false;
    // A bounded sliding window across several frame_num wraps, reusing only
    // surfaces no longer referenced. This does not test display leases.
    refs = {};
    if (!reference_accept(&refs, sps, idr(), 0)) return 57;
    for (u32 n = 1; n < 100; ++n) {
        if (!reference_accept(&refs, sps, picture(static_cast<u16>(n % 16), 0), static_cast<u8>(n % 3)) ||
            refs.count != 2 || refs.pictures[1].top != static_cast<i32>(n * 2)) return 58;
    }
    // A new IDR discards references and may reuse a reference surface only
    // because the old picture is no longer an input to this decode.
    H264Slice start = idr(); start.long_term = true; start.discard_prior = true;
    if (h264_reference_plan(refs, sps, start, refs.pictures[0].surface, &plan) != H264Error::none ||
        !plan.discard_prior || !plan.reset || plan.after.count != 1 ||
        !plan.after.pictures[0].long_term() || plan.after.max_long_term_plus1 != 1) return 59;
    // MMCO3 replaces an earlier array entry: erasing the previous long-term
    // owner must not shift the selected short-term index onto another picture.
    refs = {}; sps.max_references = 4;
    if (!reference_accept(&refs, sps, start, 0) ||
        !reference_accept(&refs, sps, picture(1, 0), 1) ||
        !reference_accept(&refs, sps, picture(2, 0), 2)) return 62;
    adaptive = picture(3, 0); adaptive.adaptive_marking = true; adaptive.marking_count = 1;
    adaptive.marking[0] = {0,0,3};
    if (!reference_accept(&refs, sps, adaptive, 3) || refs.count != 3 ||
        refs.pictures[0].frame_num != 1 || refs.pictures[1].frame_num != 2 ||
        refs.pictures[1].surface != 2 || !refs.pictures[1].long_term()) return 63;
    adaptive = picture(4, 0); adaptive.adaptive_marking = true; adaptive.marking_count = 1;
    adaptive.marking[0] = {0,0,6};
    if (!reference_accept(&refs, sps, adaptive, 0) || refs.count != 3 ||
        refs.pictures[2].frame_num != 4 || !refs.pictures[2].long_term()) return 64;
    adaptive = picture(5, 0); adaptive.adaptive_marking = true; adaptive.marking_count = 1;
    adaptive.marking[0] = {0,0,4};
    if (!reference_accept(&refs, sps, adaptive, 2) || refs.count != 3 || refs.max_long_term_plus1) return 65;
    for (u32 i = 0; i < refs.count; ++i) if (refs.pictures[i].long_term()) return 66;
    H264OutputQueue queue{};
    if (queue.leased != 255 || h264_free_surface(queue, 5, 4) != 1 ||
        !h264_output_push(&queue, {600, 6, 0, 800}) || !h264_output_push(&queue, {200, 2, 1, -200}) ||
        !h264_output_push(&queue, {400, 4, 2, 350}) || !h264_output_ready(queue, 0, 2, 4)) return 70;
    H264Output displayed{};
    if (!h264_output_pop(&queue, &displayed) || displayed.poc != 2 || displayed.duration_us != 200 ||
        displayed.surface != 1 || displayed.presentation_time_us != -200 || h264_free_surface(queue, 0, 4) != 3 ||
        h264_output_pop(&queue, &displayed) || h264_output_push(&queue, {100, 1, 1})) return 71;
    queue.leased = 255; // The renderer enqueued its copy before releasing.
    if (h264_free_surface(queue, 0, 4) != 1 || h264_free_surface(queue, 2, 4) != 3 ||
        h264_output_ready(queue, 0, 2, 4) || !h264_output_ready(queue, 8, 2, 2)) return 72;
    if (!h264_output_pop(&queue, &displayed) || displayed.poc != 4 || displayed.surface != 2 || displayed.presentation_time_us != 350) return 73;
    queue.leased = 255;
    if (!h264_output_pop(&queue, &displayed) || displayed.poc != 6 || displayed.presentation_time_us != 800 || queue.count ||
        h264_free_surface(queue, 0, 1) != 255) return 74; // Last output is still leased.
    queue = {};
    for (u8 i = 0; i < 17; ++i) if (!h264_output_push(&queue, {1, 16 - i, i})) return 75;
    const auto saved_queue = queue;
    if (h264_output_push(&queue, {1, 18, 17}) || !bytes_equal(&queue, &saved_queue, sizeof(queue)) ||
        !h264_output_ready(queue, 0, 16, 16)) return 76;
    for (i32 i = 0; i < 17; ++i) {
        if (!h264_output_pop(&queue, &displayed) || displayed.poc != i) return 77;
        queue.leased = 255;
    }
    return 0;
}

namespace {
using namespace h264_fixture;

u8 g_bits[64 * 1024];
u8 g_stream[128 * 1024];
H264StreamState g_state{};
H264StreamPicture g_picture;

struct Writer {
    Bits bits{g_bits, sizeof(g_bits), 0, true};
    Output out{g_stream, sizeof(g_stream), 0, true};
    void clear() noexcept { out.count = 0; out.ok = true; }
    ConstSlice<u8> view() const noexcept { return {out.data, out.count}; }
};

bool nal_is(const H264Nal& nal, u8 type, const u8* bytes, u32 count) noexcept {
    return nal.error == H264Error::none && nal.type == type && nal.bytes.count == count &&
           bytes_equal(nal.bytes.data, bytes, count);
}

int annexb_tests() noexcept {
    constexpr u8 mixed[] = {0, 0, 0, 1, 0x67, 1, 2, 0, 0, 1, 0x68, 0, 0, 3, 1, 0, 0,
                            0, 0, 0, 1, 0,    0, 1, 0x65, 9, 0, 0};
    H264AnnexBCursor cursor{{mixed, sizeof(mixed)}, 0};
    constexpr u8 sps[] = {0x67, 1, 2}, pps[] = {0x68, 0, 0, 3, 1}, idr[] = {0x65, 9};
    if (!nal_is(h264_annexb_next(&cursor), 7, sps, 3)) return 100;
    if (!nal_is(h264_annexb_next(&cursor), 8, pps, 5)) return 101; // escape kept, trailing zeros dropped
    const auto slice = h264_annexb_next(&cursor);                     // empty NAL skipped
    if (!nal_is(slice, 5, idr, 2) || slice.reference != 3) return 102;
    if (h264_annexb_next(&cursor).error != H264Error::end || h264_annexb_next(&cursor).error != H264Error::end)
        return 103;
    constexpr u8 garbage[] = {0xAA, 0, 0, 1, 0x41, 7};
    cursor = {{garbage, sizeof(garbage)}, 0};
    constexpr u8 p[] = {0x41, 7};
    if (h264_annexb_next(&cursor).error != H264Error::malformed || !nal_is(h264_annexb_next(&cursor), 1, p, 2) ||
        h264_annexb_next(&cursor).error != H264Error::end)
        return 104;
    constexpr u8 forbidden[] = {0, 0, 1, 0xE5, 1, 0, 0, 1, 0x41, 2};
    cursor = {{forbidden, sizeof(forbidden)}, 0};
    const auto bad = h264_annexb_next(&cursor);
    constexpr u8 p2[] = {0x41, 2};
    if (bad.error != H264Error::malformed || bad.type != 5 || !nal_is(h264_annexb_next(&cursor), 1, p2, 2))
        return 105;
    constexpr u8 none[] = {1, 2, 3}, zeros[] = {0, 0, 0, 0};
    cursor = {{none, sizeof(none)}, 0};
    if (h264_annexb_next(&cursor).error != H264Error::malformed || h264_annexb_next(&cursor).error != H264Error::end)
        return 106;
    cursor = {{zeros, sizeof(zeros)}, 0};
    if (h264_annexb_next(&cursor).error != H264Error::end) return 107;
    cursor = {{nullptr, 0}, 0};
    if (h264_annexb_next(&cursor).error != H264Error::end) return 108;
    // A start code split across the end of input yields no phantom NAL.
    constexpr u8 tail[] = {0, 0, 1, 0x41, 5, 0, 0};
    cursor = {{tail, sizeof(tail)}, 0};
    constexpr u8 p3[] = {0x41, 5};
    if (!nal_is(h264_annexb_next(&cursor), 1, p3, 2) || h264_annexb_next(&cursor).error != H264Error::end) return 110;
    // h264_annexb_zeros at every place of a long buffer, so the pattern falls in each lane of a 32-byte step, across
    // two steps and in the tail.
    u8 scan[128];
    for (u32 at = 0; at + 2 < sizeof(scan); ++at)
        for (u8 third = 0; third < 3; ++third) {
            for (u8& value : scan) value = 0x41;
            scan[at] = scan[at + 1] = 0;
            scan[at + 2] = third;
            const u32 expected = third <= 1 ? at : sizeof(scan);
            // The pattern needs all three bytes below count, and a search that starts after it finds nothing.
            if (h264_annexb_zeros(scan, 0, sizeof(scan)) != expected ||
                h264_annexb_zeros(scan, 0, at + 3) != (third <= 1 ? at : at + 3) ||
                h264_annexb_zeros(scan, 0, at + 2) != at + 2 ||
                h264_annexb_zeros(scan, at + 1, sizeof(scan)) != sizeof(scan))
                return 111;
        }
    return 0;
}

// Stores every SPS/PPS of a generated buffer.
void store_all(H264ParameterSets* sets, ConstSlice<u8> bytes) noexcept {
    H264AnnexBCursor cursor{bytes, 0};
    for (auto nal = h264_annexb_next(&cursor); nal.error != H264Error::end; nal = h264_annexb_next(&cursor))
        if (nal.error == H264Error::none && (nal.type == 7 || nal.type == 8)) h264_parameter_sets_store(sets, nal.bytes);
}

int parameter_tests() noexcept {
    Writer w;
    auto* sets = &g_state.sets;
    *sets = {};
    H264Sps sps{};
    H264Pps pps{};
    const Sps base{0, 66, 2, 2, 2, 1, false, 0, 0, 0};
    write_sps(&w.out, &w.bits, base);
    write_pps(&w.out, &w.bits, {0, 0});
    store_all(sets, w.view());
    if (h264_parameter_sets_resolve(*sets, 0, &sps, &pps) != H264Error::none || sps.coded_width != 32 || pps.id)
        return 120;
    // New PPS id for a not-yet-seen SPS id, then that SPS arrives.
    w.clear();
    write_pps(&w.out, &w.bits, {5, 1});
    store_all(sets, w.view());
    if (h264_parameter_sets_resolve(*sets, 5, &sps, &pps) == H264Error::none) return 121;
    w.clear();
    write_sps(&w.out, &w.bits, {1, 100, 4, 2, 0, 2, true, 0, 0, 40});
    store_all(sets, w.view());
    if (h264_parameter_sets_resolve(*sets, 5, &sps, &pps) != H264Error::none || sps.coded_width != 64 ||
        sps.profile != 100 || pps.sps_id != 1 || !sps.restriction || sps.max_reorder)
        return 122;
    // Same id, changed content: the replacement wins; PPS 0 is reparsed against it.
    w.clear();
    write_sps(&w.out, &w.bits, {0, 66, 3, 3, 2, 1, false, 0, 0, 0});
    store_all(sets, w.view());
    if (h264_parameter_sets_resolve(*sets, 0, &sps, &pps) != H264Error::none || sps.coded_width != 48) return 123;
    H264Sps cropped = sps;
    cropped.crop_y = 2; cropped.height -= 2; cropped.matrix = 1;
    if (!h264_sps_decode_compatible(sps, cropped)) return 124;
    cropped.max_references = 4;
    if (h264_sps_decode_compatible(sps, cropped)) return 125;
    // Twenty-one PPS ids through sixteen slots: the oldest are evicted.
    w.clear();
    for (u8 id = 10; id <= 30; ++id) write_pps(&w.out, &w.bits, {id, 0});
    store_all(sets, w.view());
    if (h264_parameter_sets_resolve(*sets, 30, &sps, &pps) != H264Error::none || pps.id != 30 ||
        h264_parameter_sets_resolve(*sets, 15, &sps, &pps) != H264Error::none ||
        h264_parameter_sets_resolve(*sets, 0, &sps, &pps) == H264Error::none ||
        h264_parameter_sets_resolve(*sets, 10, &sps, &pps) == H264Error::none)
        return 126;
    // A malformed replacement invalidates the id instead of keeping stale data.
    w.clear();
    write_sps(&w.out, &w.bits, {0, 66, 2, 2, 2, 1, false, 0, 0, 0});
    H264AnnexBCursor cursor{w.view(), 0};
    const auto nal = h264_annexb_next(&cursor);
    if (h264_parameter_sets_store(sets, {nal.bytes.data, nal.bytes.count - 1u}) == H264Error::none ||
        h264_parameter_sets_resolve(*sets, 30, &sps, &pps) == H264Error::none)
        return 127;
    // Unsupported chroma format (High 4:4:4) is reported as unsupported.
    constexpr u8 high444[] = {0x67, 244, 0, 40, 0x90}; // id 0, chroma_format_idc 3
    if (h264_parameter_sets_store(sets, {high444, sizeof(high444)}) != H264Error::unsupported) return 128;
    u8 oversized[kH264StreamMaximumPpsBytes + 8]{};
    oversized[0] = 0x68; oversized[1] = 0xC0; // pps 0, sps 0
    if (h264_parameter_sets_store(sets, {oversized, sizeof(oversized)}) != H264Error::unsupported) return 129;
    return 0;
}

int scan_tests() noexcept {
    Writer w;
    auto* sets = &g_state.sets;
    *sets = {};
    const Sps sps{0, 66, 4, 2, 2, 1, false, 0, 0, 0};
    const Pps pps{0, 0};
    write_idr(&w.out, &w.bits, sps, pps, 1, 0, 2);
    write_p(&w.out, &w.bits, sps, pps, 1, 0, true, 2); // no AUD: boundary from the slice header
    write_aud(&w.out, &w.bits, false);
    write_p(&w.out, &w.bits, sps, pps, 2, 0);
    if (!w.out.ok) return 140;
    auto scanner = h264_stream_scanner(w.view());
    auto* p = &g_picture;
    if (h264_stream_scan(sets, &scanner, p) != H264ScanStatus::picture || !p->first.idr || p->slice_count != 2 ||
        !p->all_intra || p->sps.coded_width != 64 || p->slices[1].size + p->slices[0].size + 6 != p->bitstream_bytes ||
        g_stream[p->slices[0].offset] != 0x65 || g_stream[p->slices[1].offset] != 0x65)
        return 141;
    if (h264_stream_scan(sets, &scanner, p) != H264ScanStatus::picture || p->first.idr || p->first.frame_num != 1 ||
        p->slice_count != 2 || p->all_intra)
        return 142;
    if (h264_stream_scan(sets, &scanner, p) != H264ScanStatus::picture || p->first.frame_num != 2 ||
        p->slice_count != 1 || h264_stream_scan(sets, &scanner, p) != H264ScanStatus::end)
        return 143;
    // Missing leading slice, unknown PPS, truncated header, data partitioning.
    w.clear();
    write_slice(&w.out, &w.bits, sps, pps, {false, 2, 3, 0, 0, 4, 4, 0});
    scanner = h264_stream_scanner(w.view());
    if (h264_stream_scan(sets, &scanner, p) != H264ScanStatus::damaged || p->slice_count ||
        h264_stream_scan(sets, &scanner, p) != H264ScanStatus::end)
        return 144;
    w.clear();
    write_p(&w.out, &w.bits, sps, {9, 0}, 3, 0);
    scanner = h264_stream_scanner(w.view());
    if (h264_stream_scan(sets, &scanner, p) != H264ScanStatus::damaged) return 145;
    w.clear();
    write_p(&w.out, &w.bits, sps, pps, 3, 0);
    scanner = h264_stream_scanner({g_stream, 6});
    if (h264_stream_scan(sets, &scanner, p) != H264ScanStatus::damaged) return 146;
    constexpr u8 partition[] = {0, 0, 1, 0x42, 0x80};
    scanner = h264_stream_scanner({partition, sizeof(partition)});
    if (h264_stream_scan(sets, &scanner, p) != H264ScanStatus::damaged || p->error != H264Error::unsupported)
        return 147;
    // SEI after a picture starts the next access unit; end of sequence ends one.
    w.clear();
    write_idr(&w.out, &w.bits, sps, pps, 1, 1, 1, false);
    constexpr u8 sei[] = {0, 0, 1, 0x06, 0x05, 0x01, 0x00, 0x80, 0, 0, 1, 0x0A};
    for (u8 value : sei) w.out.byte(value);
    write_p(&w.out, &w.bits, sps, pps, 1, 0);
    scanner = h264_stream_scanner(w.view());
    if (h264_stream_scan(sets, &scanner, p) != H264ScanStatus::picture || !p->first.idr ||
        h264_stream_scan(sets, &scanner, p) != H264ScanStatus::picture || p->first.idr ||
        h264_stream_scan(sets, &scanner, p) != H264ScanStatus::end)
        return 148;
    // A damaged picture does not swallow the intact one behind it.
    w.clear();
    write_slice(&w.out, &w.bits, sps, pps, {false, 2, 1, 0, 0, 4, 4, 0});
    write_p(&w.out, &w.bits, sps, pps, 1, 0);
    scanner = h264_stream_scanner(w.view());
    if (h264_stream_scan(sets, &scanner, p) != H264ScanStatus::damaged ||
        h264_stream_scan(sets, &scanner, p) != H264ScanStatus::picture || p->slice_count != 1)
        return 149;
    return 0;
}

struct Run {
    H264StreamOutput outputs[32];
    u32 output_count, requests, unsupported, reinitializations;
};

// Mirrors the platform decoder's sequencing with an always-accepting GPU.
void run(Run* r, ConstSlice<u8> bytes, u32 rtp) noexcept {
    auto* state = &g_state;
    auto scanner = h264_stream_scanner(bytes);
    const auto drain = [&]() noexcept {
        H264StreamOutput output{};
        while (h264_stream_pop(state, &output))
            if (r->output_count < 32) r->outputs[r->output_count++] = output;
    };
    for (;;) {
        const auto scanned = h264_stream_scan(&state->sets, &scanner, &g_picture);
        if (scanned == H264ScanStatus::end) return;
        if (scanned == H264ScanStatus::damaged) {
            ++r->requests;
            if (state->active && !state->waiting) h264_stream_reset(state);
            continue;
        }
        H264StreamDecode decode{};
        const auto action = h264_stream_prepare(state, g_picture, &decode);
        if (action == H264StreamAction::request_keyframe) { ++r->requests; continue; }
        if (action == H264StreamAction::unsupported) { ++r->unsupported; continue; }
        drain();
        if (decode.reinitialize) {
            ++r->reinitializations;
            h264_stream_set_surfaces(state, decode.surfaces_needed);
        }
        h264_stream_commit(state, g_picture, decode, rtp);
        drain();
    }
}

int state_tests() noexcept {
    Writer w;
    auto* state = &g_state;
    *state = {};
    h264_stream_reset(state);
    Run r{};
    Sps sps{0, 66, 2, 2, 2, 1, false, 0, 0, 0};
    const Pps pps{0, 0};
    // Inter picture before any IDR: dropped with a keyframe request.
    write_sps(&w.out, &w.bits, sps);
    write_pps(&w.out, &w.bits, pps);
    write_p(&w.out, &w.bits, sps, pps, 1, 0);
    run(&r, w.view(), 500);
    if (r.requests != 1 || r.output_count) return 160;
    w.clear(); write_idr(&w.out, &w.bits, sps, pps, 1, 0); run(&r, w.view(), 1000);
    w.clear(); write_p(&w.out, &w.bits, sps, pps, 1, 0); run(&r, w.view(), 2000);
    w.clear(); write_p(&w.out, &w.bits, sps, pps, 2, 0); run(&r, w.view(), 3000);
    // Zero-latency output: each picture leaves as soon as it is decoded.
    if (r.output_count != 3 || !r.outputs[0].keyframe || r.outputs[1].keyframe || r.outputs[0].rtp_timestamp != 1000 ||
        r.outputs[2].rtp_timestamp != 3000 || r.reinitializations != 1 || state->surfaces != 6 + kVideoStreamPresentationSurfaces || state->reorder)
        return 161;
    // Repeated identical parameter sets mid-stream are harmless.
    w.clear();
    write_sps(&w.out, &w.bits, sps); write_pps(&w.out, &w.bits, pps);
    write_p(&w.out, &w.bits, sps, pps, 3, 0);
    run(&r, w.view(), 4000);
    if (r.output_count != 4 || r.requests != 1) return 162;
    // frame_num gap (picture 4 lost): freeze, request, ignore inter pictures.
    w.clear(); write_p(&w.out, &w.bits, sps, pps, 5, 0); run(&r, w.view(), 6000);
    w.clear(); write_p(&w.out, &w.bits, sps, pps, 6, 0); run(&r, w.view(), 7000);
    if (r.output_count != 4 || r.requests != 3 || state->gaps != 1 || !state->waiting) return 163;
    // A lost non-reference picture is not a gap.
    w.clear(); write_idr(&w.out, &w.bits, sps, pps, 2, 1); run(&r, w.view(), 8000);
    w.clear(); write_p(&w.out, &w.bits, sps, pps, 1, 0); run(&r, w.view(), 9000);
    w.clear(); write_p(&w.out, &w.bits, sps, pps, 2, 0, true); run(&r, w.view(), 11000);
    if (r.output_count != 7 || r.reinitializations != 1 || state->gaps != 1) return 164;
    // Changed SPS without an IDR is rejected; the IDR that follows reinitializes.
    const Sps wide{0, 66, 4, 2, 2, 1, false, 0, 0, 0};
    w.clear();
    write_sps(&w.out, &w.bits, wide); write_pps(&w.out, &w.bits, pps);
    write_p(&w.out, &w.bits, wide, pps, 3, 0);
    run(&r, w.view(), 12000);
    if (r.output_count != 7 || r.requests != 4) return 165;
    w.clear(); write_idr(&w.out, &w.bits, wide, pps, 3, 2); run(&r, w.view(), 13000);
    if (r.output_count != 8 || r.reinitializations != 2 || state->sps.coded_width != 64) return 166;
    // New SPS/PPS ids and High profile with declared zero reordering.
    const Sps high{2, 100, 2, 2, 2, 1, true, 0, 0, 40};
    const Pps high_pps{7, 2};
    w.clear(); write_idr(&w.out, &w.bits, high, high_pps, 4, 0); run(&r, w.view(), 14000);
    w.clear(); write_p(&w.out, &w.bits, high, high_pps, 1, 0); run(&r, w.view(), 15000);
    if (r.output_count != 10 || r.reinitializations != 3 || state->reorder || state->reorder_limit) return 167;
    // Undeclared reordering: the first late picture is dropped and the delay grows.
    const Sps reorder{3, 100, 2, 2, 0, 2, false, 0, 0, 40};
    const Pps reorder_pps{8, 3};
    r = {};
    w.clear(); write_idr(&w.out, &w.bits, reorder, reorder_pps, 5, 0); run(&r, w.view(), 1);
    w.clear(); write_p(&w.out, &w.bits, reorder, reorder_pps, 1, 8); run(&r, w.view(), 2);
    w.clear(); write_p(&w.out, &w.bits, reorder, reorder_pps, 2, 4, false); run(&r, w.view(), 3);
    w.clear(); write_p(&w.out, &w.bits, reorder, reorder_pps, 2, 16); run(&r, w.view(), 4);
    w.clear(); write_p(&w.out, &w.bits, reorder, reorder_pps, 3, 12, false); run(&r, w.view(), 5);
    w.clear(); write_p(&w.out, &w.bits, reorder, reorder_pps, 3, 24); run(&r, w.view(), 6);
    if (state->reorder != 1 || r.output_count != 4 || r.outputs[0].poc != 0 ||
        r.outputs[1].poc != 8 || r.outputs[2].poc != 12 || r.outputs[3].poc != 16)
        return 168;
    // Declared reordering (max_num_reorder_frames 1) outputs in POC order.
    const Sps declared{4, 100, 2, 2, 0, 2, true, 1, 0, 40};
    const Pps declared_pps{9, 4};
    r = {};
    w.clear(); write_idr(&w.out, &w.bits, declared, declared_pps, 6, 1); run(&r, w.view(), 1);
    w.clear(); write_p(&w.out, &w.bits, declared, declared_pps, 1, 8); run(&r, w.view(), 2);
    w.clear(); write_p(&w.out, &w.bits, declared, declared_pps, 2, 4, false); run(&r, w.view(), 3);
    w.clear(); write_p(&w.out, &w.bits, declared, declared_pps, 2, 16); run(&r, w.view(), 4);
    w.clear(); write_p(&w.out, &w.bits, declared, declared_pps, 3, 12, false); run(&r, w.view(), 5);
    w.clear(); write_idr(&w.out, &w.bits, declared, declared_pps, 6, 2); run(&r, w.view(), 6);
    // The first IDR drains the previous stream's held picture (POC 24) first.
    constexpr i32 expected[] = {24, 0, 4, 8, 12, 16};
    if (r.output_count != 6 || state->reorder != 1 || state->output.count != 1) return 169;
    for (u32 i = 0; i < 6; ++i)
        if (r.outputs[i].poc != expected[i]) return 170;
    if (r.outputs[2].rtp_timestamp != 3 || r.outputs[3].rtp_timestamp != 2 || !r.outputs[1].keyframe) return 171;
    // Geometry beyond the live budget (4800x4800) is refused at the IDR.
    const Sps huge{5, 66, 300, 300, 2, 1, false, 0, 0, 52};
    w.clear();
    write_sps(&w.out, &w.bits, huge); write_pps(&w.out, &w.bits, {10, 5});
    write_slice(&w.out, &w.bits, huge, {10, 5}, {true, 3, 0, 0, 0, 0, 1, 0});
    run(&r, w.view(), 7);
    if (r.unsupported != 1 || !state->unsupported || !state->waiting) return 172;
    // Damaged input after decoding resumed freezes until the next IDR.
    w.clear(); write_idr(&w.out, &w.bits, sps, pps, 1, 3); run(&r, w.view(), 8);
    const u32 before = r.requests;
    w.clear(); write_slice(&w.out, &w.bits, sps, pps, {false, 2, 1, 0, 0, 2, 2, 0}); run(&r, w.view(), 9);
    w.clear(); write_p(&w.out, &w.bits, sps, pps, 2, 0); run(&r, w.view(), 10);
    if (r.requests != before + 2 || !state->waiting || state->unsupported) return 173;
    return 0;
}

// Surface pools are sized from the DPB the stream may actually use: the
// signalled max_dec_frame_buffering, else the level limit (Table A-1), never
// the 16-frame syntax maximum unless the level is unknown or contradicted.
int dpb_tests() noexcept {
    H264Sps sps{};
    sps.coded_width = 1920;
    sps.coded_height = 1088;
    sps.level = 41;
    sps.max_references = 1;
    sps.max_reorder = sps.max_buffering = 16;
    if (h264_sps_dpb_frames(sps) != 4 || h264_sps_output_reorder(sps) != 4) return 180;
    sps.restriction = true;
    sps.max_reorder = 0;
    sps.max_buffering = 2;
    if (h264_sps_dpb_frames(sps) != 2 || h264_sps_output_reorder(sps) != 0) return 181;
    sps.restriction = false;
    sps.max_reorder = sps.max_buffering = 16;
    sps.level = 30; // Mislabelled: level 3.0 cannot hold one 1080p frame.
    if (h264_sps_dpb_frames(sps) != 16 || h264_sps_output_reorder(sps) != 16) return 182;
    sps.level = 41;
    sps.max_references = 5; // Contradicts the level limit.
    if (h264_sps_dpb_frames(sps) != 16) return 183;
    sps.max_references = 1;
    sps.coded_width = 1280;
    sps.coded_height = 720;
    sps.level = 31;
    if (h264_sps_dpb_frames(sps) != 5) return 184;
    sps.level = 0;
    if (h264_sps_dpb_frames(sps) != 16) return 185;
    return 0;
}

} // namespace

int h264_stream_tests() noexcept {
    int status = annexb_tests();
    if (!status) status = parameter_tests();
    if (!status) status = scan_tests();
    if (!status) status = state_tests();
    if (!status) status = dpb_tests();
    return status;
}

} // namespace maicord

MAICORD_TEST_ENTRY(maicord_h264_tests_entry) {
    int status = maicord::run();
    if (!status) status = maicord::slice_tests();
    if (!status) status = maicord::configuration_tests();
    if (!status) status = maicord::h264_state_tests();
    if (!status) status = maicord::h264_stream_tests();
    if (!status) status = maicord::hevc_stream_tests();
    if (status) {
        char text[] = "h264 tests failed: 000\n";
        text[19] = static_cast<char>('0' + status / 100 % 10);
        text[20] = static_cast<char>('0' + status / 10 % 10);
        text[21] = static_cast<char>('0' + status % 10);
        DWORD written = 0;
        WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), text, sizeof(text) - 1, &written, nullptr);
    }
    ::maicord::test_process_exit(static_cast<UINT>(status));
}
