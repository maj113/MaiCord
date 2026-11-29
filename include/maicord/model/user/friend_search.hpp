#pragma once
#include "maicord/core/slice.hpp"

namespace maicord {
inline constexpr u32 kFriendSearchMaximumBytes = 128;
enum class FriendSearchError : u8 { none, invalid_query, invalid_name };
struct FriendSearchResult {
    FriendSearchError error;
    bool matched;
    constexpr bool ok() const noexcept { return error == FriendSearchError::none; }
};
// A query folded once for a search over many names: full Unicode 17 default lowercase (locale independent; no
// normalization or trimming). `valid` is false for malformed UTF-8 or more than 128 bytes.
struct FriendSearchQuery {
    u32 scalars[kFriendSearchMaximumBytes];
    u32 count;
    bool valid;
};
bool friend_search_query(const Utf8View& query, FriendSearchQuery* output) noexcept;
// Substring match of the folded query against each of username, nickname and display name after the same
// lowercase. Every name must be valid UTF-8 of at most 128 bytes; missing fields are empty. An empty query matches
// every valid input; malformed fields still report error, an invalid query reports invalid_query.
FriendSearchResult friend_search_folded(const FriendSearchQuery& query, const Utf8View& username,
    const Utf8View& nickname, const Utf8View& display_name) noexcept;
struct FriendCompareResult {
    FriendSearchError error;
    i32 order;
    constexpr bool ok() const noexcept { return error == FriendSearchError::none; }
};
// Compare two chosen display fields after the same full default lowercase,
// using JavaScript string order: UTF-16 code units, rather than scalar/UTF-8
// order or locale collation. order is -1/0/+1; zero leaves identity tie-breaking
// to the caller. Both names obey the same 128-byte valid UTF-8 bound.
FriendCompareResult friend_name_compare(Utf8View left, Utf8View right) noexcept;
}
