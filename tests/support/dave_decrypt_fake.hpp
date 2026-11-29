#pragma once

#include "maicord/app/voice/connection.hpp"

namespace maicord {

// tests/support/dave_decrypt_fake.cpp takes the place of src/app/voice/dave/connection_decrypt.cpp: each DAVE decrypt
// of the receive path runs the hook a test sets here and reports not_ready while it is null. A test sets the hooks it
// reads and restores them.
struct DaveDecryptFake {
    decltype(&voice_connection_dave_decrypt) decrypt;
    decltype(&voice_connection_dave_decrypt_frame) decrypt_frame;
};
extern DaveDecryptFake g_dave_decrypt_fake;

} // namespace maicord
