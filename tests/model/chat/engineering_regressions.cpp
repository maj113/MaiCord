#include "maicord/core/spsc_mailbox.hpp"
#include "maicord/core/memory.hpp"

namespace maicord {
namespace {

using Check = void (*)(bool, const char*) noexcept;

void test_mailbox_regressions(Check check) noexcept {
    // Deliberately non-power-of-two byte capacity: only descriptor capacity
    // is required to be a power of two by the shipping contract.
    SpscMailbox<u32, 4, 31> mailbox{};
    u8 payload[31]{};
    u8 output[33]{};
    bool exact = true;
    for (u32 offset = 0; offset < 31; ++offset) {
        for (u32 length = 0; length <= 31; ++length) {
            mailbox = SpscMailbox<u32, 4, 31>{};
            mailbox.payload_read_sequence = offset;
            mailbox.payload_write_sequence = offset;
            for (u32 i = 0; i < length; ++i) payload[i] = static_cast<u8>(i * 17u + offset);
            output[0] = 0xA5;
            output[length + 1] = 0x5A;
            u32 value = 0;
            const SpscMailboxResult pushed =
                spsc_mailbox_push(&mailbox, 123u, ConstSlice<u8>{payload, length});
            const SpscMailboxResult popped =
                spsc_mailbox_pop(&mailbox, &value, Slice<u8>{output + 1, length});
            exact = exact && pushed.ok() && popped.ok() && popped.payload_bytes == length && value == 123 &&
                    bytes_equal(output + 1, payload, length) && output[0] == 0xA5 &&
                    output[length + 1] == 0x5A;
        }
    }
    check(exact, "mailbox: 992 ring offset/length combinations preserve payload and guards");
    mailbox = SpscMailbox<u32, 4, 31>{};
    mailbox.read_sequence = static_cast<Atomic32>(0xFFFFFFFEu);
    mailbox.write_sequence = static_cast<Atomic32>(0xFFFFFFFEu);
    bool wrap = true;
    for (u32 i = 0; i < 20; ++i) {
        u32 value = ~0u;
        wrap = wrap && spsc_mailbox_push(&mailbox, i, ConstSlice<u8>{payload, 13}).ok() &&
               spsc_mailbox_pop(&mailbox, &value, Slice<u8>{output, 13}).ok() && value == i;
    }
    u32 value = 0;
    check(wrap && spsc_mailbox_pop(&mailbox, &value, Slice<u8>{output, 13}).error == SpscMailboxError::empty,
          "mailbox: 32-bit descriptor sequence wraps safely");
    spsc_mailbox_push(&mailbox, 17u, ConstSlice<u8>{payload, 5});
    const SpscMailboxResult too_small = spsc_mailbox_pop(&mailbox, &value, Slice<u8>{output, 4});
    const SpscMailboxResult retained = spsc_mailbox_pop(&mailbox, &value, Slice<u8>{output, 5});
    check(too_small.error == SpscMailboxError::output_too_small && too_small.payload_bytes == 5 &&
              retained.ok() && retained.payload_bytes == 5 && value == 17 &&
              spsc_mailbox_pop(&mailbox, &value, Slice<u8>{output, 5}).error == SpscMailboxError::empty,
          "mailbox: failed small output retains ownership until a large enough pop");

    // External records keep their payload outside the ring, in FIFO order
    // with ordinary records, and never move the ring's byte sequences.
    mailbox = SpscMailbox<u32, 4, 31>{};
    u8 outside[64]{};
    for (u32 i = 0; i < 64; ++i) outside[i] = static_cast<u8>(i * 3u + 1u);
    u8 large_output[64]{};
    const bool queued = spsc_mailbox_push(&mailbox, 1u, ConstSlice<u8>{payload, 7}).ok() &&
                        spsc_mailbox_push_external(&mailbox, 2u, 64).external &&
                        spsc_mailbox_push(&mailbox, 3u, ConstSlice<u8>{payload, 9}).ok();
    u32 first = 0, second = 0, third = 0;
    const SpscMailboxResult ordinary = spsc_mailbox_pop(&mailbox, &first, Slice<u8>{output, 7});
    const bool head = spsc_mailbox_head_external(mailbox);
    const u64 ring_read = static_cast<u64>(mailbox.payload_read_sequence);
    const SpscMailboxResult missing = spsc_mailbox_pop(&mailbox, &second, Slice<u8>{large_output, 64});
    const SpscMailboxResult small = spsc_mailbox_pop(&mailbox, &second, Slice<u8>{large_output, 63},
                                                     ConstSlice<u8>{outside, 64});
    const SpscMailboxResult copied = spsc_mailbox_pop(&mailbox, &second, Slice<u8>{large_output, 64},
                                                      ConstSlice<u8>{outside, 64});
    const u64 ring_after_external = static_cast<u64>(mailbox.payload_read_sequence);
    const SpscMailboxResult after = spsc_mailbox_pop(&mailbox, &third, Slice<u8>{output, 9});
    check(queued && ordinary.ok() && !ordinary.external && first == 1 && head &&
              missing.error == SpscMailboxError::corrupt && missing.external &&
              small.error == SpscMailboxError::output_too_small && small.payload_bytes == 64 &&
              copied.ok() && copied.external && second == 2 && bytes_equal(large_output, outside, 64) &&
              ring_after_external == ring_read && after.ok() && third == 3 &&
              bytes_equal(output, payload, 9) && !spsc_mailbox_head_external(mailbox) &&
              spsc_mailbox_pop(&mailbox, &third, Slice<u8>{output, 9}).error == SpscMailboxError::empty &&
              mailbox.payload_read_sequence == mailbox.payload_write_sequence,
          "mailbox: an external record is copied from its producer buffer in FIFO order outside the ring");
    u32 dropped = 0;
    const bool released_external = spsc_mailbox_push_external(&mailbox, 5u, 40).ok() &&
                                   spsc_mailbox_pop(&mailbox, &dropped, Slice<u8>{large_output, 64},
                                                    ConstSlice<u8>{outside, 64}).external &&
                                   dropped == 5 && mailbox.payload_read_sequence == mailbox.payload_write_sequence &&
                                   spsc_mailbox_pop(&mailbox, &dropped, Slice<u8>{output, 9}).error == SpscMailboxError::empty;
    check(released_external, "mailbox: popping an external record releases only its descriptor");
}

} // namespace

void test_mailbox_release_races(Check check) noexcept;
void test_responsiveness(Check check) noexcept;

void test_engineering_regressions(Check check) noexcept {
    test_mailbox_regressions(check);
    test_mailbox_release_races(check);
    test_responsiveness(check);
}

} // namespace maicord
