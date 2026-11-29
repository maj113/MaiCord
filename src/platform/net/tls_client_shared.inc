// The parts of tls_client.hpp that are the same on both systems, included inside namespace maicord by
// src/platform/net/tls_client.cpp (Schannel) and src/platform/net/linux/tls_client.cpp (OpenSSL) before their own
// code. Each system defines the four steps declared here; the entry points below check the arguments and call them.
namespace {

// The statuses of misuse and of a short output buffer: Schannel's SEC_E_INVALID_TOKEN and SEC_E_BUFFER_TOO_SMALL,
// which the Linux client reports too, so the logs of both systems read the same.
constexpr i32 kStatusInvalidArgument = static_cast<i32>(0x80090308u);
constexpr i32 kStatusBufferTooSmall = static_cast<i32>(0x80090321u);

TlsHandshakeStep handshake_failure(i32 status) noexcept {
    return TlsHandshakeStep{0, 0, status, TlsHandshakeState::failed};
}

TlsDecryptResult decrypt_failure(u32 consumed, i32 status) noexcept {
    return TlsDecryptResult{{nullptr, 0}, consumed, status, TlsDecryptState::failed};
}

// Each has one caller below and is inlined into it, so an entry point is one function as before the split.
__forceinline TlsResult start_client(TlsClient* client) noexcept;
__forceinline TlsHandshakeStep handshake_step(TlsClient* client, ConstSlice<u8> incoming, Slice<u8> outgoing) noexcept;
// `plaintext` holds `bytes` bytes, at most one record, and `output` has room for its record.
__forceinline TlsResult encrypt_record(TlsClient* client, ConstSlice<ConstSlice<u8>> plaintext, u32 bytes,
                                       Slice<u8> output, u32* produced) noexcept;
__forceinline TlsDecryptResult decrypt_record(TlsClient* client, Slice<u8> encrypted) noexcept;

} // namespace

TlsResult tls_client_initialize(TlsClient* client, const wchar_t* server_name) noexcept {
    if (!server_name[0]) {
        return TlsResult{kStatusInvalidArgument};
    }
    reset_value<TlsClient>(client);
    client->server_name = server_name;
    return start_client(client);
}

TlsHandshakeStep tls_client_handshake(TlsClient* client, ConstSlice<u8> incoming, Slice<u8> outgoing) noexcept {
    // The TLS stream and the Gateway give their client member, their readable queue and their handshake buffer. Each
    // step refuses a token larger than that buffer (kStatusBufferTooSmall).
    if (!client->credentials_valid || client->handshake_complete) {
        return handshake_failure(kStatusInvalidArgument);
    }
    if (client->context_valid && incoming.count == 0) {
        return TlsHandshakeStep{0, 0, kTlsStatusIncomplete, TlsHandshakeState::need_receive};
    }
    return handshake_step(client, incoming, outgoing);
}

TlsResult tls_client_encrypt_spans(TlsClient* client, ConstSlice<ConstSlice<u8>> plaintext, Slice<u8> output,
                                   u32* produced) noexcept {
    // The TLS stream and the Gateway give their client member, a record buffer and at least one byte of plaintext
    // in spans with data.
    *produced = 0;
    if (!client->handshake_complete) {
        return TlsResult{kStatusInvalidArgument};
    }
    // At most 2^32-1 spans of at most 2^32-1 bytes each: the u64 sum cannot wrap.
    u64 plaintext_bytes = 0;
    for (u32 span = 0; span < plaintext.count; ++span)
        plaintext_bytes += plaintext[span].count;
    if (plaintext_bytes > client->stream_sizes.cbMaximumMessage) {
        return TlsResult{kStatusInvalidArgument};
    }
    const u64 required = static_cast<u64>(client->stream_sizes.cbHeader) + plaintext_bytes + client->stream_sizes.cbTrailer;
    if (required > output.count) {
        return TlsResult{kStatusBufferTooSmall};
    }
    return encrypt_record(client, plaintext, static_cast<u32>(plaintext_bytes), output, produced);
}

TlsDecryptResult tls_client_decrypt(TlsClient* client, Slice<u8> encrypted) noexcept {
    // Every reader gives its client member and the nonempty readable part of its encrypted queue.
    if (!client->handshake_complete) {
        return decrypt_failure(0, kStatusInvalidArgument);
    }
    return decrypt_record(client, encrypted);
}
