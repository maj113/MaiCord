#pragma once
#include "maicord/app/voice/send.hpp"
#include "maicord/core/win32_types.hpp"

namespace maicord {
struct VoiceSendShared {
    volatile LONG64 control; // The bytes of a VoiceSendControl.
    volatile LONG write, read, end_lost;
    VoiceSendPacket packets[kVoiceSendQueue];
    OpusEncoder encoder;
    VoiceFramer framer;
    VoiceActivity activity;
    VoicePushToTalk push_to_talk;
    VoiceTransmitter transmitter;
    u64 wake_us;
};
}
