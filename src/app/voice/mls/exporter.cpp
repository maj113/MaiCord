#include "maicord/app/voice/mls/exporter.hpp"
#include "maicord/core/byte_order.hpp"
#include "../../shell/byte_views.hpp"

#include "maicord/core/memory.hpp"

namespace maicord {
namespace {
// The second step of the exporter: ExpandWithLabel(secret, "exported", Hash(context), output.count).
KdfResult exported(KdfSha256Workspace& workspace, ConstSlice<u8> secret, ConstSlice<u8> context,
                   Slice<u8> output) noexcept {
    u8 context_hash[32];
    auto result = sha256(workspace, {&context, 1}, {context_hash, 32});
    static constexpr u8 label[]{'e', 'x', 'p', 'o', 'r', 't', 'e', 'd'};
    if (result.ok())
        result = mls_expand_label(workspace, secret, {label, sizeof(label)}, {context_hash, 32}, output);
    return result;
}
}
// The exporter secret is 32 bytes; every caller exports 16.
KdfResult mls_export_secret(KdfSha256Workspace& workspace, ConstSlice<u8> exporter_secret,
                            ConstSlice<u8> label, ConstSlice<u8> context, Slice<u8> output) noexcept {
    u8 secret[32];
    auto result = mls_expand_label(workspace, exporter_secret, label, {}, {secret, 32});
    if (result.ok()) result = exported(workspace, {secret, 32}, context, output);
    secure_clear_bytes(secret, sizeof(secret));
    if (!result.ok()) secure_clear_bytes(output.data, output.count);
    return result;
}
KdfResult dave_export_media_secret(KdfSha256Workspace& workspace, ConstSlice<u8> exporter_secret,
                                   u8* media_secret) noexcept {
    return mls_expand_label(workspace, exporter_secret, text_bytes("Discord Secure Frames v0"), {},
                            {media_secret, 32});
}
KdfResult dave_export_media_seed(KdfSha256Workspace& workspace, ConstSlice<u8> media_secret, u64 user_id,
                                 Slice<u8> output) noexcept {
    if (!user_id) return {0, 0, KdfError::invalid_input};
    u8 context[8];
    byte_store_le64(context, user_id);
    const auto result = exported(workspace, media_secret, {context, 8}, {output.data, 16});
    if (!result.ok()) secure_clear_bytes(output.data, 16);
    return result;
}
}
