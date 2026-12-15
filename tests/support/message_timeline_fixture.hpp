#pragma once
#include "maicord/app/chat/messages/timeline.hpp"
#include "maicord/model/chat/message_rich_store.hpp"

// The storage of a message store, its row list and the timeline over them, for tests that build a timeline. A test
// fixture derives from it (and from MessageRichStorage for embeds, reactions and replies) and keeps its own scene.

namespace maicord {

template <u32 Messages, u32 TextBytes = 4096>
struct MessageTimelineStorage {
    MessageRecord records[Messages];
    u32 order[Messages];
    u8 text[TextBytes];
    u32 heights[Messages];
    u64 fenwick[Messages];
    MessageStore store;
    UiVariableList list;
    MessageTimeline timeline;

    bool open_store() noexcept {
        return message_store_initialize(&store, {records, Messages}, {order, Messages}, {text, TextBytes});
    }
    // The list of `rows` rows `row_units` high and the timeline over the store in a view `view_units` high.
    bool open_timeline(u32 rows, u32 row_units, u64 view_units, bool follow_bottom) noexcept {
        return ui_variable_list_initialize(&list, {heights, Messages}, {fenwick, Messages}, rows, row_units) &&
               message_timeline_initialize(&timeline, &store, &list, row_units, view_units, follow_bottom);
    }
};

template <u32 Messages, u32 TextBytes = 4096>
struct MessageRichStorage {
    MessageRichRecord rich_records[Messages];
    u16 rich_order[Messages];
    u8 rich_text[TextBytes];
    MessageRichStore rich;

    bool open_rich(MessageRichStore* target) noexcept {
        return message_rich_store_initialize(target, {rich_records, Messages}, {rich_order, Messages},
                                             {rich_text, TextBytes});
    }
    bool open_rich() noexcept { return open_rich(&rich); }
};

} // namespace maicord
