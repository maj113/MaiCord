#pragma once
#include "maicord/text/opentype/cff_outline.hpp"

namespace maicord::cff_detail {

struct Dictionary {
    double matrix[6]{.001, 0, 0, .001, 0, 0};
    double nominal_width = 0;
    u32 charstrings = 0, charset = 0, private_offset = 0, private_size = 0;
    u32 subrs = 0, fd_array = 0, fd_select = 0, random_seed = 0;
#if !defined(_WIN32)
    u32 variation_store = 0, vsindex = 0; // CFF2 only
#endif
    bool has_matrix = false, cid = false;
};

// `checked`: the INDEX was read whole before (CffFont::font_dicts_checked); only its last offset is read again.
SfntStatus index_open(ConstSlice<u8> data, u32* offset, CffIndex* index, bool checked = false) noexcept;
// The object `object` of the INDEX: below its count.
ConstSlice<u8> index_object(const CffIndex& index, u32 object) noexcept;
SfntStatus dictionary(ConstSlice<u8> bytes, Dictionary* result) noexcept;
#if defined(_WIN32)
SfntStatus private_subrs(ConstSlice<u8> table, const Dictionary& dict,
                           CffIndex* subrs, u32* seed, double* nominal_width, bool checked = false) noexcept;
SfntStatus select_dict(const CffFont& font, u16 glyph, CffIndex* subrs,
                         double* matrix, u32* seed, double* nominal_width) noexcept;
#else
// `vsindex` receives the Private DICT's item variation data index (CFF2; zero when the DICT names none).
SfntStatus private_subrs(ConstSlice<u8> table, const Dictionary& dict,
                           CffIndex* subrs, u32* seed, double* nominal_width, u32* vsindex, bool checked = false) noexcept;
SfntStatus select_dict(const CffFont& font, u16 glyph, CffIndex* subrs,
                         double* matrix, u32* seed, double* nominal_width, u32* vsindex) noexcept;
SfntStatus cff2_open(const SfntFace& face, CffFont* font) noexcept;
#endif
SfntStatus standard_glyph(const CffFont& font, u32 code, u16* glyph) noexcept;
using FloatPair = float __attribute__((ext_vector_type(2)));
// The bounds of an outline's points, cubic control points included: their least and greatest x and y.
struct Extent {
    FloatPair low = FloatPair(__builtin_inff()), high = FloatPair(-__builtin_inff());
    void cover(FloatPair point) noexcept {
        low = point < low ? point : low;
        high = point > high ? point : high;
    }
    // Gives the outline these bounds when it has a point.
    void store(GlyphOutline* outline) const noexcept {
        if (low.x > high.x) return;
        outline->minimum_x = low.x; outline->minimum_y = low.y;
        outline->maximum_x = high.x; outline->maximum_y = high.y;
        outline->has_bounds = true;
    }
};

} // namespace maicord::cff_detail
