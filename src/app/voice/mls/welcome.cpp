#include "maicord/app/voice/mls/group.hpp"
#include "maicord/app/voice/mls/hpke.hpp"
#include "maicord/platform/crypto/aes_gcm.hpp"
#include "wire.hpp"

#include "maicord/core/memory.hpp"

namespace maicord {
namespace {
// GroupSecrets: joiner_secret, optional path_secret, empty PSK list.
inline u32 group_secrets_bytes(bool has_path) noexcept {
    return 1 + kMlsHashBytes + 1 + (has_path ? 1 + kMlsHashBytes : 0) + 1;
}
inline MlsStatus welcome_path_secret(const MlsTreeKemPrivate& state, u32 joiner, const u8** secret) noexcept {
    u32 ancestor = 0;
    if (const auto status = mls_tree_leaf_ancestor(state.leaf_index, joiner, &ancestor);
        status != MlsStatus::ok)
        return status;
    for (u32 i = 0; i != state.path_count; ++i)
        if (state.path_nodes[i] == ancestor) {
            *secret = state.path_secrets[i];
            return MlsStatus::ok;
        }
    return MlsStatus::malformed;
}
} // namespace

MlsStatus mls_welcome_write(KdfSha256Workspace& kdf, const MlsLocalCommit& local,
                            ConstSlice<MlsProposal> proposals, ConstSlice<u32> joiners,
                            const P256Key& signing, Slice<u8> group_info_scratch, Slice<u8> output,
                            u32* written) noexcept {
    *written = 0;
    // The proposals are the cache views the Commit was made from; the cache
    // does not change while the Commit is pending, so its Adds are the joiners.
    const auto& successor = local.successor;
    const bool has_path = local.has_path;
    u32 add = 0, info_bytes = 0;
    if (const auto status = mls_group_info_write(kdf, successor.context, successor.tree,
                                                 successor.epoch.confirmation_tag,
                                                 successor.tree_private.leaf_index, signing,
                                                 group_info_scratch, &info_bytes);
        status != MlsStatus::ok)
        return status;
    MlsWipe info_wipe{group_info_scratch.data, info_bytes};
    const u32 encrypted_info = info_bytes + kAesGcmTagBytes;
    const u32 sealed_secrets = group_secrets_bytes(has_path) + 16;
    const u32 one_entry =
        1 + kMlsHashBytes + 2 + kMlsPointBytes + mls_varint_size(sealed_secrets) + sealed_secrets;
    const u64 entries = u64{joiners.count} * one_entry;
    if (entries > 0x3fffffffu || encrypted_info > 0x3fffffffu)
        return MlsStatus::buffer_too_small;
    const u32 info_offset = 2 + mls_varint_size(static_cast<u32>(entries)) + static_cast<u32>(entries) +
                            mls_varint_size(encrypted_info);
    const u64 required = u64{info_offset} + encrypted_info;
    if (required > kMlsMaxWelcomeBytes || output.count < required)
        return MlsStatus::buffer_too_small;
    // GroupInfo key and nonce come from this epoch's welcome_secret (RFC 9420 8).
    u8 key[16], nonce[kAesGcmNonceBytes];
    MlsWipe key_wipe{key, sizeof(key)}, nonce_wipe{nonce, sizeof(nonce)};
    auto status = mls_status(mls_expand_label(kdf, {successor.epoch.welcome_secret, kMlsHashBytes},
                                              text_bytes("key"), {}, {key, sizeof(key)}));
    if (status == MlsStatus::ok)
        status = mls_status(mls_expand_label(kdf, {successor.epoch.welcome_secret, kMlsHashBytes},
                                             text_bytes("nonce"), {}, {nonce, sizeof(nonce)}));
    AesGcmKey cipher{};
    if (status == MlsStatus::ok && !aes_gcm_initialize(&cipher, {key, sizeof(key)}).ok())
        status = MlsStatus::crypto_failure;
    if (status == MlsStatus::ok &&
        !aes_gcm_encrypt(cipher, {nonce, sizeof(nonce)}, {}, {group_info_scratch.data, info_bytes},
                         {output.data + info_offset, info_bytes},
                         {output.data + info_offset + info_bytes, kAesGcmTagBytes})
             .ok())
        status = MlsStatus::crypto_failure;
    aes_gcm_release(&cipher);
    if (status != MlsStatus::ok)
        return status;
    MlsWriter writer{output};
    writer.integer(2, 2);
    writer.varint(static_cast<u32>(entries));
    u8 secrets[1 + kMlsHashBytes + 1 + 1 + kMlsHashBytes + 1], kem_output[kMlsPointBytes],
        sealed[sizeof(secrets) + 16];
    MlsWipe secrets_wipe{secrets, sizeof(secrets)};
    add = 0;
    for (u32 i = 0; status == MlsStatus::ok && i != proposals.count; ++i) {
        if (proposals[i].type != kMlsProposalAdd)
            continue;
        const u8* path_secret = nullptr;
        if (has_path)
            status = welcome_path_secret(successor.tree_private, joiners[add], &path_secret);
        MlsWriter plain{{secrets, sizeof(secrets)}};
        plain.vector(successor.epoch.joiner_secret, kMlsHashBytes);
        plain.integer(has_path ? 1 : 0, 1);
        if (has_path)
            plain.vector(path_secret, kMlsHashBytes);
        plain.varint(0);
        if (status == MlsStatus::ok && (!plain.ok() || plain.used != group_secrets_bytes(has_path)))
            status = MlsStatus::malformed;
        if (status == MlsStatus::ok) {
            const auto encrypted = mls_encrypt_with_label(
                kdf, {proposals[i].added.init_key, kMlsPointBytes}, text_bytes("Welcome"),
                {output.data + info_offset, encrypted_info}, {secrets, plain.used},
                {kem_output, kMlsPointBytes}, {sealed, sizeof(sealed)});
            if (!encrypted.ok() || encrypted.bytes != sealed_secrets)
                status = MlsStatus::crypto_failure;
        }
        writer.vector(proposals[i].added.reference, kMlsHashBytes);
        writer.vector(kem_output, kMlsPointBytes);
        writer.vector(sealed, sealed_secrets);
        ++add;
    }
    writer.varint(encrypted_info);
    if (status == MlsStatus::ok)
        status = writer.status;
    if (status == MlsStatus::ok && writer.used != info_offset)
        status = MlsStatus::malformed;
    if (status != MlsStatus::ok)
        return status;
    *written = static_cast<u32>(required);
    return MlsStatus::ok;
}
} // namespace maicord
