#include "maicord/app/voice/connection.hpp"

// The receive path calls these by name; the voice tests link a fake of this file.
namespace maicord {
namespace {
void log_decrypt_failure(VoiceConnection& connection, const DaveMediaResult& result, bool video,
                         u64 now_ms) noexcept {
    if (result.ok())
        return;
    u64 suppressed = 0;
    if (voice_log_limit(&connection.decrypt_log, now_ms, &suppressed)) {
        // Counts and error codes only: no key, nonce or frame byte.
        const VoiceLogField fields[]{{"error", static_cast<u64>(result.error)},
                                     {"sender_error", static_cast<u64>(result.sender.error)},
                                     {"video", video},
                                     {"version", connection.dave_session.protocol_version},
                                     {"stream", connection.stream_context},
                                     {"epochs_tried", result.sender.epochs_tried},
                                     {"epoch_error", static_cast<u64>(result.sender.epoch)},
                                     {"crypto_attempts", result.sender.crypto_attempts},
                                     {"suppressed", suppressed}};
        voice_log_fields(VoiceLogLevel::warning, "dave_decrypt_failed", {fields, sizeof(fields) / sizeof(fields[0])});
    }
}
} // namespace
DaveMediaResult voice_connection_dave_decrypt(VoiceConnection* connection,
                                              const VoiceReceivedPacket& packet, ConstSlice<u8> frame,
                                              Slice<u8> scratch, Slice<u8> output, u64 now_ms) noexcept {
    // The packet comes straight from receive_media, which mapped its SSRC to the current source and member.
    DaveMediaResult result{};
    if (!connection->dave_session.initialized) {
        result.error = DaveMediaError::not_ready;
        return result;
    }
    result = dave_session_decrypt(&connection->dave_session, packet.source.user_id, frame, now_ms, scratch, output);
    log_decrypt_failure(*connection, result, false, now_ms);
    return result;
}
DaveMediaResult voice_connection_dave_decrypt_frame(VoiceConnection* connection, u64 user_id, u32 ssrc,
                                                    ConstSlice<u8> frame, Slice<u8> scratch, Slice<u8> output,
                                                    u64 now_ms) noexcept {
    DaveMediaResult result{};
    const auto source = voice_participants_source(connection->participants, ssrc);
    if (!user_id || source.user_id != user_id ||
        (source.kind != VoiceSourceKind::video && source.kind != VoiceSourceKind::screen)) {
        result.error = DaveMediaError::invalid_input;
        return result;
    }
    if (!connection->dave_session.initialized) {
        result.error = DaveMediaError::not_ready;
        return result;
    }
    result = dave_session_decrypt(&connection->dave_session, user_id, frame, now_ms, scratch, output);
    log_decrypt_failure(*connection, result, true, now_ms);
    return result;
}
} // namespace maicord
