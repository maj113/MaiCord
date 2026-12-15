#include "../support/test_main_shared.hpp"

#include "maicord/core/utf.hpp"
#include "maicord/core/virtual_memory.hpp"
#include "maicord/sys/crt_extra.hpp"
#if defined(_WIN32)
#include "maicord/platform/crypto/secure_buffer.hpp"
#endif

namespace maicord {
namespace {

using RuntimeCopyFunction = void*(__cdecl*)(void*, const void*, size_t);
using RuntimeSetFunction = void*(__cdecl*)(void*, int, size_t);
RuntimeCopyFunction volatile g_runtime_copy = &memcpy;
RuntimeCopyFunction volatile g_runtime_move = &memmove;
RuntimeSetFunction volatile g_runtime_set = &memset;
alignas(64) u8 g_runtime_reference[4096];
alignas(64) u8 g_runtime_candidate[4096];
alignas(64) u8 g_runtime_temporary[2048];

#if defined(__x86_64__)
// The registers after a call of a runtime routine with (first, second, count) and known values in the other scratch
// registers and XMM6-15 (the low 64 bits): interprocedural register allocation trusts the operands and clobbers of
// src/core/runtime_x64.cpp, so a routine must keep every other register. The other scratch registers are R9, R10 and
// R11 on Windows, and RCX, R8, R9, R10 and R11 on Linux; memcmp also changes the first of them.
struct RuntimeRegisters {
    u64 rax, first, second, third;
    u64 scratch[5];
    u64 xmm[10];
};
constexpr u64 kRuntimeSentinel[3] = {0x0909'0909'0909'0909ull, 0x0a0a'0a0a'0a0a'0a0aull, 0x0b0b'0b0b'0b0b'0b0bull};
#if defined(_WIN32)
constexpr u32 kRuntimeScratch = 3;
#define MAICORD_RUNTIME_TEST_SCRATCH "r9", "r10", "r11"
#else
constexpr u32 kRuntimeScratch = 5;
#define MAICORD_RUNTIME_TEST_SCRATCH "rcx", "r8", "r9", "r10", "r11"
#endif

RuntimeRegisters runtime_call_registers(const void* routine, void* first, u64 second, u64 count) noexcept {
    RuntimeRegisters registers{};
#if defined(_WIN32)
    register void* first_register __asm__("rcx") = first;
    register u64 second_register __asm__("rdx") = second;
    register u64 count_register __asm__("r8") = count;
    __asm__ volatile("movabsq $0x0909090909090909, %%r9\n\t"
                     "movabsq $0x0a0a0a0a0a0a0a0a, %%r10\n\t"
                     "movabsq $0x0b0b0b0b0b0b0b0b, %%r11\n\t"
                     "vmovq %%r9, %%xmm6\n\tvmovq %%r10, %%xmm7\n\tvmovq %%r11, %%xmm8\n\tvmovq %%r9, %%xmm9\n\t"
                     "vmovq %%r10, %%xmm10\n\tvmovq %%r11, %%xmm11\n\tvmovq %%r9, %%xmm12\n\tvmovq %%r10, %%xmm13\n\t"
                     "vmovq %%r11, %%xmm14\n\tvmovq %%r9, %%xmm15\n\t"
                     "subq $40, %%rsp\n\t"
                     "callq *%[routine]\n\t"
                     "addq $40, %%rsp\n\t"
                     "movq %%r9, 32(%[out])\n\tmovq %%r10, 40(%[out])\n\tmovq %%r11, 48(%[out])\n\t"
#else
    register void* first_register __asm__("rdi") = first;
    register u64 second_register __asm__("rsi") = second;
    register u64 count_register __asm__("rdx") = count;
    // The call skips the red zone, where the compiler may keep this function's own values.
    __asm__ volatile("movabsq $0x0909090909090909, %%rcx\n\t"
                     "movabsq $0x0a0a0a0a0a0a0a0a, %%r8\n\t"
                     "movabsq $0x0b0b0b0b0b0b0b0b, %%r9\n\t"
                     "movabsq $0x0909090909090909, %%r10\n\t"
                     "movabsq $0x0a0a0a0a0a0a0a0a, %%r11\n\t"
                     "vmovq %%rcx, %%xmm6\n\tvmovq %%r8, %%xmm7\n\tvmovq %%r9, %%xmm8\n\tvmovq %%rcx, %%xmm9\n\t"
                     "vmovq %%r8, %%xmm10\n\tvmovq %%r9, %%xmm11\n\tvmovq %%rcx, %%xmm12\n\tvmovq %%r8, %%xmm13\n\t"
                     "vmovq %%r9, %%xmm14\n\tvmovq %%rcx, %%xmm15\n\t"
                     "subq $136, %%rsp\n\t"
                     "callq *%[routine]\n\t"
                     "addq $136, %%rsp\n\t"
                     "movq %%rcx, 32(%[out])\n\tmovq %%r8, 40(%[out])\n\tmovq %%r9, 48(%[out])\n\t"
                     "movq %%r10, 56(%[out])\n\tmovq %%r11, 64(%[out])\n\t"
#endif
                     "movq %%rax, 0(%[out])\n\t"
                     "vmovq %%xmm6, 72(%[out])\n\tvmovq %%xmm7, 80(%[out])\n\tvmovq %%xmm8, 88(%[out])\n\t"
                     "vmovq %%xmm9, 96(%[out])\n\tvmovq %%xmm10, 104(%[out])\n\tvmovq %%xmm11, 112(%[out])\n\t"
                     "vmovq %%xmm12, 120(%[out])\n\tvmovq %%xmm13, 128(%[out])\n\tvmovq %%xmm14, 136(%[out])\n\t"
                     "vmovq %%xmm15, 144(%[out])"
                     : "+r"(first_register), "+r"(second_register), "+r"(count_register)
                     : [routine] "b"(routine), [out] "r"(&registers)
                     : "rax", MAICORD_RUNTIME_TEST_SCRATCH, "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5",
                       "xmm6", "xmm7", "xmm8", "xmm9", "xmm10", "xmm11", "xmm12", "xmm13", "xmm14", "xmm15", "cc",
                       "memory");
    registers.first = reinterpret_cast<u64>(first_register);
    registers.second = second_register;
    registers.third = count_register;
    return registers;
}

// Whether the other scratch registers (but the first when `spare_changes`) and XMM6-15 hold their values again.
bool runtime_scratch_kept(const RuntimeRegisters& registers, bool spare_changes) noexcept {
    bool kept = true;
    for (u32 index = spare_changes ? 1 : 0; index < kRuntimeScratch; ++index)
        kept = kept && registers.scratch[index] == kRuntimeSentinel[index % 3];
    for (u32 index = 0; index < 10; ++index) kept = kept && registers.xmm[index] == kRuntimeSentinel[index % 3];
    return kept;
}
#endif

} // namespace

namespace {

void expect_valid_utf8(Utf8View text, u32 codepoints, const char* name) noexcept {
    const Utf8Validation result = utf8_validate(text);
    expect(result.valid && result.codepoints == codepoints, name);
}

void expect_invalid_utf8(Utf8View text, u32 error_offset, const char* name) noexcept {
    const Utf8Validation result = utf8_validate(text);
    expect(!result.valid && result.error_offset == error_offset, name);
}

} // namespace

void test_utf8() noexcept {
    expect_valid_utf8(utf8_literal(""), 0, "utf8_empty");
    expect_valid_utf8(utf8_literal("MaiCord"), 7, "utf8_ascii");
    expect_valid_utf8(utf8_literal("\xC2\xA2"), 1, "utf8_two_byte");
    expect_valid_utf8(utf8_literal("\xE2\x82\xAC"), 1, "utf8_three_byte");
    expect_valid_utf8(utf8_literal("\xF0\x9F\x98\x80"), 1, "utf8_four_byte");
    expect_valid_utf8(utf8_literal("\xF4\x8F\xBF\xBF"), 1, "utf8_max_codepoint");

    expect_invalid_utf8(utf8_literal("\x80"), 0, "utf8_isolated_continuation");
    expect_invalid_utf8(utf8_literal("\xC0\xAF"), 0, "utf8_overlong_two");
    expect_invalid_utf8(utf8_literal("\xE0\x80\x80"), 0, "utf8_overlong_three");
    expect_invalid_utf8(utf8_literal("\xED\xA0\x80"), 0, "utf8_surrogate");
    expect_invalid_utf8(utf8_literal("\xF4\x90\x80\x80"), 0, "utf8_above_max");
    expect_invalid_utf8(utf8_literal("A\xE2\x82"), 1, "utf8_truncated_offset");

    const auto scalar_matches = [](Utf8View input) noexcept {
        u32 offset = 0;
        u32 count = 0;
        while (offset < input.bytes) {
            const auto decoded = utf8_decode_one(input.data + offset, input.bytes - offset);
            if (!decoded.valid) {
                const auto actual = utf8_validate(input);
                return !actual.valid && actual.error_offset == offset;
            }
            offset += decoded.width;
            ++count;
        }
        const auto actual = utf8_validate(input);
        return actual.valid && actual.codepoints == count;
    };
    char block_text[256];
    bool blocks_exact = true;
    const u32 block_scalars[]{0x7f, 0x80, 0x7ff, 0x800, 0xd7ff, 0xe000, 0xffff,
                              0x10000, 0x10ffff};
    // utf8_validate uses unaligned 16-byte loads, so one misaligned base suffices; prefixes 0..33 put
    // the scalar at every offset within the first, second and third 16-byte block.
    for (u32 alignment = 0; alignment < 2 && blocks_exact; ++alignment) {
        for (u32 prefix = 0; prefix < 34 && blocks_exact; ++prefix) {
            for (u32 scalar : block_scalars) {
                for (char& value : block_text) value = 'a';
                const u32 width = utf8_encode(scalar, block_text + alignment + prefix);
                for (u32 tail = 0; tail < 18 && blocks_exact; ++tail) {
                    const Utf8View input{block_text + alignment, prefix + width + tail};
                    blocks_exact = scalar_matches(input);
                    block_text[alignment + prefix] = static_cast<char>(0xff);
                    blocks_exact = blocks_exact && scalar_matches(input);
                    utf8_encode(scalar, block_text + alignment + prefix);
                }
                for (u32 partial = 0; partial < width && blocks_exact; ++partial)
                    blocks_exact = scalar_matches({block_text + alignment, prefix + partial});
            }
        }
    }
    expect(blocks_exact, "utf8_ascii_block_scalar_boundaries_and_error_counts");

    u32 random_state = 0x735a9012;
    const auto random_byte = [&random_state]() noexcept {
        random_state ^= random_state << 13;
        random_state ^= random_state >> 17;
        random_state ^= random_state << 5;
        return static_cast<char>(random_state);
    };
    bool random_exact = true;
    for (u32 trial = 0; trial < 512 && random_exact; ++trial) {
        const u32 length = trial % static_cast<u32>(sizeof(block_text));
        for (u32 index = 0; index < length; ++index) block_text[index] = random_byte();
        random_exact = scalar_matches({block_text, length});
    }
    expect(random_exact, "utf8_random_scalar_reference_and_error_counts");

    const u32 page_bytes = static_cast<u32>(pages_page_size());
    char* guard_text = static_cast<char*>(pages_allocate(static_cast<usize>(page_bytes) * 2));
    bool guard_exact = guard_text && pages_protect(guard_text + page_bytes, page_bytes, PageAccess::none);
    for (u32 length = 0; length <= 48 && guard_exact; ++length) {
        char* start = guard_text + page_bytes - length;
        for (u32 index = 0; index < length; ++index) start[index] = 'a';
        guard_exact = scalar_matches({start, length});
        for (u32 index = 0; index < length && guard_exact; ++index) {
            start[index] = static_cast<char>(0x80);
            guard_exact = scalar_matches({start, length});
            start[index] = 'a';
        }
    }
    if (guard_text) pages_release(guard_text, static_cast<usize>(page_bytes) * 2);
    expect(guard_exact, "utf8_ascii_block_protected_page_bounds");

    // Width minima/maxima, surrogate neighbours and alternating payload bits per width: every encode/decode
    // branch and every payload bit as both 0 and 1, without sweeping all 1.1M scalars.
    const u32 codepoints[] = {0x0u,    0x24u,   0x7Fu,   0x80u,    0xA2u,    0x555u,    0x7FFu,  0x800u,
                              0x20ACu, 0xAAAAu, 0xD7FFu, 0xE000u, 0xFFFFu, 0x10000u, 0x15555u, 0x1F600u,
                              0x10FFFFu};
    bool round_trip = true;
    for (u32 codepoint : codepoints) {
        char encoded[4]{};
        const u8 width = utf8_encode(codepoint, encoded);
        const Utf8DecodeResult decoded = utf8_decode_one(encoded, width);
        round_trip = round_trip && width != 0 && decoded.valid && decoded.codepoint == codepoint &&
                     decoded.width == width;
    }
    expect(round_trip, "utf8_round_trip");
    char invalid_output[4]{};
    expect(utf8_encode(0xD800u, invalid_output) == 0, "utf8_encode_surrogate_reject");
    expect(utf8_encode(0x110000u, invalid_output) == 0, "utf8_encode_range_reject");

    constexpr Utf8View mapped = utf8_literal("A\xF0\x9F\x98\x80\xE2\x82\xAC");
    u32 position = ~0u;
    bool mapping_exact = utf8_utf16_position_for_byte_offset(mapped, 0, &position) && position == 0 &&
                         utf8_utf16_position_for_byte_offset(mapped, 1, &position) && position == 1 &&
                         utf8_utf16_position_for_byte_offset(mapped, 5, &position) && position == 3 &&
                         utf8_utf16_position_for_byte_offset(mapped, 8, &position) && position == 4 &&
                         !utf8_utf16_position_for_byte_offset(mapped, 2, &position) &&
                         !utf8_utf16_position_for_byte_offset(mapped, 9, &position) &&
                         utf8_byte_offset_for_utf16_position(mapped, 0, &position) && position == 0 &&
                         utf8_byte_offset_for_utf16_position(mapped, 1, &position) && position == 1 &&
                         utf8_byte_offset_for_utf16_position(mapped, 3, &position) && position == 5 &&
                         utf8_byte_offset_for_utf16_position(mapped, 4, &position) && position == 8 &&
                         !utf8_byte_offset_for_utf16_position(mapped, 2, &position) &&
                         !utf8_byte_offset_for_utf16_position(mapped, 5, &position) &&
                         utf8_utf16_position_for_codepoint(mapped, 0, &position) && position == 0 &&
                         utf8_utf16_position_for_codepoint(mapped, 1, &position) && position == 1 &&
                         utf8_utf16_position_for_codepoint(mapped, 2, &position) && position == 3 &&
                         utf8_utf16_position_for_codepoint(mapped, 3, &position) && position == 4 &&
                         !utf8_utf16_position_for_codepoint(mapped, 4, &position) &&
                         utf8_codepoint_for_utf16_position(mapped, 0, &position) && position == 0 &&
                         utf8_codepoint_for_utf16_position(mapped, 1, &position) && position == 1 &&
                         utf8_codepoint_for_utf16_position(mapped, 3, &position) && position == 2 &&
                         utf8_codepoint_for_utf16_position(mapped, 4, &position) && position == 3 &&
                         !utf8_codepoint_for_utf16_position(mapped, 2, &position) &&
                         !utf8_codepoint_for_utf16_position(mapped, 5, &position);
    expect(mapping_exact, "utf8_utf16_boundary_mapping");
}

#if defined(_WIN32)
void test_secure_buffer() noexcept {
    SecureBuffer secret{};
    const SecureBufferResult initialized = secure_buffer_initialize(&secret, 64);
    expect(initialized.ok() && secret.data && secret.capacity == 64,
           "secure_buffer_initialize_locked");
    if (!initialized.ok()) return;
    const u8 token[] = {'s', 'e', 'c', 'r', 'e', 't'};
    expect(secure_buffer_assign(&secret, ConstSlice<u8>{token, sizeof(token)}).ok() &&
               secure_buffer_view(secret).count == sizeof(token) && secret.data[5] == 't',
           "secure_buffer_assign");

    SecureBuffer transferred{};
    expect(secure_buffer_transfer(&transferred, &secret) && !secret.data && transferred.data &&
               transferred.bytes == sizeof(token),
           "secure_buffer_transfer_ownership");
    secure_buffer_transfer(&secret, &transferred);

    const SecureBufferResult protected_size = secure_buffer_protect_user_bound(secret, {}, Slice<u8>{nullptr, 0});
    expect(protected_size.error == SecureBufferError::output_too_small && protected_size.bytes != 0 &&
               protected_size.bytes <= 512,
           "secure_buffer_dpapi_size");
    u8 protected_data[512]{};
    const SecureBufferResult protected_result =
        secure_buffer_protect_user_bound(secret, {}, Slice<u8>{protected_data, sizeof(protected_data)});
    expect(protected_result.ok() && protected_result.bytes != 0, "secure_buffer_dpapi_protect");

    SecureBuffer restored{};
    const SecureBufferResult restored_initialized = secure_buffer_initialize(&restored, 64);
    expect(restored_initialized.ok(), "secure_buffer_restore_initialize");
    if (restored_initialized.ok() && protected_result.ok()) {
        const SecureBufferResult unprotected =
            secure_buffer_unprotect_user_bound(ConstSlice<u8>{protected_data, protected_result.bytes}, {}, &restored);
        const bool equal = unprotected.ok() && restored.bytes == sizeof(token) &&
                           maicord::bytes_equal(restored.data, token, sizeof(token));
        expect(equal, "secure_buffer_dpapi_round_trip");
        secure_buffer_clear(&restored);
        bool cleared = restored.bytes == 0;
        for (u32 index = 0; cleared && index < restored.capacity; ++index)
            cleared = restored.data[index] == 0;
        expect(cleared, "secure_buffer_explicit_clear");

        const u8 entropy[] = {'M', '2', '5', 1};
        const SecureBufferResult protected_bound =
            secure_buffer_protect_user_bound(secret, ConstSlice<u8>{entropy, sizeof(entropy)},
                                             Slice<u8>{protected_data, sizeof(protected_data)});
        const SecureBufferResult unprotected_bound =
            protected_bound.ok()
                ? secure_buffer_unprotect_user_bound(ConstSlice<u8>{protected_data, protected_bound.bytes},
                                                     ConstSlice<u8>{entropy, sizeof(entropy)}, &restored)
                : SecureBufferResult{};
        expect(protected_bound.ok() && unprotected_bound.ok() && restored.bytes == sizeof(token) &&
                   restored.data[0] == 's' && restored.data[5] == 't',
               "secure_buffer_dpapi_bound_round_trip");
        secure_buffer_clear(&restored);
        const u8 wrong_entropy[] = {'M', '2', '5', 2};
        const SecureBufferResult rejected_entropy =
            protected_bound.ok()
                ? secure_buffer_unprotect_user_bound(ConstSlice<u8>{protected_data, protected_bound.bytes},
                                                     ConstSlice<u8>{wrong_entropy, sizeof(wrong_entropy)},
                                                     &restored)
                : SecureBufferResult{};
        expect(protected_bound.ok() && !rejected_entropy.ok() && restored.bytes == 0,
               "secure_buffer_dpapi_reject_wrong_entropy");
    }
    secure_buffer_release(&restored);
    secure_buffer_release(&secret);
    expect(!secret.data && secret.capacity == 0 && !restored.data,
           "secure_buffer_release");
}

#endif

void test_runtime_memory() noexcept {
    bool valid = true;
    u32 state = 0x6a09e667u;
    // Counts 0..256 are swept exhaustively at page bounds below; these trials cover
    // overlap direction and the long-copy remainders.
    for (u32 trial = 0; trial < 1024 && valid; ++trial) {
        for (u32 index = 0; index < sizeof(g_runtime_reference); ++index) {
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;
            g_runtime_reference[index] = static_cast<u8>(state);
            g_runtime_candidate[index] = g_runtime_reference[index];
        }
        const u32 count = state % 2049;
        const u32 source = (state >> 4) % (sizeof(g_runtime_reference) - count + 1);
        const u32 destination = (state >> 11) % (sizeof(g_runtime_reference) - count + 1);
        for (u32 index = 0; index < count; ++index)
            g_runtime_temporary[index] = g_runtime_reference[source + index];
        for (u32 index = 0; index < count; ++index)
            g_runtime_reference[destination + index] = g_runtime_temporary[index];
        valid = g_runtime_move(g_runtime_candidate + destination, g_runtime_candidate + source, count) ==
                g_runtime_candidate + destination;
        for (u32 index = 0; index < sizeof(g_runtime_reference) && valid; ++index)
            valid = g_runtime_reference[index] == g_runtime_candidate[index];

        const u8 value = static_cast<u8>(state >> 19);
        valid = valid && g_runtime_set(g_runtime_candidate + destination, value, count) ==
                             g_runtime_candidate + destination;
        for (u32 index = 0; index < count && valid; ++index)
            valid = g_runtime_candidate[destination + index] == value;

        if (source + count <= destination || destination + count <= source) {
            for (u32 index = 0; index < sizeof(g_runtime_candidate); ++index) {
                g_runtime_candidate[index] = static_cast<u8>(index ^ trial);
                g_runtime_reference[index] = g_runtime_candidate[index];
            }
            for (u32 index = 0; index < count; ++index)
                g_runtime_reference[destination + index] = g_runtime_candidate[source + index];
            valid = g_runtime_copy(g_runtime_candidate + destination, g_runtime_candidate + source,
                                   count) == g_runtime_candidate + destination;
            for (u32 index = 0; index < sizeof(g_runtime_reference) && valid; ++index)
                valid = g_runtime_reference[index] == g_runtime_candidate[index];
        }
    }
    expect(valid, "runtime_memory_randomized_overlap");

    const usize page_bytes = pages_page_size();
    u8* pages = static_cast<u8*>(pages_allocate(page_bytes * 6));
    bool boundaries = pages != nullptr;
    if (boundaries) {
        boundaries = pages_protect(pages, page_bytes, PageAccess::none) &&
                     pages_protect(pages + page_bytes * 2, page_bytes, PageAccess::none) &&
                     pages_protect(pages + page_bytes * 3, page_bytes, PageAccess::none) &&
                     pages_protect(pages + page_bytes * 5, page_bytes, PageAccess::none);
    }
    if (boundaries) {
        u8* source_page = pages + page_bytes;
        u8* destination_page = pages + page_bytes * 4;
        for (u32 count = 0; count <= 256; ++count) {
            u8* source_end = source_page + page_bytes - count;
            u8* destination_end = destination_page + page_bytes - count;
            for (u32 index = 0; index < count; ++index) {
                source_end[index] = static_cast<u8>(index * 13u + count);
                destination_end[index] = 0;
            }
            boundaries = g_runtime_copy(destination_end, source_end, count) == destination_end;
            for (u32 index = 0; index < count && boundaries; ++index)
                boundaries = destination_end[index] == source_end[index];
            boundaries = boundaries && g_runtime_set(destination_end, 0xa5, count) == destination_end;
            for (u32 index = 0; index < count && boundaries; ++index)
                boundaries = destination_end[index] == 0xa5;
            if (!boundaries) break;
        }
    }
    if (pages) pages_release(pages, page_bytes * 6);
    expect(boundaries, "runtime_memory_guard_page_bounds");

    // Counts from 1 MiB on: the Linux runtime streams them (non-temporal stores), and the head, the aligned body and
    // the tail of a misaligned copy, a forward overlap and a fill must each come out exact, with the bytes around
    // them untouched.
    constexpr usize kLarge = (1u << 20) + 77;
    constexpr usize kSlack = 256;
    u8* large = static_cast<u8*>(pages_allocate(kLarge * 2 + kSlack * 4));
    bool streamed = large != nullptr;
    for (u32 variant = 0; variant < 4 && streamed; ++variant) {
        const usize source_offset = variant == 1 ? 1 : variant == 2 ? 31 : 0;
        const usize destination_offset = variant == 1 ? 3 : variant == 2 ? 17 : 0;
        u8* source = large + kSlack + source_offset;
        u8* destination = large + kLarge + kSlack * 3 + destination_offset;
        for (usize index = 0; index < kLarge; ++index)
            source[index] = static_cast<u8>(index * 29u + variant);
        destination[-1] = 0xc3;
        destination[kLarge] = 0xc3;
        streamed = g_runtime_copy(destination, source, kLarge) == destination && destination[-1] == 0xc3 &&
                   destination[kLarge] == 0xc3;
        for (usize index = 0; index < kLarge && streamed; ++index)
            streamed = destination[index] == static_cast<u8>(index * 29u + variant);
        u8* below = source - 5 - variant;
        streamed = streamed && g_runtime_move(below, source, kLarge) == below;
        for (usize index = 0; index < kLarge && streamed; ++index)
            streamed = below[index] == static_cast<u8>(index * 29u + variant);
        destination[-1] = 0x3c;
        destination[kLarge] = 0x3c;
        streamed = streamed && g_runtime_set(destination, 0x5a + variant, kLarge) == destination &&
                   destination[-1] == 0x3c && destination[kLarge] == 0x3c;
        for (usize index = 0; index < kLarge && streamed; ++index)
            streamed = destination[index] == static_cast<u8>(0x5a + variant);
    }
    if (large) pages_release(large, kLarge * 2 + kSlack * 4);
    expect(streamed, "runtime_memory_streaming_sizes");

#if defined(__x86_64__)
    // Every path of memmove (both directions, the aligned upward path for close overlaps from 1024 bytes on, and each
    // rest after the blocks), of memset and of memcmp keeps the registers outside its clobber list and returns what
    // it must.
    constexpr int kShifts[5] = {-40, -1, 1, 40, 2048};
    constexpr u32 kLongCounts[3] = {1024, 1031, 1279};
    bool kept = true;
    for (u32 step = 0; step < 417 + 3 && kept; ++step) {
        const u32 count = step < 417 ? step : kLongCounts[step - 417];
        for (u32 placement = 0; placement < 15 && kept; ++placement) {
            const u32 source = 1024 + placement % 3 * 13;
            const u32 destination = static_cast<u32>(static_cast<int>(source) + kShifts[placement / 3]);
            if (destination + count > sizeof(g_runtime_reference)) continue;
            for (u32 index = 0; index < sizeof(g_runtime_reference); ++index)
                g_runtime_reference[index] = g_runtime_candidate[index] = static_cast<u8>(index * 7 + count);
            for (u32 index = 0; index < count; ++index)
                g_runtime_temporary[index] = g_runtime_reference[source + index];
            for (u32 index = 0; index < count; ++index)
                g_runtime_reference[destination + index] = g_runtime_temporary[index];
            u8* const target = g_runtime_candidate + destination;
            const u64 address = reinterpret_cast<u64>(target);
            const u64 from = reinterpret_cast<u64>(g_runtime_candidate + source);
            const RuntimeRegisters moved =
                runtime_call_registers(reinterpret_cast<const void*>(g_runtime_move), target, from, count);
            kept = moved.rax == address && moved.first == address && moved.second == from && moved.third == count &&
                   runtime_scratch_kept(moved, false);
            for (u32 index = 0; index < sizeof(g_runtime_reference) && kept; ++index)
                kept = g_runtime_reference[index] == g_runtime_candidate[index];

            const RuntimeRegisters filled =
                runtime_call_registers(reinterpret_cast<const void*>(g_runtime_set), target, 0x15d, count);
            kept = kept && filled.rax == address && filled.first == address && filled.second == 0x15d &&
                   filled.third == count && runtime_scratch_kept(filled, false);
            for (u32 index = 0; index < count && kept; ++index) kept = target[index] == 0x5d;

            // memcmp changes its argument registers and the first other scratch register. The last byte differs.
            for (u32 index = 0; index < count; ++index) g_runtime_reference[destination + index] = 0x5d;
            if (count) g_runtime_reference[destination + count - 1] = 0x5e;
            const RuntimeRegisters compared = runtime_call_registers(
                reinterpret_cast<const void*>(&memcmp), target, reinterpret_cast<u64>(g_runtime_reference + destination),
                count);
            kept = kept && static_cast<int>(compared.rax) == (count ? -1 : 0) && runtime_scratch_kept(compared, true);
        }
    }
    expect(kept, "runtime_memory_keeps_registers");
#endif
}

} // namespace maicord
