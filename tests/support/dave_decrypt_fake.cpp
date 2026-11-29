#include "dave_decrypt_fake.hpp"

namespace maicord {

DaveDecryptFake g_dave_decrypt_fake;

DaveMediaResult voice_connection_dave_decrypt(VoiceConnection* connection, const VoiceReceivedPacket& packet,
                                              ConstSlice<u8> frame, Slice<u8> scratch, Slice<u8> output,
                                              u64 now_ms) noexcept {
    if (g_dave_decrypt_fake.decrypt)
        return g_dave_decrypt_fake.decrypt(connection, packet, frame, scratch, output, now_ms);
    DaveMediaResult result{};
    result.error = DaveMediaError::not_ready;
    return result;
}
DaveMediaResult voice_connection_dave_decrypt_frame(VoiceConnection* connection, u64 user_id, u32 ssrc,
                                                    ConstSlice<u8> frame, Slice<u8> scratch, Slice<u8> output,
                                                    u64 now_ms) noexcept {
    if (g_dave_decrypt_fake.decrypt_frame)
        return g_dave_decrypt_fake.decrypt_frame(connection, user_id, ssrc, frame, scratch, output, now_ms);
    DaveMediaResult result{};
    result.error = DaveMediaError::not_ready;
    return result;
}

} // namespace maicord
