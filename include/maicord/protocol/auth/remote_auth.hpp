#pragma once

#include "maicord/core/json_reader.hpp"
#include "maicord/protocol/encoding/base64.hpp"
#if defined(MAICORD_TOUCH_SHELL)
#include "maicord/protocol/http/rest.hpp"
#endif

namespace maicord {

inline constexpr u32 kRemoteAuthRsaBytes = 256;
inline constexpr u32 kRemoteAuthFingerprintBytes = 32;
inline constexpr u32 kRemoteAuthMaximumNonceBytes = 190;
inline constexpr u32 kRemoteAuthMaximumTicketBytes = 512;
inline constexpr u32 kRemoteAuthMaximumPacketBytes = 4096;
inline constexpr u32 kRemoteAuthMaximumUserPayloadBytes = 190;

enum class RemoteAuthPacketKind : u8 {
    none,
    hello,
    nonce_proof,
    pending_remote_init,
    pending_ticket,
    pending_login,
    cancel,
    heartbeat_ack,
};

struct RemoteAuthPacket {
    RemoteAuthPacketKind kind;
    u32 timeout_ms;
    u32 heartbeat_interval_ms;
    u32 text_bytes;
};

enum class RemoteAuthError : u8 {
    none,
    invalid_input,
    packet_too_large,
    scan_failed,
    invalid_json,
    duplicate_field,
    missing_field,
    invalid_field,
    output_too_small,
};

struct RemoteAuthDecodeResult {
    u32 error_offset;
    RemoteAuthError error;
    JsonScanError scan_error;
    JsonReadError read_error;
    Base64Error base64_error;

    constexpr bool ok() const noexcept { return error == RemoteAuthError::none; }
};

enum class RemoteAuthWriteError : u8 { none, invalid_input, output_too_small };

using RemoteAuthWriteResult = ByteResult<RemoteAuthWriteError>;

struct RemoteAuthUserPreview {
    u64 user_id;
    Utf8View username;
};

// Decodes one complete Remote Auth gateway v2 server packet. text receives the
// single packet-specific string: encrypted nonce, fingerprint, encrypted user
// payload, or login ticket. An unknown op gives kind none. The output packet
// and text remain untouched on failure.
RemoteAuthDecodeResult remote_auth_decode_server_packet(
    Utf8View body, Slice<u32> structural_scratch, u32 maximum_depth,
    Slice<char> text, RemoteAuthPacket* packet) noexcept;

// Reads the user ID and the username of the decrypted `id:discriminator:avatar:username` mobile preview. The
// discriminator and the avatar are not read, so their format does not matter. False, with preview untouched,
// without a nonzero decimal ID or a nonempty UTF-8 username; the username borrows the payload.
bool remote_auth_parse_user_preview(Utf8View payload, RemoteAuthUserPreview* preview) noexcept;

// Client gateway v2 packet writers. Inputs use the canonical wire encoding:
// padded standard Base64 for SPKI and unpadded Base64url for the decrypted
// nonce proof.
RemoteAuthWriteResult remote_auth_write_init(Utf8View encoded_public_key,
                                             Slice<char> output) noexcept;
RemoteAuthWriteResult remote_auth_write_nonce_proof(Utf8View nonce,
                                                    Slice<char> output) noexcept;
RemoteAuthWriteResult remote_auth_write_heartbeat(Slice<char> output) noexcept;

RemoteAuthWriteResult remote_auth_write_ticket_request(Utf8View ticket,
                                                       Slice<char> output) noexcept;
RemoteAuthWriteResult remote_auth_write_qr_url(Utf8View fingerprint,
                                               Slice<char> output) noexcept;
RemoteAuthDecodeResult remote_auth_decode_ticket_response(
    Utf8View body, Slice<u32> structural_scratch, u32 maximum_depth,
    Slice<char> encrypted_token, u32* encrypted_token_bytes) noexcept;

#if defined(MAICORD_TOUCH_SHELL)
// Scan QR Code: the signed-in phone answers for the account when another device shows Discord's login code
// (https://docs.discord.food/remote-authentication/mobile). The code is a link to /ra/<fingerprint>; Create Remote
// Auth Session sends the fingerprint and gets the session's handshake token, which Finish (the user said yes) or
// Cancel then sends.
inline constexpr u32 kRemoteAuthMaximumScannedFingerprintBytes = 256;
inline constexpr u32 kRemoteAuthMaximumHandshakeBytes = 2048;
inline constexpr u32 kRemoteAuthMobileMaximumTargetBytes = 48;
inline constexpr u32 kRemoteAuthMobileMaximumBodyBytes = kRemoteAuthMaximumHandshakeBytes + 32;
inline constexpr u64 kRemoteAuthMobileRouteBase = 0x52414D4F42000000ull; // "RAMOB"

enum class RemoteAuthMobileStep : u8 {
    session, // POST /users/@me/remote-auth {"fingerprint"}
    finish,  // POST /users/@me/remote-auth/finish {"handshake_token"}
    cancel,  // POST /users/@me/remote-auth/cancel {"handshake_token"}
};

// The token of an MFA verification (https://docs.discord.food/authentication#mfa-verification), at most this long.
inline constexpr u32 kRemoteAuthMobileMaximumMfaBytes = 1024;

struct RemoteAuthMobileRequest {
    RemoteAuthMobileStep step;
    Utf8View value; // the fingerprint (session) or the handshake token
    // Finish after Discord asked for MFA: the token /mfa/finish gave, sent as X-Discord-MFA-Authorization.
    Utf8View mfa;
};

// The fingerprint a login link names, as Discord's app reads one: a URL whose host is discord.com, discordapp.com or
// discordmerch.com or a subdomain of one (any letter case) and whose path is exactly /ra/ and one segment of
// letters, digits, '_' and '-'; any scheme, port, query and fragment. Empty for any other text. Borrows `text`.
Utf8View remote_auth_link_fingerprint(Utf8View text) noexcept;

// The request of a step: its route (one per step), target and JSON body. A value that is not a fingerprint or a
// handshake token as Discord writes them (visible ASCII without '"' or '\') writes nothing.
RestRouteKey remote_auth_mobile_route(RemoteAuthMobileStep step) noexcept;
RemoteAuthWriteResult remote_auth_mobile_write_target(RemoteAuthMobileStep step, Slice<char> output) noexcept;
RemoteAuthWriteResult remote_auth_mobile_write_body(const RemoteAuthMobileRequest& request,
                                                    Slice<char> output) noexcept;

// The handshake_token of Create Remote Auth Session's answer, copied into `token`. The answer's other fields are
// skipped.
RemoteAuthDecodeResult remote_auth_decode_handshake(Utf8View body, Slice<u32> structural_scratch, u32 maximum_depth,
                                                    Slice<char> token, u32* token_bytes) noexcept;
#endif

} // namespace maicord
