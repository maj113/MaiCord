#pragma once
// Engine-internal interface shared with adapters and tests; not a stable API.
#include "maicord/text/unicode/bidi.hpp"

namespace maicord {
// Bracket pairs matched by scalar (at most 61 open) in one fully weak-resolved
// isolating run sequence, resolved by the context of the pair's surroundings
// instead of UAX #9 N0, as the platform text stack lays out message text.
void bidi_tailored_brackets(Slice<UnicodeBidiCell>,ConstSlice<u32>,UnicodeBidiClass,
                            UnicodeBidiClass,UnicodeBidiClass) noexcept;
// UAX #9 rev 51, X1 through I2, on one left-to-right paragraph of valid scalars
// and classes, in the profile message layout uses: tailored brackets, a
// numeric-context weak pass, and isolate controls processed as BN. A B is
// allowed only at the end; the caller splits paragraphs (P1). Needs one u32
// scratch slot per cell; no allocation. Buffers must not overlap and must stay
// exclusively owned during resolution. scalar/original inputs stay unchanged;
// level 255 means exclusion from ordering, not deletion.
void bidi_resolve_tailored(Slice<UnicodeBidiCell>,u32* scratch) noexcept;
}
