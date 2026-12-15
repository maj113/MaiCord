#pragma once

#include "maicord/core/slice.hpp"

namespace maicord {
inline constexpr u32 kUiSearchFilterQueryBytes = 256;
inline constexpr u32 kUiSearchFilterChoiceMaximum = 10;
inline constexpr u16 kUiSearchFilterNoSelection = 0xffff;
#if defined(MAICORD_TOUCH_SHELL)
// A row of a from: list (the touch page's matches on a server's page) that names a channel, not a person: it shows the
// channel glyph, not an avatar (its semantic).
inline constexpr u32 kUiSearchTouchChannelRow = 1;
#endif
enum class UiSearchFilterKind : u8 {
    none,
    from,
    in,
    mentions,
    has,
    pinned,
    author_type,
    file_type,
    link_from,
    file_name
};

// Ranges are UTF-8 byte offsets. Decoded bytes are owned by this value, so
// copying a context never keeps pointers into another context or edit.
struct UiSearchFilterContext {
    char decoded[kUiSearchFilterQueryBytes];
    u32 token_begin, token_end, value_begin, value_end;
    u16 value_bytes, prefix_bytes;
    u16 other_value_count;
    UiSearchFilterKind kind;
    bool has_value;
    Utf8View value() const noexcept { return {decoded, value_bytes}; }
    Utf8View prefix() const noexcept { return {decoded, prefix_bytes}; }
};
static_assert(sizeof(UiSearchFilterContext) <= 320);

// The query is composer text (valid UTF-8, endpoints on scalar boundaries).
// Tolerates an unfinished quoted value; an over-long query, control characters
// and selections crossing a value return an entirely empty context. The prefix is
// decoded only through the caret (an unfinished escape pair is excluded);
// replacement always covers the whole value, including quote delimiters.
// other_value_count is a lexical count, not distinct IDs: callers must still run
// full query validation and identity deduplication when committing. It
// excludes this value and empty values; four populated other
// values conservatively prevent introducing another identity filter.
UiSearchFilterContext ui_search_filter_context(Utf8View query, u32 anchor, u32 caret) noexcept;

struct UiSearchFilterChoiceView {
    u64 id;
    u32 semantic;
    Utf8View label, detail, value;
    // from:/mentions: people rows: the user's avatar hash (id is the user).
    Utf8View avatar_hash;
};
struct UiSearchFilterChoiceSource {
    void* context{};
    ConstSlice<UiSearchFilterChoiceView> rows{};
    u32 revision{};
    u16 selected = kUiSearchFilterNoSelection;
    Utf8View heading{}, hint{};
    bool (*current)(void*) noexcept = nullptr;
    UiSearchFilterKind kind{};
};
// The host owns rows and strings until it replaces this revision; it publishes
// at most ChoiceMaximum rows of valid UTF-8, a selection inside them and a
// current check. Consumers validate all targets by revision/current; current
// is a read-only check, never a matching callback.
// Replacements are value-only. The Forward label emits snapshot, which
// the query parser accepts as its canonical search spelling.
// Row `index` of a value filter's fixed list (has, pinned, authorType, fileType); false past its end and for other
// kinds.
bool ui_search_filter_fixed_choice(UiSearchFilterKind kind, u32 index, UiSearchFilterChoiceView* row) noexcept;
} // namespace maicord
