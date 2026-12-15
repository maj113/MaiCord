#pragma once
#include "maicord/text/fonts/axes.hpp"
#include "maicord/text/fonts/match.hpp"
namespace maicord {
// Borrowed, immutable file-backed candidate source. No per-instance allocation.
// Static faces use OS/2 properties. Required variable faces use fvar named wght
// and wdth instances, with matching STAT axis declarations. Other axis/family
// projections are unsupported.
// A candidate sets the face's first two axes (a NativeFontSelection holds two
// settings); a later axis stays at its default. AOSP's Roboto-Regular.ttf
// varies wght, wdth and ital, so its italic instances draw upright.
constexpr u32 native_font_candidate_axes(const FontAxes& axes) noexcept {return axes.axis_count<2?axes.axis_count:2u;}
// Views must come from successful open, remain unmodified, and retain the mapping.
struct NativeFontCandidates {FontAxes axes;NativeFontProperties base;u32 count;};
struct NativeFontCandidate {NativeFontProperties properties;};
// A missing explicit default instance is appended. fvar record order is kept;
// catalog ownership/order and WWS family membership remain caller responsibilities.
// Integral weights and canonical OS/2 width percentages are required for the
// variable profile; no rounding or family repair is applied.
SfntStatus native_font_candidates_open(const SfntFace&,NativeFontCandidates*,u32 work_limit=1000000) noexcept;
// The index is below the source's count.
SfntStatus native_font_candidate(const NativeFontCandidates&,u32 index,NativeFontCandidate*) noexcept;
// Decode selected user-space settings only when acquiring an instance. Static
// faces return zero settings; coordinates are clamped to fvar ranges. The
// settings feed NativeFontInstance directly.
// Output is disjoint from the view, mapping and count pointer.
SfntStatus native_font_candidate_settings(const NativeFontCandidates&,u32 index,Slice<FontAxisSetting>,u32* count) noexcept;
static_assert(sizeof(NativeFontCandidates)==48);
static_assert(sizeof(NativeFontCandidate)==4);
}
