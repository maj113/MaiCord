#pragma once
#include "maicord/core/utf.hpp"
#include "maicord/text/fonts/fallback.hpp"
namespace maicord {
enum NativeFallbackClass:u8 {
    native_fallback_extending=1,native_fallback_joining=2,
    native_fallback_selector=4
};
// en-US fallback attachment, separate from grapheme/caret boundaries. Extending
// characters may keep a preceding font if it covers them; the joining bit
// independently lets the next scalar keep that font. Selectors keep a preceding
// font without nominal coverage. Within one policy a missing choice ends when the
// family covers a selector; a selector crossing policy boundaries stays with the
// preceding choice. Routed fallback uses native_font_fallback_routed_range.
u8 native_font_fallback_class(u32 scalar) noexcept; // scalar: a valid Unicode scalar
// Opaque effective-font and mapping-interval identities. Policy distinguishes
// interval/scale boundaries even when a mapping list and font are unchanged. The caller manages
// their metadata and keeps identities stable for this query. A missing font is
// native_fallback_missing; normal missing choices still need a policy identity.
struct NativeFallbackChoice {u32 font,policy;};
struct NativeFallbackRangeResult {NativeFallbackChoice choice;u32 bytes,units;};
// The walkers call their source by name (one shipping source, src/ui/text/native_system_fallback.inc; the tests have
// their own). Each call returns a status, and a failure other than ok ends the walk with it:
//   select(scalar, NativeFallbackChoice*)  the font and policy of an ordinary scalar
//   route(scalar, u32*), font(scalar, u32*) the routing interval and the preferred covering font (or missing)
//   base(scalar, u32*), fallback(scalar, u32*) the base family's font and the route's font (or missing)
//   cover(font, scalar, bool*)              whether the font covers the scalar; an unavailable family is a
//                                           successful false, malformed font data, IO and capacity are errors
// The source holds all font state and keeps its identities stable for the query.

// Maps a UTF-8 prefix, stopping before a different font/policy choice.
// Selection is independent for ordinary scalars; attachment can retain the prior
// choice across routing boundaries. Empty input succeeds with zero length and missing identities. The
// output is written on success only; source side effects are the caller's
// concern. Invalid UTF-8 encountered while finding the boundary is an error; the
// caller validates any remaining input. A query does not inherit a prior range's font.
template <typename Source>
SfntStatus native_font_fallback_range(Utf8View text,Source& source,NativeFallbackRangeResult* output) noexcept {
    NativeFallbackRangeResult result{{native_fallback_missing,native_fallback_missing},0,0};u8 previous=0;
    while(result.bytes<text.bytes){
        const auto cp=utf8_decode_one(text.data+result.bytes,text.bytes-result.bytes);if(!cp.valid)return SfntStatus::invalid_input;
        const u8 flags=native_font_fallback_class(cp.codepoint);bool retain=false;
        if(result.bytes){
            if((flags&native_fallback_selector)&&result.choice.font!=native_fallback_missing)retain=true;
            else if(result.choice.font!=native_fallback_missing&&((flags&native_fallback_extending)||(previous&native_fallback_joining))){
                const auto status=source.cover(result.choice.font,cp.codepoint,&retain);if(status!=SfntStatus::ok)return status;}
        }
        if(!retain){NativeFallbackChoice choice{native_fallback_missing,native_fallback_missing};
            const auto status=source.select(cp.codepoint,&choice);if(status!=SfntStatus::ok)return status;
            const bool orphan_selector=result.bytes&&(flags&native_fallback_selector)&&result.choice.font==native_fallback_missing&&choice.policy!=result.choice.policy;
            if(!orphan_selector){if(result.bytes&&(choice.font!=result.choice.font||choice.policy!=result.choice.policy))break;result.choice=choice;}}
        result.bytes+=cp.width;result.units+=cp.codepoint>0xffff?2u:1u;previous=flags;
    }*output=result;return SfntStatus::ok;
}
// Fallback routing and in-family coverage are independent constraints. Bind
// font to the initial route's fixed family preference list before calling.
// route returns stable interval identities, including unmapped gaps, and must
// not change the family binding. font returns a preferred covering
// effective-font identity or native_fallback_missing; cover uses that identity.
// Routing has extra interval boundaries at U+E000 and U+F900. One attached selector
// shares its preceding token's first-scalar routing state; consecutive selectors pair
// from the left. Font preference still processes each scalar independently, as in
// the walker above, which also defines the empty/error, ownership and UTF-8
// contracts. A coverage result needed by both constraints is queried once per scalar.
template <typename Source>
SfntStatus native_font_fallback_routed_range(Utf8View text,Source& source,NativeFallbackRangeResult* output) noexcept {
    constexpr auto band=[](u32 cp) noexcept -> u8 {return cp<0xe000?0u:cp<0xf900?1u:2u;};
    NativeFallbackRangeResult result{{native_fallback_missing,native_fallback_missing},0,0};u8 previous_scalar=0,previous_route=0,initial_band=0;bool unpaired=false;
    while(result.bytes<text.bytes){
        const auto cp=utf8_decode_one(text.data+result.bytes,text.bytes-result.bytes);if(!cp.valid)return SfntStatus::invalid_input;
        const u8 flags=native_font_fallback_class(cp.codepoint);
        const bool attached=unpaired&&(flags&native_fallback_selector);
        if(!result.bytes){
            auto status=source.route(cp.codepoint,&result.choice.policy);if(status!=SfntStatus::ok)return status;
            status=source.font(cp.codepoint,&result.choice.font);if(status!=SfntStatus::ok)return status;
            initial_band=band(cp.codepoint);
        }else{bool probed=false,covered=false;
            if(!attached&&!((flags&native_fallback_selector)&&result.choice.font!=native_fallback_missing)){u32 policy=native_fallback_missing;
                const auto status=source.route(cp.codepoint,&policy);if(status!=SfntStatus::ok)return status;
                if(policy!=result.choice.policy||band(cp.codepoint)!=initial_band){
                    if(result.choice.font==native_fallback_missing||!((flags&native_fallback_extending)||(previous_route&native_fallback_joining)))break;
                    const auto probe=source.cover(result.choice.font,cp.codepoint,&covered);if(probe!=SfntStatus::ok)return probe;probed=true;if(!covered)break;
                }
            }
            bool retain=(flags&native_fallback_selector)&&result.choice.font!=native_fallback_missing;
            if(!retain&&result.choice.font!=native_fallback_missing&&((flags&native_fallback_extending)||(previous_scalar&native_fallback_joining))){
                if(!probed){const auto status=source.cover(result.choice.font,cp.codepoint,&covered);if(status!=SfntStatus::ok)return status;}
                retain=covered;
            }
            if(!retain){u32 font=native_fallback_missing;
                const auto status=source.font(cp.codepoint,&font);if(status!=SfntStatus::ok)return status;if(font!=result.choice.font)break;}
        }
        result.bytes+=cp.width;result.units+=cp.codepoint>0xffff?2u:1u;previous_scalar=flags;if(!attached)previous_route=flags;unpaired=!attached;
    }*output=result;return SfntStatus::ok;
}
// Coordinates a requested base family with a fallback route's fixed target list
// for a nonempty prefix. A covering initial base choice uses in-family extent and
// bypasses routing. Otherwise routed fallback gives the base family first
// preference on ordinary scalars; the selected fallback font can still keep
// attached text. All font identities share the cover namespace. An
// uncovered base family selects native_fallback_missing. Bind fallback selection
// to the initial scalar's route before calling. Base results have
// policy=native_fallback_missing; fallback keeps route IDs. Error/empty contracts
// match the walkers.
template <typename Source> struct NativeFallbackMapping {
    Source& source;u32 first;bool first_taken;
    // The first scalar's base font is already known.
    SfntStatus base(u32 cp,u32* output) noexcept {
        if(!first_taken){first_taken=true;*output=first;return SfntStatus::ok;}return source.base(cp,output);
    }
    SfntStatus select(u32 cp,NativeFallbackChoice* output) noexcept {output->policy=native_fallback_missing;return base(cp,&output->font);}
    SfntStatus font(u32 cp,u32* output) noexcept {
        const auto status=base(cp,output);return status!=SfntStatus::ok||*output!=native_fallback_missing?status:source.fallback(cp,output);
    }
    SfntStatus route(u32 cp,u32* output) noexcept {return source.route(cp,output);}
    SfntStatus cover(u32 font,u32 cp,bool* output) noexcept {return source.cover(font,cp,output);}
};
template <typename Source>
SfntStatus native_font_fallback_map(Utf8View text,Source& source,NativeFallbackRangeResult* output) noexcept {
    const auto cp=utf8_decode_one(text.data,text.bytes);if(!cp.valid)return SfntStatus::invalid_input;
    NativeFallbackMapping<Source> m{source,native_fallback_missing,false};
    const auto status=source.base(cp.codepoint,&m.first);if(status!=SfntStatus::ok)return status;
    return m.first!=native_fallback_missing?native_font_fallback_range(text,m,output):native_font_fallback_routed_range(text,m,output);
}
static_assert(sizeof(NativeFallbackChoice)==8&&sizeof(NativeFallbackRangeResult)==16);
}
