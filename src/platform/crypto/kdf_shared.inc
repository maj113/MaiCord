// The parts of hkdf_sha256.hpp that are the same on both systems, included inside namespace maicord by
// src/platform/crypto/hkdf_sha256.cpp (Windows) and src/platform/crypto/openssl/kdf_sha256.cpp. Each defines
// calculate for its system library.

namespace {

KdfResult result(KdfError error, u32 bytes = 0, i32 status = 0) noexcept {
    return {bytes, status, error};
}

// One SHA-256 (keyed: HMAC) of `prefix` and `parts`, or with `expand` the HKDF-Expand of them, into `output`.
KdfResult calculate(KdfSha256Workspace& workspace, ConstSlice<u8> key, ConstSlice<ConstSlice<u8>> parts,
                    Slice<u8> output, bool expand, bool keyed = true, ConstSlice<u8> prefix = {}) noexcept;

} // namespace

KdfResult sha256(KdfSha256Workspace& workspace, ConstSlice<ConstSlice<u8>> parts, Slice<u8> output) noexcept {
    return calculate(workspace, {}, parts, output, false, false);
}

KdfResult hmac_sha256_prefixed(KdfSha256Workspace& workspace, ConstSlice<u8> key, ConstSlice<u8> prefix,
                               ConstSlice<ConstSlice<u8>> parts, Slice<u8> output) noexcept {
    return calculate(workspace, key, parts, output, false, true, prefix);
}

KdfResult hkdf_sha256_expand(KdfSha256Workspace& workspace, ConstSlice<u8> prk, ConstSlice<ConstSlice<u8>> info,
                             Slice<u8> output) noexcept {
    return calculate(workspace, prk, info, output, true);
}
