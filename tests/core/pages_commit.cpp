// pages_commit and pages_decommit on 4 KiB pieces of a reservation, as the arenas use them. On an Android device with
// 16 KiB pages the pieces are parts of one page (include/maicord/core/virtual_memory.hpp); elsewhere each is a page.
#include "maicord/core/virtual_memory.hpp"
#include "../support/test_output.hpp"

MAICORD_TEST_ENTRY(maicord_pages_commit_entry) {
    using namespace maicord;
    constexpr usize kPiece = 4096;
    u32 failures = 0;
    u8* base = static_cast<u8*>(pages_reserve(16 * kPiece));
    test_check(&failures, base != nullptr, "pages_reserve");
    // [4, 12) KiB: two pieces inside the first 16 KiB of the reservation.
    const bool committed = base && pages_commit(base + kPiece, 2 * kPiece);
    test_check(&failures, committed, "pages_commit of two 4 KiB pieces");
    if (committed) {
        for (usize at = kPiece; at < 3 * kPiece; ++at) base[at] = 0xA5;
        test_check(&failures, pages_decommit(base + 2 * kPiece, kPiece), "pages_decommit of the second piece");
        test_check(&failures, pages_commit(base + 2 * kPiece, kPiece), "pages_commit of the second piece again");
        test_check(&failures, test_filled(base + kPiece, kPiece, 0xA5), "the first piece keeps its bytes");
        test_check(&failures, test_filled(base + 2 * kPiece, kPiece, 0), "the second piece is zero again");
    }
    if (base) pages_release(base, 16 * kPiece);
    test_exit(failures, "pages_commit");
}
