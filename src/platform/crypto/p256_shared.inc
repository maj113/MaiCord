// The parts of p256.hpp that are the same on both systems, included inside namespace maicord by
// src/platform/crypto/p256.cpp (Windows) and src/platform/crypto/openssl/p256.cpp. Each defines import and export_key
// for its system library.

namespace {

// The argument checks of the P-256 calls: they run before any key object is created or used. Every caller gives a key
// it owns and slices of its own arrays or parsed input.
bool scalar_valid(ConstSlice<u8> scalar) noexcept {
    static constexpr u8 order[]{0xff, 0xff, 0xff, 0xff, 0,    0,    0,    0,    0xff, 0xff, 0xff,
                                0xff, 0xff, 0xff, 0xff, 0xff, 0xbc, 0xe6, 0xfa, 0xad, 0xa7, 0x17,
                                0x9e, 0x84, 0xf3, 0xb9, 0xca, 0xc2, 0xfc, 0x63, 0x25, 0x51};
    u32 borrow = 0, nonzero = 0;
    for (u32 i = 32; i != 0;) {
        --i;
        const u32 value = scalar.data[i];
        nonzero |= value;
        borrow = (value - order[i] - borrow) >> 31;
    }
    return nonzero && borrow;
}
// Shape only: the system crypto library validates curve membership and coordinate bounds on import.
bool public_valid(ConstSlice<u8> point) noexcept {
    if (point.count != 65 || point.data[0] != 4)
        return false;
    u32 nonzero = 0;
    for (u32 i = 1; i != 65; ++i)
        nonzero |= point.data[i];
    return nonzero != 0;
}
// The MLS and DAVE callers give their own fixed arrays, never a key object or the other argument.
P256Result destination(const P256Key& key, Slice<u8> output, u32 needed) noexcept {
    if (!key.handle)
        return {0, 0, P256Error::not_initialized};
    if (output.count < needed)
        return {0, 0, P256Error::output_capacity};
    return {};
}
// p256_ecdh's checks: an initialized ECDH key with its private half, an ECDH peer, and 32 output bytes.
P256Result ecdh_arguments(const P256Key& key, const P256Key& peer, Slice<u8> output) noexcept {
    const P256Result result = destination(key, output, 32);
    if (!result.ok())
        return result;
    if (!peer.handle)
        return {0, 0, P256Error::not_initialized};
    if (key.kind != P256Kind::ecdh || peer.kind != P256Kind::ecdh)
        return {0, 0, P256Error::wrong_kind};
    if (!key.has_private)
        return {0, 0, P256Error::private_required};
    return result;
}
// p256_sign_digest's checks: an ECDSA key with its private half, a 32-byte digest and 64 signature bytes.
P256Result sign_arguments(const P256Key& key, ConstSlice<u8> digest, Slice<u8> signature) noexcept {
    const P256Result result = destination(key, signature, 64);
    if (!result.ok())
        return result;
    if (key.kind != P256Kind::ecdsa)
        return {0, 0, P256Error::wrong_kind};
    if (!key.has_private)
        return {0, 0, P256Error::private_required};
    if (digest.count != 32)
        return {0, 0, P256Error::invalid_input};
    return result;
}

// The system's key import and export, defined by the including file.
P256Result import(P256Key* key, P256Kind kind, ConstSlice<u8> point, ConstSlice<u8> scalar, bool private_key) noexcept;
P256Result export_key(const P256Key& key, Slice<u8> output, bool private_key) noexcept;

} // namespace

// A system-RNG scalar in [1,n) imported as a private key: the library derives the public point once. On Windows,
// BCryptFinalizeKeyPair also self-tests the pair.
P256Result p256_generate(P256Key* key, P256Kind kind) noexcept {
    if (key->handle)
        return {0, 0, P256Error::invalid_input};
    u8 scalar[32];
    P256Result result{0, 0, P256Error::platform_failure};
    // Rejection sampling: an out-of-range scalar has probability 2^-32.
    for (u32 attempt = 0; attempt != 8; ++attempt) {
        const auto random = secure_random_fill({scalar, 32});
        if (!random.ok()) {
            result = {0, random.platform_status, P256Error::platform_failure};
            break;
        }
        if (scalar_valid({scalar, 32})) {
            result = import(key, kind, {}, {scalar, 32}, true);
            break;
        }
    }
    secure_clear_bytes(scalar, sizeof(scalar));
    return result;
}

P256Result p256_import_public(P256Key* key, P256Kind kind, ConstSlice<u8> point) noexcept {
    return import(key, kind, point, {}, false);
}

P256Result p256_import_private(P256Key* key, P256Kind kind, ConstSlice<u8> scalar, ConstSlice<u8> point) noexcept {
    return import(key, kind, point, scalar, true);
}

P256Result p256_export_public(const P256Key& key, Slice<u8> output) noexcept {
    return export_key(key, output, false);
}

P256Result p256_export_private(const P256Key& key, Slice<u8> output) noexcept {
    return export_key(key, output, true);
}
