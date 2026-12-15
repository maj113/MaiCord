#include "maicord/app/voice/dave/receive_sender.hpp"
#include "maicord/core/memory.hpp"
#include "../../../support/test_output.hpp"
#include "maicord/core/win32_kernel.hpp"

namespace maicord {
namespace {
using Check = void (*)(bool, const char*) noexcept;
#include "../../../data/dave_sender_vectors.hpp"
constexpr u64 user = 202;
void seed(u32 epoch, u8* output) noexcept {
    for (u32 i = 0; i != 16; ++i) output[i] = static_cast<u8>(i + epoch * 31);
}
u32 wire(Check check, u32 epoch, u32 counter, u8* output) noexcept {
    for (const auto& vector : sender_vectors)
        if (vector.epoch == epoch && vector.counter == counter) return test_unhex(vector.wire, output);
    check(false, "DAVE sender fixture exists");
    return 0;
}
void correct(Check check, const DaveSenderOpenResult& result, u32 epoch, const u8* output) noexcept {
    bool matched = result.ok() && result.bytes == 48 && result.epoch == DaveEpochError::none;
    for (u32 i = 0; i != 48 && matched; ++i) matched = output[i] == static_cast<u8>(i * 17 + epoch * 7 + 9);
    check(matched, "DAVE sender authenticates/reconstructs independent mixed-clear epoch fixture");
}
void transition(Check check, DaveReceiveSender& sender, u32 epoch, u64 revision, u64 now, u64 grace) noexcept {
    u8 material[16];
    seed(epoch, material);
    check(dave_receive_sender_transition(sender, revision, {material, 16}, now, grace) ==
              DaveSenderError::none,
          "DAVE sender transition initializes replacement before publishing");
}
DaveSenderOpenResult open(Check check, DaveReceiveSender& sender, KdfSha256Workspace& workspace, u32 epoch,
                          u32 counter, u64 now) noexcept {
    u8 frame[64], output[64];
    const u32 size = wire(check, epoch, counter, frame);
    memset(output, 0xa5, sizeof(output));
    const auto result = dave_receive_sender_open(sender, workspace, {frame, size}, now, {output, 64});
    if (result.ok()) correct(check, result, epoch, output);
    check(test_filled(output + 48, 16, 0xa5), "DAVE sender attempts preserve output excess capacity");
    return result;
}
void transitions(Check check, KdfSha256Workspace& workspace) noexcept {
    DaveReceiveSender sender{};
    check(dave_receive_sender_initialize(&sender, user, 0) == DaveSenderError::none,
          "DAVE sender identity initialization");
    transition(check, sender, 0, 1, 0, 100);
    auto result = open(check, sender, workspace, 0, 1, 0);
    check(result.ok(), "DAVE first sender epoch succeeds directly");
    transition(check, sender, 1, 2, 10, 100);
    result = open(check, sender, workspace, 0, 2, 20);
    check(result.ok(), "DAVE authenticates a reordered frame of the older epoch");
    result = open(check, sender, workspace, 1, 1, 20);
    check(result.ok(), "DAVE same nonce in distinct epoch has independent replay state");
    check(!open(check, sender, workspace, 0, 2, 20).ok(),
          "DAVE old epoch duplicate remains rejected after transition");
    u8 material[16];
    seed(2, material);
    transition(check, sender, 2, 3, 50, 100);
    check(sender.count == 3 && sender.next_expiry_ms == 150,
          "DAVE successful transition refreshes grace for all live previous epochs");
    result = open(check, sender, workspace, 0, 3, 120);
    check(result.ok(), "DAVE oldest live epoch receives refreshed transition grace");
    check(dave_receive_sender_collect(sender, 150) == DaveSenderError::none && sender.count == 3,
          "DAVE collect retains epochs at inclusive expiry boundary");
    check(dave_receive_sender_collect(sender, 151) == DaveSenderError::none && sender.count == 1,
          "DAVE collect releases expired epochs even without media delivery");
    check(!open(check, sender, workspace, 0, 4, 151).ok(),
          "DAVE expired epoch cannot authenticate later frame");
    check(dave_receive_sender_transition(sender, 2, {material, 16}, 151, 100) ==
                  DaveSenderError::stale_transition &&
              sender.count == 1,
          "DAVE stale transition cannot resurrect removed epoch or reset replay");
    check(dave_receive_sender_retire(sender, 4, 160, 20) == DaveSenderError::none,
          "DAVE keyless transition starts final retirement grace");
    result = open(check, sender, workspace, 2, 1, 180);
    check(result.ok(), "DAVE current epoch remains usable through retirement grace");
    check(dave_receive_sender_collect(sender, 181) == DaveSenderError::none && !sender.count &&
              sender.next_expiry_ms == ~u64{0},
          "DAVE retirement leaves no keys or idle expiry deadline");
    check(open(check, sender, workspace, 2, 2, 181).error == DaveSenderError::no_epoch,
          "DAVE keyless retirement does not authorize plaintext");
    check(dave_receive_sender_retire(sender, 4, 181, 100) == DaveSenderError::stale_transition,
          "DAVE transition revision survives removal of all epoch nodes");
    dave_receive_sender_release(&sender);
    check(!sender.newest && !sender.count && !sender.latest_revision,
          "DAVE sender teardown retires identity, revisions, replay and keys");
    dave_receive_sender_release(&sender);
}
void boundaries(Check check, KdfSha256Workspace& workspace) noexcept {
    DaveReceiveSender sender{};
    check(dave_receive_sender_initialize(&sender, user, 0) == DaveSenderError::none,
          "DAVE boundary sender init");
    transition(check, sender, 0, 65535, 0, 10);
    transition(check, sender, 1, 65536, 1, 10);
    u8 frame[64], output[64], material[16];
    seed(2, material);
    check(dave_receive_sender_collect(sender, 0) == DaveSenderError::invalid_time,
          "DAVE sender rejects rollback across epoch clocks");
    const u64 expires = sender.next_expiry_ms;
    check(dave_receive_sender_transition(sender, 65536, {material, 16}, 2, 1000) ==
                  DaveSenderError::stale_transition &&
              sender.next_expiry_ms == expires,
          "DAVE duplicate revision cannot refresh grace or create a fresh replay owner");
    check(dave_receive_sender_collect(sender, 12) == DaveSenderError::none && sender.count == 1,
          "DAVE old epoch collection after the expiry");
    transition(check, sender, 2, 65537, 13, 100);
    check(sender.count == 2, "DAVE next transition does not resurrect expired/collected old epoch");
    wire(check, 0, 2, frame);
    check(!dave_receive_sender_open(sender, workspace, {frame, 64}, 14, {output, 64}).ok(),
          "DAVE no retained key can authenticate removed epoch");
    dave_receive_sender_release(&sender);
}
void many_epochs(Check check, KdfSha256Workspace& workspace) noexcept {
    DaveReceiveSender sender{};
    check(dave_receive_sender_initialize(&sender, user, 0) == DaveSenderError::none,
          "DAVE many-epoch sender init");
    for (u32 i = 0; i != 12; ++i) transition(check, sender, i, i + 1, i, 100);
    const auto result = open(check, sender, workspace, 0, 1, 20);
    check(sender.count == 12 && result.ok(),
          "DAVE retained epochs do not inherit a reference implementation's unrelated eight "
          "staged-transition slot cap");
    check(dave_receive_sender_collect(sender, 112) == DaveSenderError::none && sender.count == 1,
          "DAVE collection releases a batch of obsolete epochs");
    dave_receive_sender_release(&sender);
}
void guarded_retry(Check check, KdfSha256Workspace& workspace) noexcept {
    Win32SystemInfo info{};
    GetSystemInfo(info.native());
    u8* pages[2]{};
    bool ready = true;
    for (auto& page : pages) {
        page = static_cast<u8*>(
            VirtualAlloc(nullptr, info.dwPageSize * 2, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        DWORD previous = 0;
        ready = ready && page &&
                VirtualProtect(page + info.dwPageSize, info.dwPageSize, PAGE_NOACCESS, &previous);
    }
    check(ready, "DAVE sender immutable source/exact output guard pages");
    DaveReceiveSender sender{};
    if (ready) {
        check(dave_receive_sender_initialize(&sender, user, 0) == DaveSenderError::none,
              "DAVE guarded sender init");
        transition(check, sender, 0, 1, 0, 100);
        transition(check, sender, 1, 2, 1, 100);
        auto* input = pages[0] + info.dwPageSize - 64;
        auto* output = pages[1] + info.dwPageSize - 48;
        wire(check, 0, 1, input);
        u8 original[64];
        copy_bytes(original, input, 64);
        DWORD previous = 0;
        check(VirtualProtect(pages[0], info.dwPageSize, PAGE_READONLY, &previous) != 0,
              "DAVE sender source page is read-only");
        const auto result = dave_receive_sender_open(sender, workspace, {input, 64}, 2, {output, 48});
        correct(check, result, 0, output);
        check(bytes_equal(original, input, 64),
              "DAVE multi-epoch retry respects exact guarded buffers and immutable source");
    }
    dave_receive_sender_release(&sender);
    for (auto* page : pages)
        if (page) VirtualFree(page, 0, MEM_RELEASE);
}
void expired_transition(Check check, KdfSha256Workspace& workspace) noexcept {
    DaveReceiveSender sender{};
    check(dave_receive_sender_initialize(&sender, user, 0) == DaveSenderError::none,
          "DAVE no-media transition sender init");
    transition(check, sender, 0, 1, 0, 1);
    transition(check, sender, 1, 2, 1, 1);
    // No collect call or frame arrives before the next transition. Elapsed
    // old epochs must be removed before refreshing grace for live epochs.
    transition(check, sender, 2, 3, 3, 10);
    check(sender.count == 2 && sender.next_expiry_ms == 13,
          "DAVE transition itself collects expired nodes before renewing grace");
    check(!open(check, sender, workspace, 0, 1, 3).ok(),
          "DAVE transition cannot revive expired old key without media");
    const auto result = open(check, sender, workspace, 1, 1, 3);
    check(result.ok(), "DAVE live previous epoch receives new grace after idle transition");
    u8 plain[3]{0xf8, 0xff, 0xfe}, output[3];
    const auto rejected = dave_receive_sender_open(sender, workspace, {plain, 3}, 3, {output, 3});
    check(rejected.error == DaveSenderError::invalid_frame,
          "DAVE encrypted sender API never silently treats plaintext/silence as authenticated");
    dave_receive_sender_release(&sender);
}
// The largest DAVE group: every remote member has an epoch and a key, and a transition gives each a second
// epoch for the grace period.
void largest_group(Check check, KdfSha256Workspace& workspace) noexcept {
    constexpr u32 kSenders = 1023; // kDaveMaxMembers less our own leaf.
    static DaveReceiveSender senders[kSenders];
    u8 old_seed[16], new_seed[16], old_frame[64], new_frame[64], output[64];
    seed(0, old_seed);
    seed(1, new_seed);
    const u32 old_bytes = wire(check, 0, 1, old_frame), new_bytes = wire(check, 1, 1, new_frame);
    u32 keyed = 0, renewed = 0;
    for (u32 i = 0; i != kSenders; ++i) {
        auto& sender = senders[i];
        dave_receive_sender_initialize(&sender, 1000 + i, 0);
        const bool installed =
            dave_receive_sender_transition(sender, 1, {old_seed, 16}, 0, 100) == DaveSenderError::none;
        keyed += installed &&
                 dave_receive_sender_open(sender, workspace, {old_frame, old_bytes}, 1, {output, 64}).ok();
    }
    for (auto& sender : senders) {
        const bool installed =
            dave_receive_sender_transition(sender, 2, {new_seed, 16}, 2, 100) == DaveSenderError::none;
        renewed += installed && sender.count == 2 &&
                   dave_receive_sender_open(sender, workspace, {new_frame, new_bytes}, 3, {output, 64}).ok();
    }
    check(keyed == kSenders && renewed == kSenders,
          "DAVE keys every member of the largest group and keeps both epochs through a transition");
    for (auto& sender : senders) dave_receive_sender_release(&sender);
}
} // namespace
void test_dave_receive_sender(Check check) noexcept {
    KdfSha256Workspace workspace{};
    check(kdf_sha256_initialize(&workspace).ok(), "DAVE sender shared KDF workspace");
    if (!workspace.storage.data) return;
    transitions(check, workspace);
    boundaries(check, workspace);
    many_epochs(check, workspace);
    guarded_retry(check, workspace);
    expired_transition(check, workspace);
    largest_group(check, workspace);
    kdf_sha256_release(&workspace);
}
} // namespace maicord
