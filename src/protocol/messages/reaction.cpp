#include "maicord/protocol/messages/reaction.hpp"

#include "maicord/protocol/encoding/writer.hpp"

namespace maicord {
namespace {

MessageReactionWriteResult error(
    MessageReactionWriteError value) noexcept {
    return MessageReactionWriteResult{0, value};
}

} // namespace

MessageReactionWriteResult write_message_reaction_target(
    u64 channel_id, u64 message_id, u64 emoji_id, Utf8View emoji_name,
    MessageReactionType type, bool add, Slice<u8> output) noexcept {
    const u8 type_value = static_cast<u8>(type);
    if (channel_id == 0 || message_id == 0 || !output.data ||
        !emoji_name.data || emoji_name.bytes == 0 ||
        emoji_name.bytes > kMessageReactionMaximumEmojiNameBytes ||
        type_value > static_cast<u8>(MessageReactionType::vote)) {
        return error(MessageReactionWriteError::invalid_input);
    }
    if (!utf8_validate(emoji_name).valid) {
        return error(MessageReactionWriteError::invalid_utf8);
    }
    ProtocolWriter writer{output, 0};
    const char type_digit = static_cast<char>('0' + type_value);
    if (!protocol_write(&writer, "/api/v9/channels/", channel_id, "/messages/", message_id, "/reactions/",
                        percent_text(emoji_name)) ||
        (emoji_id != 0 && !protocol_write(&writer, ':', emoji_id)) ||
        !(add ? protocol_write(&writer, "/@me?location=Message&type=", type_digit)
              : protocol_write(&writer, '/', type_digit, "/@me?location=Message&burst=",
                               json_bool(type == MessageReactionType::burst)))) {
        return error(MessageReactionWriteError::output_too_small);
    }
    return MessageReactionWriteResult{writer.used, MessageReactionWriteError::none};
}

} // namespace maicord
