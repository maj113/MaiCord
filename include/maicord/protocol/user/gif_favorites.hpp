#pragma once
#include "maicord/core/slice.hpp"

namespace maicord {
// favorite_gifs, group 2 of settings-proto/2. Limit on the raw group before base64.
inline constexpr u32 kGifFavoritesMaximumGroupBytes = 762'880;
// Local cache limits. Exceeding either rejects the whole snapshot; no partial
// result is kept or sent as a cloud write.
inline constexpr u32 kGifFavoritesMaximumEntries = 65'536;
enum class GifFavoriteFormat : i32 {
    none = 0,
    image = 1,
    video = 2
};
enum class GifFavoritesError : u8 {
    none,
    input,
    protobuf,
    utf8,
    capacity,
    missing,
    order_overflow
};
// URLs stay as the original UTF-8 strings. URL validation/normalization and UI
// identifiers are handled by the callers, not by the protobuf codec.
struct GifFavoriteRecord {
    Utf8View url, src;
    u32 width, height, order;
    GifFavoriteFormat format;
    u32 first_entry_offset;
};
struct GifFavoritesResult {
    u32 group_bytes, entry_count, record_count, index_words;
    GifFavoritesError error;
    bool hide_tooltip;
    constexpr bool ok() const noexcept {
        return error == GifFavoritesError::none;
    }
};
constexpr u32 gif_favorites_index_words(u32 entries) noexcept {
    if (!entries || entries > kGifFavoritesMaximumEntries)
        return 0;
    // Two words for each bucket: the buckets are the smallest power of two at least twice the entries.
    return 4u << (31 - __builtin_clz(entries * 2 - 1));
}
// The bytes of the favorite_gifs group (empty when absent: no favorites).
GifFavoritesResult gif_favorites_measure(ConstSlice<u8> group) noexcept;
// Validates and measures first, then copies the group and writes the
// records (last key wins, sorted by descending saved order) only once all
// capacities suffice. Record strings borrow owned_group. Size owned_group,
// records and index_scratch from measure (group_bytes, entry_count,
// index_words); all buffers must be disjoint. On failure only index_scratch
// may have changed.
GifFavoritesResult gif_favorites_decode(ConstSlice<u8> group, Slice<u8> owned_group, Slice<GifFavoriteRecord>,
                                        Slice<u32> index_scratch) noexcept;
// Decode leaves a hash index in index_scratch for gif_favorites_find. Hashes only
// pick buckets; full UTF-8 equality decides membership. Keep this bank together
// with its records. index.count must be the decode result's index_words, not the bank capacity.
const GifFavoriteRecord* gif_favorites_find(ConstSlice<GifFavoriteRecord>, ConstSlice<u32> index,
                                            Utf8View url) noexcept;
enum class GifFavoriteMutationKind : u8 {
    add,
    remove,
    reorder
};
struct GifFavoriteMutation {
    Utf8View url, src;
    u32 width, height, order;
    GifFavoriteFormat format;
    GifFavoriteMutationKind kind;
};
using GifFavoritesWriteResult = ByteResult<GifFavoritesError>;
// Add/re-add uses max(saved order)+1; remove deletes every matching map entry;
// reorder changes only the supplied key's order. Unknown group/entry/value fields
// are preserved. Writes the changed group (field 2, framed) into output when it
// fits; bytes is its size either way. Scratch holds the index of the observed
// group: gif_favorites_index_words(entries) words, entries as measured.
GifFavoritesWriteResult gif_favorites_write_group(ConstSlice<u8> observed_group, const GifFavoriteMutation&,
                                                  Slice<u8> index_scratch, Slice<u8> output) noexcept;
// FavoriteGIF key and src as the official client saves them. The key of a
// Discord attachment URL (CDN or media proxy host, /attachments/ or
// /ephemeral-attachments/) drops its ex/is/hm signature parameters. A .webp,
// .avif or .gif src on such a URL or on the external image proxy
// (images-ext-N/external/) gains animated=true, and avif/gif also format=webp,
// so the picker plays it. Anything else is copied unchanged. Returns the bytes
// written, 0 when output is too small.
u32 gif_favorites_key(Utf8View url, Slice<char> output) noexcept;
u32 gif_favorites_src(Utf8View src, Slice<char> output) noexcept;
} // namespace maicord
