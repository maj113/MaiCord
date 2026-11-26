#include "maicord/protocol/messages/bulk_message_ack.hpp"
#include "maicord/protocol/encoding/writer.hpp"

namespace maicord {
namespace {
BulkMessageAckWriteResult fail(BulkMessageAckWriteError error) noexcept {
    return {0, error};
}
} // namespace
BulkMessageAckWriteResult write_bulk_message_ack_body(const ConstSlice<BulkMessageAckEntry>& entries,
                                                      const Slice<u8>& output) noexcept {
    if (entries.count > kBulkMessageAckMaximumEntries)
        return fail(BulkMessageAckWriteError::invalid_input);
    // The only caller gives 1 to 100 entries and its own stack buffer of kBulkMessageAckMaximumBodyBytes, which the
    // longest body fits, so the entries never overlap the output and no append below fails.
    for (u32 i = 0; i < entries.count; ++i) {
        const auto& entry = entries.data[i];
        if (!entry.channel_id || !entry.message_id || entry.read_state_type)
            return fail(BulkMessageAckWriteError::invalid_input);
        for (u32 j = 0; j < i; ++j)
            if (entries.data[j].channel_id == entry.channel_id)
                return fail(BulkMessageAckWriteError::invalid_input);
    }
    ProtocolWriter writer{output, 0};
    protocol_write(&writer, "{\"read_states\":[");
    for (u32 i = 0; i < entries.count; ++i) {
        const auto& entry = entries.data[i];
        if (i)
            protocol_write(&writer, ',');
        protocol_write(&writer, "{\"channel_id\":", snowflake_text(entry.channel_id), ",\"message_id\":",
                       snowflake_text(entry.message_id), ",\"read_state_type\":0}");
    }
    protocol_write(&writer, "]}");
    return {writer.used, BulkMessageAckWriteError::none};
}
} // namespace maicord
