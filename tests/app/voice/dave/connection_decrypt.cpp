// The call's DAVE frame decrypt (src/app/voice/dave/connection_decrypt.cpp), which MaiCordVoiceTests fakes.
#include "maicord/app/voice/connection.hpp"
#include "maicord/core/memory.hpp"
#include "../../../support/test_output.hpp"

namespace maicord {
namespace {
u32 failures;
void check(bool success, const char* name) noexcept { test_check(&failures, success, name); }
constexpr u64 kUser = 2, kSelf = 9;
constexpr u32 kAudio = 10, kVideo = 20, kRtx = 21;
constexpr u8 kAnnexB[]{0, 0, 0, 1, 0x67, 0x42, 0xc0, 0x1f, 0xda, 0, 0, 0, 1, 0x68, 0xce, 0x3c, 0x80,
                       0, 0, 0, 1, 0x65, 0x88, 0x84, 0x21, 0xa0};

void dave_frames() noexcept {
    static VoiceConnection connection;
    static u32 scratch_words[1024];
    const auto camera = utf8_literal(R"({"user_id":"2","audio_ssrc":10,"video_ssrc":20,"streams":[
        {"type":"video","ssrc":20,"rtx_ssrc":21,"active":true}]})");
    check(voice_participants_event(&connection.participants, 1, 12, {camera, 0, JsonValueKind::object},
                                   {scratch_words, 1024}, 16)
              .ok(),
          "Video DAVE fixture: camera announced");
    u8 output[64], scratch[64];
    const ConstSlice<u8> frame{kAnnexB, sizeof(kAnnexB)};
    auto result = voice_connection_dave_decrypt_frame(&connection, kUser, kVideo, frame, {scratch, 64},
                                                      {output, 64}, 1);
    check(result.error == DaveMediaError::not_ready, "Video DAVE: frames wait for the call's DAVE session");
    check(dave_session_initialize(&connection.dave_session, 1, kSelf, 0) == MlsStatus::ok,
          "Video DAVE fixture: protocol version 0 session");
    result = voice_connection_dave_decrypt_frame(&connection, kUser, kVideo, frame, {scratch, 64}, {output, 64}, 1);
    check(result.ok() && result.bytes == sizeof(kAnnexB) &&
              bytes_equal(output, kAnnexB, sizeof(kAnnexB)),
          "Video DAVE: unencrypted frames pass through only while the negotiated version is zero");
    check(voice_connection_dave_decrypt_frame(&connection, kUser, kAudio, frame, {scratch, 64}, {output, 64}, 1)
                      .error == DaveMediaError::invalid_input &&
              voice_connection_dave_decrypt_frame(&connection, kUser, kRtx, frame, {scratch, 64}, {output, 64}, 1)
                      .error == DaveMediaError::invalid_input &&
              voice_connection_dave_decrypt_frame(&connection, 3, kVideo, frame, {scratch, 64}, {output, 64}, 1)
                      .error == DaveMediaError::invalid_input,
          "Video DAVE: a frame must come from the user's current camera/screen SSRC");
    dave_session_release(&connection.dave_session);
    voice_participants_release(&connection.participants);
}
} // namespace
} // namespace maicord

extern "C" __declspec(noreturn) void WINAPI maicord_voice_decrypt_entry() noexcept {
    maicord::dave_frames();
    maicord::test_process_exit(maicord::failures ? 1 : 0);
}
