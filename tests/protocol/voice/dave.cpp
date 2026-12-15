#include "maicord/protocol/voice/dave_frame.hpp"
#include "../../support/test_output.hpp"
#include "maicord/core/win32_kernel.hpp"
#include "maicord/protocol/voice/dave_replay.hpp"
#include "maicord/core/memory.hpp"

namespace maicord {
namespace {
using Check = void (*)(bool, const char*) noexcept;
#include "../../data/dave_frame_vectors.hpp"
bool filled(const void* bytes, u32 count, u8 value) noexcept {
    return test_filled(static_cast<const u8*>(bytes), count, value);
}
u32 fixture(u8* frame, u32 body, ConstSlice<u8> metadata) noexcept {
    memset(frame, 0x55, body);
    for (u32 i = 0; i != 8; ++i) frame[body + i] = static_cast<u8>(0xA0 + i);
    copy_bytes(frame + body + 8, metadata.data, metadata.count);
    frame[body + 8 + metadata.count] = static_cast<u8>(metadata.count + 11);
    frame[body + 9 + metadata.count] = frame[body + 10 + metadata.count] = 0xFA;
    return body + metadata.count + 11;
}
void vectors(Check check) noexcept {
    u8 frame[768], aad[768], cipher[768], expected_aad[768], expected_cipher[768], output[768], expected[768];
    DaveClearRange ranges[kDaveMaximumClearRanges];
    for (const auto& vector : dave_frames) {
        const u32 bytes = test_unhex(vector.wire, frame);
        const auto clear_bytes = test_unhex(vector.aad, expected_aad);
        const auto encrypted = test_unhex(vector.cipher, expected_cipher);
        const auto body = test_unhex(vector.reconstructed, expected);
        DaveFrameView view{};
        memset(ranges, 0xCC, sizeof(ranges));
        const bool parsed = dave_frame_parse({frame, bytes}, ranges, &view);
        check(parsed && view.nonce == vector.nonce && view.clear_ranges.count == vector.ranges &&
                  view.body_bytes == body && view.clear_bytes == clear_bytes && view.frame.data == frame &&
                  filled(ranges + vector.ranges,
                         (kDaveMaximumClearRanges - vector.ranges) * sizeof(DaveClearRange), 0xCC),
              "DAVE parser matches independently encoded metadata and borrows original frame");
        if (!parsed) continue;
        memset(aad, 0xCC, sizeof(aad));
        memset(cipher, 0xCC, sizeof(cipher));
        dave_frame_gather(view, aad, cipher);
        check(bytes_equal(aad, expected_aad, clear_bytes) && bytes_equal(cipher, expected_cipher, encrypted) &&
                  filled(aad + clear_bytes, sizeof(aad) - clear_bytes, 0xCC) &&
                  filled(cipher + encrypted, sizeof(cipher) - encrypted, 0xCC),
              "DAVE gather matches independent AAD/cipher partitions and preserves capacity tails");
        memset(output, 0xCC, sizeof(output));
        for (u32 i = 0; i != encrypted; ++i)
            output[clear_bytes + i] = cipher[i] ^ 0xA5; // Stand-in for authenticated plaintext.
        dave_frame_spread(view, output);
        check(bytes_equal(output, expected, body) && filled(output + body, sizeof(output) - body, 0xCC),
              "DAVE spread frame matches independent mixed clear/plaintext fixture");
    }
}
void invalid(Check check) noexcept {
    struct Case {
        const char* metadata;
        bool valid;
    };
    const Case cases[]{{"", false},
                       {"80", false},
                       {"00", true},
                       {"8000", true},
                       {"80808080808080808000", true},
                       {"8080808010", false},
                       {"ffffffffffffffffff01", false},
                       {"80808080808080808080", false},
                       {"0000", false},
                       {"000001", true},
                       {"000500", true},
                       {"000501", false},
                       {"000600", false},
                       {"000006", false},
                       {"0002020101", false},
                       {"0000040300", false},
                       {"00ffffffffffffffffff0100", false},
                       {"0000ffffffffffffffffff01", false}};
    u8 frame[512], metadata[256];
    DaveClearRange ranges[kDaveMaximumClearRanges];
    for (const auto& c : cases) {
        const auto n = test_unhex(c.metadata, metadata);
        const auto bytes = fixture(frame, 5, {metadata, n});
        DaveFrameView view{};
        view.nonce = 123;
        memset(ranges, 0xCC, sizeof(ranges));
        const bool parsed = dave_frame_parse({frame, bytes}, ranges, &view);
        check(parsed == c.valid &&
                  (c.valid || (view.nonce == 123 && filled(ranges, sizeof(ranges), 0xCC))),
              "DAVE malformed ULEB/range/footer boundaries preserve outputs");
        if (c.valid) {
            for (u32 prefix = 0; prefix < bytes; ++prefix) {
                DaveFrameView preserved{};
                preserved.nonce = 234;
                check(!dave_frame_parse({frame, prefix}, ranges, &preserved) &&
                          preserved.nonce == 234,
                      "DAVE incomplete frame prefixes never publish a view");
            }
        }
    }
    const u8 ranged[]{0, 0, 1, 4, 1};
    const auto bytes = fixture(frame, 5, {ranged, sizeof(ranged)});
    DaveFrameView view{};
    check(dave_frame_parse({frame, bytes}, ranges, &view), "DAVE footer fixture parses");
    const u8 silence[]{0xF8, 0xFF, 0xFE};
    check(!dave_frame_parse({silence, 3}, ranges, &view) && !dave_frame_parse({}, ranges, &view),
          "DAVE parser refuses unmarked input");
    frame[bytes - 3] = 255;
    check(!dave_frame_parse({frame, bytes}, ranges, &view),
          "DAVE supplemental size cannot precede the supplied frame");
    // Maximal count of zero-sized ranges reaches the actual one-byte suffix limit.
    clear_bytes(metadata, 243);
    const auto maximum_bytes = fixture(frame, 0, {metadata, 243});
    const bool maximal = dave_frame_parse({frame, maximum_bytes}, ranges, &view) &&
                         view.clear_ranges.count == kDaveMaximumClearRanges && !view.body_bytes;
    dave_frame_gather(view, nullptr, nullptr);
    check(maximal,
          "DAVE supports the complete wire-format clear-range count without a smaller implementation limit");
}
void guarded(Check check) noexcept {
    Win32SystemInfo info{};
    GetSystemInfo(info.native());
    const u32 page = info.dwPageSize;
    auto* memory =
        static_cast<u8*>(VirtualAlloc(nullptr, page * 3, MEM_RESERVE | MEM_COMMIT, PAGE_NOACCESS));
    DWORD previous = 0;
    const bool allocated = memory && VirtualProtect(memory + page, page, PAGE_READWRITE, &previous);
    check(allocated, "DAVE guard-page fixture allocation");
    if (allocated) {
        DaveClearRange ranges[kDaveMaximumClearRanges];
        DaveFrameView view{};
        for (u32 bytes = 0; bytes < 12; ++bytes) {
            auto* frame = memory + page;
            clear_bytes(frame, bytes);
            if (bytes >= 2) frame[bytes - 1] = frame[bytes - 2] = 0xFA;
            if (bytes >= 3) frame[bytes - 3] = 12;
            check(!dave_frame_parse({frame, bytes}, ranges, &view),
                  "DAVE short marked frame cannot read before its guarded start");
        }
        u8 source[768], aad[768], cipher[768];
        for (const auto& vector : dave_frames) {
            const auto bytes = test_unhex(vector.wire, source);
            auto* frame = memory + page * 2 - bytes;
            copy_bytes(frame, source, bytes);
            check(dave_frame_parse({frame, bytes}, ranges, &view),
                  "DAVE frame ending at a guard page parses without overread");
            dave_frame_gather(view, aad, cipher);
        }
    }
    if (memory) VirtualFree(memory, 0, MEM_RELEASE);
}
} // namespace
void test_dave_frame(Check check) noexcept {
    vectors(check);
    invalid(check);
    guarded(check);
}

namespace {
// Independent ordered-list model of libdave's missing-nonce deque policy.
// Deliberately uses linear lookup/front erasure, not the production ring/index.
struct Model {
    u64 largest, missing[1000];
    u32 count;
    bool initialized;
};
bool permits(const Model& model, u64 value) noexcept {
    if (value > kDaveMaximumFrameCounter) return false;
    if (!model.initialized || value > model.largest) return true;
    for (u32 i = 0; i != model.count; ++i)
        if (model.missing[i] == value) return true;
    return false;
}
void consume(Model& model, u64 value) noexcept {
    if (!model.initialized) {
        model.largest = value;
        model.initialized = true;
        return;
    }
    if (value > model.largest) {
        const auto missing = minimum<u64>(value - model.largest - 1, 1000);
        const auto drop = model.count + missing > 1000 ? model.count + missing - 1000 : 0;
        model.count -= static_cast<u32>(drop);
        for (u32 i = 0; drop && i != model.count; ++i) model.missing[i] = model.missing[i + drop];
        for (u64 next = value - missing; next != value; ++next) model.missing[model.count++] = next;
        model.largest = value;
    } else {
        u32 at = 0;
        while (at < model.count && model.missing[at] != value) ++at;
        if (at != model.count) {
            --model.count;
            for (; at != model.count; ++at) model.missing[at] = model.missing[at + 1];
        }
    }
}
void boundaries(Check check) noexcept {
    struct CounterCase {
        u32 oldest, truncated, generation;
        u64 value;
        bool valid;
    };
    const CounterCase cases[]{{0, 0, 0, 0, true},
                              {0, 0xFFFFFF, 0, 0xFFFFFF, true},
                              {0, 0x01000000, 1, 0x1000000, true},
                              {254, 0xFFFFFFFF, 255, 0xFFFFFFFF, true},
                              {255, 0, 256, 0x100000000, true},
                              {259, 0x03000001, 259, (u64{259} << 24) | 1, true},
                              {259, 0x02000001, 514, (u64{514} << 24) | 1, true},
                              {~u32{0}, ~u32{0}, ~u32{0}, kDaveMaximumFrameCounter, true},
                              {~u32{0}, 0, 0, 0, false}};
    for (const auto& c : cases) {
        DaveFrameCounter value{123, 456};
        check(dave_frame_counter(c.oldest, c.truncated, &value) == c.valid &&
                  (c.valid ? value.value == c.value && value.generation == c.generation
                           : value.value == 123 && value.generation == 456),
              "DAVE generation expansion preserves wrap/overflow and output boundaries");
    }
    DaveReplay replay{};
    check(dave_replay_can_accept(replay, 0) && dave_replay_commit(&replay, 0) &&
              !dave_replay_can_accept(replay, 0) && !dave_replay_commit(&replay, 0),
          "DAVE initial zero nonce is consumed exactly once");
    check(dave_replay_commit(&replay, 2) && dave_replay_can_accept(replay, 1),
          "DAVE creates an intervening gap");
    for (u64 counter = 3; counter != 100003; ++counter)
        if (!dave_replay_commit(&replay, counter)) {
            check(false, "DAVE contiguous advance");
            break;
        }
    check(dave_replay_can_accept(replay, 1) && dave_replay_commit(&replay, 1) && !dave_replay_can_accept(replay, 1),
          "DAVE retains old missing nonce through contiguous advance, unlike a sliding window");
    clear_bytes(&replay, sizeof(replay));
    check(dave_replay_commit(&replay, 50) && !dave_replay_can_accept(replay, 49) &&
              dave_replay_commit(&replay, 5000) &&
              !dave_replay_can_accept(replay, 3999) && dave_replay_can_accept(replay, 4000) &&
              dave_replay_can_accept(replay, 4999),
          "DAVE initial nonce creates no earlier gaps and a large jump retains exactly the latest 1000 "
          "holes");
    check(dave_replay_commit(&replay, 4500) && dave_replay_commit(&replay, 4000) &&
              dave_replay_commit(&replay, 4999) && !dave_replay_can_accept(replay, 4500) &&
              dave_replay_can_accept(replay, 4499) && dave_replay_can_accept(replay, 4501),
          "DAVE consumes middle/front/back gaps without dropping adjacent missing nonces");
    check(dave_replay_can_accept(replay, 900000) &&
              dave_replay_can_accept(replay, 5001),
          "DAVE preflight cannot advance state before successful authentication");
    check(dave_replay_commit(&replay, kDaveMaximumFrameCounter) &&
              !dave_replay_can_accept(replay, kDaveMaximumFrameCounter) &&
              dave_replay_can_accept(replay, kDaveMaximumFrameCounter - 1000) &&
              !dave_replay_can_accept(replay, kDaveMaximumFrameCounter - 1001),
          "DAVE maximum wide counter does not wrap");
}
void reference(Check check) noexcept {
    DaveReplay replay{};
    Model model{};
    u32 random = 0xA61D34B7;
    for (u32 step = 0; step != 20000; ++step) {
        random = random * 1664525u + 1013904223u;
        u64 candidate;
        switch (step % 7) {
        case 0:
            candidate = model.largest + 1;
            break;
        case 1:
            candidate = model.largest + (random % 1700) + 1;
            break;
        case 2:
            candidate = model.count ? model.missing[random % model.count] : model.largest;
            break;
        case 3:
            candidate = model.largest;
            break;
        case 4:
            candidate = random % (model.largest + 1);
            break;
        case 5:
            candidate = model.largest + 100000;
            break;
        default:
            candidate = model.count ? model.missing[model.count / 2] : 0;
            break;
        }
        const bool allowed = permits(model, candidate);
        check(dave_replay_can_accept(replay, candidate) == allowed,
              "DAVE replay preflight agrees with independent deque-policy model");
        // Simulate authentication failure without reporting success.
        if (step % 19 != 0 && step % 7 != 5) {
            check(dave_replay_commit(&replay, candidate) == allowed,
                  "DAVE replay commit agrees with independent model");
            if (allowed) consume(model, candidate);
        }
    }
}
} // namespace
void test_dave_replay(Check check) noexcept {
    boundaries(check);
    reference(check);
}
} // namespace maicord
