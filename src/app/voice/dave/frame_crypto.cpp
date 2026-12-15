#include "maicord/app/voice/dave/frame_crypto.hpp"
#include "maicord/app/voice/dave/key_derivation.hpp"
#include "maicord/core/byte_order.hpp"
#include "maicord/core/memory.hpp"

namespace maicord {
AeadError dave_frame_open(const DaveFrameView& view, const AesGcmKey& key, DaveReplay& replay, u64 counter,
                          u8* output) noexcept {
    const u32 body = view.body_bytes, clear = view.clear_bytes;
    // With clear ranges the AAD goes to the output's head and the ciphertext after it, where it is decrypted in
    // place and then spread between the ranges (over the AAD, which the spread does not read).
    const u8* cipher = view.frame.data;
    if (clear) {
        dave_frame_gather(view, output, output + clear);
        cipher = output + clear;
    }
    u8 nonce[12]{};
    for (u32 i = 0; i != 4; ++i) nonce[8 + i] = static_cast<u8>(view.nonce >> (i * 8));
    const auto crypto =
        aes_gcm_decrypt(key, {nonce, 12}, {output, clear}, {cipher, body - clear},
                        {view.frame.data + body, kDaveFrameTagBytes}, {output + clear, body - clear});
    if (!crypto.ok()) return crypto.error;
    // The caller's dave_replay_can_accept judged this same counter against
    // this same state and nothing between wrote the replay (every output span
    // is disjoint from it), so the commit cannot refuse.
    dave_replay_commit(&replay, counter);
    if (clear) dave_frame_spread(view, output);
    return AeadError::none;
}

void dave_frame_sealer_initialize(DaveFrameSealer* sealer, const u8* seed) noexcept {
    copy_bytes(sealer->next_secret, seed, 16);
}
void dave_frame_sealer_release(DaveFrameSealer* sealer) noexcept {
    aes_gcm_release(&sealer->key);
    secure_clear_bytes(sealer, sizeof(*sealer));
}
namespace {
// Generations only move forward for a sender: steps the ratchet up to the one a
// nonce selects and installs its key, keeping no older keys. The sealer's secret
// advances only once the key is imported, so a failure retries from the same
// state. Runs once per 2^24 frames, kept out of the seal fast path.
__declspec(noinline) DaveSealError rotate_key(DaveFrameSealer& sealer, KdfSha256Workspace& workspace,
                                              u32 generation) noexcept {
    u8 secret[32], key[16];
    copy_bytes(secret, sealer.next_secret, 32);
    u32 next = sealer.next_generation;
    KdfResult derived{0, 0, KdfError::invalid_input}; // Ok only once the step for generation ran.
    for (; next <= generation; ++next) {
        derived = dave_ratchet_step(workspace, {secret, next ? 32u : 16u}, next, key, secret);
        if (!derived.ok()) break;
    }
    if (!derived.ok()) {
        secure_clear_bytes(secret, sizeof(secret));
        secure_clear_bytes(key, sizeof(key));
        return DaveSealError::derivation;
    }
    aes_gcm_release(&sealer.key);
    sealer.key_ready = false;
    const auto imported = aes_gcm_initialize(&sealer.key, {key, 16});
    secure_clear_bytes(key, sizeof(key));
    if (imported.ok()) {
        copy_bytes(sealer.next_secret, secret, 32);
        sealer.next_generation = next;
        sealer.key_ready = true;
    }
    secure_clear_bytes(secret, sizeof(secret));
    return imported.ok() ? DaveSealError::none : DaveSealError::crypto_failure;
}
}
DaveSealResult dave_frame_seal(DaveFrameSealer& sealer, KdfSha256Workspace& workspace, ConstSlice<u8> frame,
                               ConstSlice<DaveClearRange> ranges, Slice<u8> output) noexcept {
    if (sealer.truncated_nonce == ~u32{0}) return {0, DaveSealError::exhausted};
    const u32 nonce = sealer.truncated_nonce + 1, generation = nonce >> 24;
    u32 supplemental = kDaveFrameTagBytes + leb128_bytes(nonce) + 3, clear = 0;
    for (u32 i = 0; i != ranges.count; ++i) {
        supplemental += leb128_bytes(ranges[i].offset) + leb128_bytes(ranges[i].bytes);
        clear += ranges[i].bytes;
    }
    if (supplemental > 255) return {0, DaveSealError::invalid_input};
    if (output.count < supplemental || output.count - supplemental < frame.count)
        return {0, DaveSealError::output_capacity};
    if (!sealer.key_ready || sealer.next_generation != generation + 1)
        if (const auto error = rotate_key(sealer, workspace, generation); error != DaveSealError::none)
            return {0, error};
    u8 iv[12]{};
    for (u32 i = 0; i != 4; ++i) iv[8 + i] = static_cast<u8>(nonce >> (8 * i));
    const Slice<u8> tag{output.data + frame.count, kDaveFrameTagBytes};
    bool sealed = false;
    if (!ranges.count)
        sealed = aes_gcm_encrypt(sealer.key, {iv, 12}, {}, frame, {output.data, frame.count}, tag).ok();
    else {
        // The AAD goes to the output's head and the plaintext after it, where it is encrypted in place and then
        // spread between the ranges (over the AAD, which the spread does not read). The output holds plaintext only
        // while a seal fails.
        const DaveFrameView view{frame, ranges, frame.count, clear, nonce};
        u8* cipher = output.data + clear;
        dave_frame_gather(view, output.data, cipher);
        sealed = aes_gcm_encrypt(sealer.key, {iv, 12}, {output.data, clear}, {cipher, frame.count - clear},
                                 {cipher, frame.count - clear}, tag)
                     .ok();
        if (sealed) dave_frame_spread(view, output.data);
        else secure_clear_bytes(cipher, frame.count - clear);
    }
    if (!sealed) return {0, DaveSealError::crypto_failure};
    u8* suffix = output.data + frame.count + kDaveFrameTagBytes;
    suffix += leb128_write(suffix, nonce);
    for (u32 i = 0; i != ranges.count; ++i) {
        suffix += leb128_write(suffix, ranges[i].offset);
        suffix += leb128_write(suffix, ranges[i].bytes);
    }
    *suffix++ = static_cast<u8>(supplemental);
    *suffix++ = 0xfa;
    *suffix = 0xfa;
    sealer.truncated_nonce = nonce;
    return {frame.count + supplemental, DaveSealError::none};
}
}
