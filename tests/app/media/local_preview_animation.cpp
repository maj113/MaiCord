// Composer upload previews of an animated WebP show its first frame on its canvas, as a GIF's do. The still WebP
// paths refuse animation, so the strip showed its placeholder icon (a shipped bug):
//  - a lossless first frame at an offset lands exactly on its transparent canvas;
//  - a lossy first frame streams through the CPU VP8 path within the PSNR floor of its reference.
#include "../../support/media_fixture.hpp"
#include "../../support/psnr.hpp"
#include "../../support/test_check.hpp"
#include "maicord/app/media/account_media.hpp"
#include "maicord/app/media/local_draft_preview.hpp"
#include "maicord/core/byte_order.hpp"
#include "maicord/core/scratch_pages.hpp"
#include "maicord/media/core/asset.hpp"

namespace maicord {
namespace local_preview_animation_test {

// A 2x2 lossless VP8L image of half-transparent green (0, 255, 0, 128).
constexpr u8 kGreen2x2[15] = {0x2F, 0x01, 0x40, 0x00, 0x10, 0x07, 0xD0, 0xFF,
                              0x88, 0x02, 0x06, 0x22, 0xA2, 0xFF, 0x01};

// A 4x4 animated WebP whose one frame is kGreen2x2 at (2, 2); `out` holds 128 zeroed bytes.
u32 build_offset_animation(u8* out) noexcept {
    u32 at = 12;
    const auto chunk = [&](const char* tag, u32 bytes) noexcept {
        copy_bytes(out + at, tag, 4);
        byte_store_le32(out + at + 4, bytes);
        at += 8;
    };
    copy_bytes(out, "RIFF", 4);
    copy_bytes(out + 8, "WEBP", 4);
    chunk("VP8X", 10);
    out[at] = 0x12; // animation and alpha
    out[at + 4] = 3; // canvas width - 1
    out[at + 7] = 3; // canvas height - 1
    at += 10;
    chunk("ANIM", 6);
    at += 6;
    chunk("ANMF", 16 + 8 + 16);
    out[at] = 1;      // x / 2
    out[at + 3] = 1;  // y / 2
    out[at + 6] = 1;  // width - 1
    out[at + 9] = 1;  // height - 1
    out[at + 12] = 100;
    out[at + 15] = 2; // no blend
    at += 16;
    chunk("VP8L", sizeof(kGreen2x2));
    copy_bytes(out + at, kGreen2x2, sizeof(kGreen2x2));
    at += sizeof(kGreen2x2) + 1;
    byte_store_le32(out + 4, at - 8);
    return at;
}

bool decode(AccountMedia* media, ConstSlice<u8> encoded, u64 id, AccountMediaFrame* frame) noexcept {
    AccountMediaLocalPreviewRequest request{};
    request.snapshot.bytes = encoded.count;
    request.key = media_asset_local_draft_preview(id, 1u | kLocalDraftPreviewThumbnailVariant,
                                                  MediaAttachmentFormat::webp);
    request.owner_scope = 1;
    request.owner_generation = 1;
    return account_media_decode_local_preview(media, request, encoded).state == AccountMediaRequestState::ready &&
           account_media_take_frame(media, frame) && frame->kind == AccountMediaFrameKind::straight_rgba8 &&
           frame->width == 4 && frame->height == 4 && frame->bytes.count == 64;
}

void run() noexcept {
    AccountMedia* media = commit_pages<AccountMedia>();
    if (!media || !account_media_initialize(media).ok()) {
        check(false, "local preview: media lane initializes");
        return;
    }
    u8 encoded[512]{};
    AccountMediaFrame frame{};
    const u32 offset_bytes = build_offset_animation(encoded);
    bool exact = decode(media, {encoded, offset_bytes}, 1, &frame);
    for (u32 y = 0; exact && y < 4; ++y)
        for (u32 x = 0; x < 4; ++x) {
            const u32 expected = x >= 2 && y >= 2 ? 0x8000FF00u : 0;
            exact = exact && byte_load_le32(frame.bytes.data + (y * 4 + x) * 4) == expected;
        }
    check(exact, "local preview: an animated WebP's lossless first frame lands at its offset on a clear canvas");

    AnimatedWebpFixtureResult fixture{};
    u8 reference[64];
    // The opaque fixture's frames are the mixed fixture's lossy 4x4 frame.
    for (u32 i = 0; i < 16; ++i)
        byte_store_le32(reference + i * 4, mixed_animated_webp_fixture_canvas_rgba(1, i % 4, i / 4));
    const bool lossy = build_opaque_lossy_animated_webp_fixture({encoded, sizeof(encoded)}, &fixture) &&
                       decode(media, {encoded, fixture.encoded_bytes}, 2, &frame);
    check(lossy && psnr_db(frame.bytes.data, reference, sizeof(reference)) >= 48,
          "local preview: an animated WebP's lossy first frame decodes within 48 dB of its reference");
    check(account_media_stop(media, 5'000), "local preview: media lane stops");
    pages_release(media, sizeof(AccountMedia));
}

} // namespace local_preview_animation_test
} // namespace maicord

MAICORD_TEST_ENTRY(maicord_local_preview_animation_entry) {
    maicord::local_preview_animation_test::run();
    maicord::test_exit(maicord::g_failures, "maicord_local_preview_animation");
}
