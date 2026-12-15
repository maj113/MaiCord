#include "bitmap_glyph_decoder.hpp"

#include "maicord/core/arena.hpp"
#include "maicord/core/interlocked.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "maicord/os/thread.hpp"
#include "maicord/os/wait.hpp"

namespace maicord {
namespace {

// Slots a build or a fling's prefetch can have queued, decoding or decoded and not yet taken: a landing screen of
// emoji and the rows a band asks for on top. Each finished tile is copied into its slot's room in one block, whose
// pages the system commits as the tiles first fill them; the worker decodes in its own scratch.
constexpr u32 kSlots = 96;
constexpr u32 kTilePixels = 160u * 160u; // a grid emoji at a phone's density is about 116 pixels square
enum SlotState : LONG { kFree, kQueued, kDecoding, kDone };
constexpr u32 kForever = 0xFFFFFFFFu;

// The building thread fills a free (or a done) slot and then queues it; either thread takes a queued slot by a
// compare-exchange (the worker to decode or drop it, the building thread to reclaim a prefetch's), and only the worker
// writes a decoding one, the building thread a done one. Every other shared word has one writer: an acquire load and a
// release store (volatile, under -fms-volatile) order the fields beside them, and no read needs a total order.
struct Slot {
    LONG volatile state;
    LONG volatile wanted; // the latest build that asked for it (the building thread's)
    LONG prefetch;        // the prefetch (fling) that asked for it, 0 for a build's request
    u64 key;
    CbdtFont font;
    u16 glyph;
    float pixels_per_em;
    BitmapGlyphDecode result; // ready, absent, failed or here
    BitmapColorGlyph tile;
};

} // namespace

struct BitmapGlyphDecoder {
    Slot slots[kSlots];
    u32* tiles; // kSlots rooms of kTilePixels
    Arena scratch; // the worker's
    Thread* thread;
    Waitable wake;
    LONG volatile stop;
    LONG volatile build;    // the building thread's
    LONG volatile prefetch; // the current fling's prefetch, 1 up (the building thread's)
    LONG volatile decoded;  // the worker's
    LONG seen; // decodes finished when the latest build began (the building thread's own)
};

namespace {

// A request of the current fling's prefetch: it decodes first and is not dropped.
bool prefetched(const BitmapGlyphDecoder& decoder, const Slot& slot) noexcept {
    return slot.prefetch && slot.prefetch == read_acquire(&decoder.prefetch);
}

// The queued request to decode next, or kSlots: the current prefetch's first, then the one a build asked for most
// recently. Drops the builds' requests that neither of the two latest builds asked for.
u32 next_request(BitmapGlyphDecoder& decoder) noexcept {
    const LONG build = read_acquire(&decoder.build);
    u32 best = kSlots;
    bool best_prefetched = false;
    LONG newest = 0;
    for (u32 index = 0; index < kSlots; ++index) {
        Slot& slot = decoder.slots[index];
        if (read_acquire(&slot.state) != kQueued) continue;
        const bool first = prefetched(decoder, slot);
        const LONG wanted = read_acquire(&slot.wanted);
        if (!first && build - wanted > 1) {
            _InterlockedCompareExchange(&slot.state, kFree, kQueued);
            continue;
        }
        if (best == kSlots || (first && !best_prefetched) || (first == best_prefetched && wanted - newest > 0)) {
            best = index;
            best_prefetched = first;
            newest = wanted;
        }
    }
    return best;
}

void decode_one(BitmapGlyphDecoder& decoder, u32 index) noexcept {
    Slot& slot = decoder.slots[index];
    slot.result = BitmapGlyphDecode::failed;
    if (!decoder.scratch.base) arena_initialize(&decoder.scratch, 16u << 20, 0, 64u << 10);
    if (!decoder.scratch.base) return;
    arena_rewind(&decoder.scratch, ArenaMark{});
    BitmapColorGlyph tile{};
    const SfntStatus status =
        bitmap_color_glyph_build(slot.font, slot.glyph, slot.pixels_per_em, &decoder.scratch, &tile);
    if (status == SfntStatus::glyph_out_of_range) {
        slot.result = BitmapGlyphDecode::absent;
        return;
    }
    if (status != SfntStatus::ok) return;
    const u32 pixels = tile.width * tile.height;
    if (pixels > kTilePixels) {
        slot.result = BitmapGlyphDecode::here;
        return;
    }
    u32* room = decoder.tiles + static_cast<usize>(index) * kTilePixels;
    copy_bytes(room, tile.pixels, pixels * 4u);
    tile.pixels = room;
    slot.tile = tile;
    slot.result = BitmapGlyphDecode::ready;
}

u32 decode_main(void* opaque) noexcept {
    auto& decoder = *static_cast<BitmapGlyphDecoder*>(opaque);
    for (;;) {
        wait_one(decoder.wake, kForever);
        for (;;) {
            if (read_acquire(&decoder.stop)) return 0;
            const u32 index = next_request(decoder);
            if (index == kSlots) break;
            if (_InterlockedCompareExchange(&decoder.slots[index].state, kDecoding, kQueued) != kQueued)
                continue;
            decode_one(decoder, index);
            // The tile before the count: a build that sees the count finds the slot done.
            write_release(&decoder.slots[index].state, kDone);
            write_release(&decoder.decoded, decoder.decoded + 1);
            // The UI loop's turn asks for the frame that draws it (renderer_color_glyphs_due).
            loop_wake();
        }
    }
}

BitmapGlyphDecoder* start() noexcept {
    auto* decoder = commit_pages<BitmapGlyphDecoder>();
    if (!decoder) return nullptr;
    decoder->tiles = static_cast<u32*>(commit_pages(static_cast<usize>(kSlots) * kTilePixels * 4u));
    decoder->wake = decoder->tiles ? event_create(false, false) : nullptr;
    if (decoder->wake) decoder->thread = thread_start(decode_main, decoder, 256u * 1024u, nullptr);
    if (!decoder->thread) {
        if (decoder->wake) waitable_close(decoder->wake);
        if (decoder->tiles) pages_release(decoder->tiles, static_cast<usize>(kSlots) * kTilePixels * 4u);
        pages_release(decoder, sizeof(BitmapGlyphDecoder));
        return nullptr;
    }
    return decoder;
}

} // namespace

void bitmap_glyph_decoder_begin_build(BitmapGlyphDecoder** owner) noexcept {
    // A thread that would not start is not tried again: the builds decode on their own thread.
    static bool refused = false;
    if (!*owner && !refused) {
        *owner = start();
        refused = !*owner;
    }
    if (*owner) {
        BitmapGlyphDecoder& decoder = **owner;
        write_release(&decoder.build, decoder.build + 1);
        decoder.seen = read_acquire(&decoder.decoded);
    }
}

BitmapGlyphDecode bitmap_glyph_decoder_find(BitmapGlyphDecoder* decoder, u64 key, BitmapColorGlyph* tile,
                                            u32* slot) noexcept {
    for (u32 index = 0; index < kSlots; ++index) {
        Slot& entry = decoder->slots[index];
        const LONG state = read_acquire(&entry.state);
        if (state == kFree || entry.key != key) continue;
        // Wanted again: neither dropped before it decodes nor given away before a build takes it.
        write_release(&entry.wanted, decoder->build);
        if (state != kDone) return BitmapGlyphDecode::pending;
        *slot = index;
        *tile = entry.tile;
        return entry.result;
    }
    return BitmapGlyphDecode::missing;
}

void bitmap_glyph_decoder_queue(BitmapGlyphDecoder* decoder, u64 key, const CbdtFont& font, u16 glyph,
                                float pixels_per_em, bool prefetch) noexcept {
    // A free slot, or else one holding a decode that neither of the two latest builds asked for (its row scrolled
    // away before a build took it) and that the current fling did not prefetch. A build's request (rows that show)
    // also takes a prefetch's slot rather than wait: else a screen of landing rows no build took could hold every
    // slot, and a glyph that shows would never decode.
    const LONG build = decoder->build;
    u32 free = kSlots, stale = kSlots, reclaim = kSlots;
    for (u32 index = 0; index < kSlots && free == kSlots; ++index) {
        const Slot& entry = decoder->slots[index];
        const LONG state = read_acquire(&entry.state);
        if (state == kFree) free = index;
        else if (state == kDone && stale == kSlots && build - read_acquire(&entry.wanted) > 1 &&
                 !prefetched(*decoder, entry))
            stale = index;
        else if (!prefetch && reclaim == kSlots && entry.prefetch && (state == kDone || state == kQueued))
            reclaim = index;
    }
    if (free == kSlots) free = stale;
    if (free == kSlots && reclaim != kSlots) {
        // A queued prefetch the worker has not started gives way at once; one it decoded is the building thread's.
        LONG volatile& state = decoder->slots[reclaim].state;
        if (read_acquire(&state) == kDone || _InterlockedCompareExchange(&state, kFree, kQueued) == kQueued)
            free = reclaim;
    }
    if (free == kSlots) return;
    Slot& entry = decoder->slots[free];
    entry.key = key;
    entry.font = font;
    entry.glyph = glyph;
    entry.pixels_per_em = pixels_per_em;
    entry.prefetch = prefetch ? decoder->prefetch : 0;
    write_release(&entry.wanted, build);
    write_release(&entry.state, kQueued);
    event_set(decoder->wake);
}

void bitmap_glyph_decoder_begin_prefetch(BitmapGlyphDecoder* decoder) noexcept {
    write_release(&decoder->prefetch, decoder->prefetch + 1);
}

void bitmap_glyph_decoder_end_prefetch(BitmapGlyphDecoder* decoder) noexcept {
    // The landing rows show now: their requests count as this build's, so the builds take them before they go stale.
    const LONG build = decoder->build;
    for (Slot& slot : decoder->slots)
        if (prefetched(*decoder, slot)) write_release(&slot.wanted, build);
    bitmap_glyph_decoder_begin_prefetch(decoder);
}

void bitmap_glyph_decoder_finish(BitmapGlyphDecoder* decoder, u32 slot) noexcept {
    write_release(&decoder->slots[slot].state, kFree);
}

bool bitmap_glyph_decoder_ready(const BitmapGlyphDecoder* decoder) noexcept {
    return decoder && read_acquire(&decoder->decoded) != decoder->seen;
}

void bitmap_glyph_decoder_release(BitmapGlyphDecoder** owner) noexcept {
    BitmapGlyphDecoder* decoder = *owner;
    if (!decoder) return;
    write_release(&decoder->stop, 1);
    event_set(decoder->wake);
    thread_wait(decoder->thread, kForever);
    thread_close(decoder->thread);
    waitable_close(decoder->wake);
    arena_release(&decoder->scratch);
    pages_release(decoder->tiles, static_cast<usize>(kSlots) * kTilePixels * 4u);
    pages_release(decoder, sizeof(BitmapGlyphDecoder));
    *owner = nullptr;
}

void bitmap_upload_budget_begin(BitmapUploadBudget* budget, u64 budget_ns) noexcept {
    budget->budget_ns = budget_ns;
    budget->spent_ns = 0;
}

bool bitmap_upload_budget_allows(const BitmapUploadBudget& budget) noexcept {
    return !budget.spent_ns || budget.spent_ns + budget.mean_ns <= budget.budget_ns;
}

void bitmap_upload_budget_spend(BitmapUploadBudget* budget, u64 ns) noexcept {
    budget->spent_ns += ns;
    budget->mean_ns = budget->mean_ns ? (budget->mean_ns * 3 + ns) / 4 : ns;
}

} // namespace maicord
