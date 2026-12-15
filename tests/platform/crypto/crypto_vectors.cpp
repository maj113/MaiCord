// The platform crypto vectors shared by the Windows voice suite (tests/voice_setup_entry.cpp), the Linux crypto tests
// (crypto_tests_linux.cpp) and the Android ones (crypto_tests_android.cpp): AES-GCM, DAVE's 64-bit-tag AES-GCM,
// XChaCha20-Poly1305, P-256, SHA-256/HMAC/HKDF, the random bytes and the incremental hash, one section each.
#include "maicord/platform/crypto/aes_gcm.hpp"
#include "maicord/platform/crypto/hash_stream.hpp"
#include "maicord/platform/crypto/hkdf_sha256.hpp"
#include "maicord/platform/crypto/p256.hpp"
#include "maicord/platform/crypto/random.hpp"
#include "maicord/platform/crypto/xchacha20_poly1305.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/virtual_memory.hpp"
#include "../../support/test_output.hpp"
#include "../../support/test_sha256.hpp"

namespace maicord {
namespace {
using Check = void (*)(bool, const char*) noexcept;
namespace aes_gcm_cases {

void known_answers(Check check) noexcept {
    // NIST AES_GCM.pdf, AES128/AES256 examples 1-5 (96-bit IV, 128-bit tag).
    // https://csrc.nist.gov/CSRC/media/Projects/Cryptographic-Standards-and-Guidelines/documents/examples/AES_GCM.pdf
    u8 secret[32], nonce[12], aad[64], plain[64], expected[64], tag_expected[16];
    test_unhex("feffe9928665731c6d6a8f9467308308feffe9928665731c6d6a8f9467308308", secret);
    test_unhex("cafebabefacedbaddecaf888", nonce);
    test_unhex("3ad77bb40d7a3660a89ecaf32466ef97f5d3d58503b9699de785895a96fdbaaf"
          "43b1cd7f598ece23881b00e3ed0306887b0c785e27e8ad3f8223207104725dd4",
          aad);
    test_unhex("d9313225f88406e5a55909c5aff5269a86a7a9531534f7da2e4c303d8a318a72"
          "1c3c0c95956809532fcf0e2449a6b525b16aedf5aa0de657ba637b391aafd255",
          plain);
    const char* ciphertexts[]{"42831ec2217774244b7221b784d0d49ce3aa212f2c02a4e035c17e2329aca12e"
                              "21d514b25466931c7d8f6a5aac84aa051ba30b396a0aac973d58e091473f5985",
                              "522dc1f099567d07f47f37a32a84427d643a8cdcbfe5c0c97598a2bd2555d1aa"
                              "8cb08e48590dbb3da7b08b1056828838c5f61e6393ba7a0abcc9f662898015ad"};
    const char* tags[2][5]{{"3247184b3c4f69a44dbcd22887bbb418", "4d5c2af327cd64a62cf35abd2ba6fab4",
                            "5f91d77123ef5eb9997913849b8dc1e9", "64c0232904af398a5b67c10b53a5024d",
                            "f07c2528eea2fca1211f905e1b6a881b"},
                           {"fd2caa16a5832e76aa132c1453eeda7e", "b094dac5d93471bdec1a502270e3cc6c",
                            "de34b6dcd4cee2fdbec3cea01af1ee44", "c06d76f31930fef37acae23ed465ae62",
                            "e097195f4532da895fb917a5a55c6aa0"}};
    constexpr u32 sizes[]{0, 64, 0, 64, 60};
    constexpr u32 aad_sizes[]{0, 0, 64, 64, 20};
    // k & 2: the key in caller storage at an odd address (aes_gcm_initialize_in) instead of its own pages.
    for (u32 k = 0; k != 4; ++k) {
        const u32 key_bytes = k & 1 ? 32u : 16u;
        u8 storage[aes_gcm_key_bytes(32) + 1];
        AesGcmKey key{};
        check((k & 2 ? aes_gcm_initialize_in(&key, {storage + 1, aes_gcm_key_bytes(key_bytes)}, {secret, key_bytes})
                     : aes_gcm_initialize(&key, {secret, key_bytes}))
                  .ok(),
              "AES NIST key initialization");
        if (!key.storage.data) continue;
        test_unhex(ciphertexts[k & 1], expected);
        for (u32 v = 0; v != 5; ++v) {
            u8 encrypted[80], decrypted[80], tag[17];
            memset(encrypted, 0xa5, sizeof(encrypted));
            memset(decrypted, 0xa5, sizeof(decrypted));
            memset(tag, 0xa5, sizeof(tag));
            test_unhex(tags[k & 1][v], tag_expected);
            const auto enc = aes_gcm_encrypt(key, {nonce, 12}, {aad, aad_sizes[v]}, {plain, sizes[v]},
                                             {encrypted, 80}, {tag, 16});
            check(enc.ok() && enc.bytes == sizes[v] && bytes_equal(encrypted, expected, sizes[v]) &&
                      bytes_equal(tag, tag_expected, 16) &&
                      test_filled(encrypted + sizes[v], 80 - sizes[v], 0xa5) && tag[16] == 0xa5,
                  "AES matches NIST ciphertext/tag and preserves output tails");
            // Decrypt the independently published ciphertext/tag, not our encryption result.
            const auto dec = aes_gcm_decrypt(key, {nonce, 12}, {aad, aad_sizes[v]}, {expected, sizes[v]},
                                             {tag_expected, 16}, {decrypted, 80});
            check(dec.ok() && dec.bytes == sizes[v] && bytes_equal(decrypted, plain, sizes[v]) &&
                      test_filled(decrypted + sizes[v], 80 - sizes[v], 0xa5),
                  "AES decrypts NIST known answer");
            tag_expected[0] ^= 1;
            const auto bad = aes_gcm_decrypt(key, {nonce, 12}, {aad, aad_sizes[v]}, {expected, sizes[v]},
                                             {tag_expected, 16}, {decrypted, 80});
            check(bad.error == AeadError::authentication_failed && bad.bytes == 0 &&
                      test_filled(decrypted, sizes[v], 0) &&
                      test_filled(decrypted + sizes[v], 80 - sizes[v], 0xa5),
                  "AES rejects modified NIST tag including empty payload and clears attempted plaintext");
        }
        if (!(k & 2)) aes_gcm_release(&key);
    }
}

void matrix(Check check) noexcept {
    // Independent cryptography/OpenSSL oracle (tools/aes_gcm_oracle.py, removed in 5d2c32982).
    // Hash every ciphertext and tag to keep the fixture compact, with no AES oracle
    // dependency in the native executable. CNG SHA-256 is only the comparison sink.
    constexpr u32 sizes[]{0,   1,   2,    7,    15,   16,   17,   31,    32,    33,
                          63,  64,  65,   127,  128,  129,  255,  256,   257,   511,
                          512, 513, 1200, 1400, 4095, 4096, 4097, 16383, 16384, 16385};
    constexpr u32 aad_sizes[]{0, 1, 12, 15, 16, 17, 31, 32, 33, 64, 65};
    const char* digests[]{"9f7c83cc1f21f923b3c46c48ef40bce8e6a3cbe82777bc381c0edc9c92b31b8e",
                          "a505df1d67f2fa28ea2315cf54e31dfe36f8445afd363bd88e5638439e1a847f"};
    u8 plain[16385], packet[16385 + 17], aad[65], secret[32], nonce[12], digest[32], expected[32];
    for (u32 i = 0; i != sizeof(plain); ++i) plain[i] = static_cast<u8>(i * 37 + (i >> 3) + 11);
    for (u32 i = 0; i != sizeof(aad); ++i) aad[i] = static_cast<u8>(i * 19 + 5);
    for (u32 i = 4; i != 12; ++i) nonce[i] = static_cast<u8>(i - 4);
    for (u32 k = 0; k != 2; ++k) {
        const u32 key_bytes = k ? 32 : 16;
        for (u32 i = 0; i != key_bytes; ++i) secret[i] = static_cast<u8>(i * 13 + 7 + key_bytes);
        AesGcmKey key{};
        check(aes_gcm_initialize(&key, {secret, key_bytes}).ok(), "AES matrix key initialization");
        if (!key.storage.data) continue;
        const void* retained_storage = key.storage.data;
        TestSha256 hash;
        test_sha256_begin(&hash);
        u32 counter = 0;
        for (u32 size : sizes) {
            for (u32 aad_size : aad_sizes) {
                ++counter;
                for (u32 i = 0; i != 4; ++i) nonce[i] = static_cast<u8>(counter >> (24 - i * 8));
                copy_bytes(packet, plain, size);
                packet[size + 16] = 0xa5;
                const auto enc = aes_gcm_encrypt(key, {nonce, 12}, {aad, aad_size}, {packet, size},
                                                 {packet, sizeof(packet)}, {packet + size, 16});
                check(enc.ok() && enc.bytes == size && packet[size + 16] == 0xa5,
                      "AES matrix in-place encryption and adjacent tag");
                test_sha256_update(&hash, packet, size + 16);
                const auto dec = aes_gcm_decrypt(key, {nonce, 12}, {aad, aad_size}, {packet, size},
                                                 {packet + size, 16}, {packet, sizeof(packet)});
                check(dec.ok() && dec.bytes == size && bytes_equal(packet, plain, size) &&
                          packet[size + 16] == 0xa5,
                      "AES matrix in-place authenticated round trip");
                check(key.storage.data == retained_storage,
                      "AES packets retain the initialized key storage");
            }
        }
        test_sha256_finish(&hash, digest);
        test_unhex(digests[k], expected);
        check(bytes_equal(digest, expected, 32), "AES ciphertexts and tags match independent OpenSSL matrix");
        aes_gcm_release(&key);
        check(!key.storage.data && !key.storage.capacity,
              "AES release retires its storage");
        aes_gcm_release(&key);
    }
}

void boundaries(Check check) noexcept {
    u8 secret[32]{}, nonce[12]{}, aad[20]{}, plain[33]{}, ciphertext[33], tag[16], output[64];
    AesGcmKey key{};
    constexpr u32 invalid_key_sizes[]{0, 1, 15, 17, 24, 31, 33};
    for (u32 length : invalid_key_sizes)
        check(aes_gcm_initialize(&key, {secret, length}).error == AeadError::invalid_input && !key.storage.data,
              "AES rejects unsupported key lengths without allocating");
    check(aes_gcm_initialize(&key, {secret, 32}).ok(), "AES boundary key initialization");
    if (!key.storage.data) return;
    const auto* storage = key.storage.data;
    check(aes_gcm_initialize(&key, {secret, 32}).error == AeadError::invalid_input &&
              key.storage.data == storage,
          "AES cannot overwrite a live owner");
    check(aes_gcm_encrypt(key, {nonce, 12}, {aad, 20}, {plain, 33}, {ciphertext, 33}, {tag, 16}).ok(),
          "AES tamper fixture encryption");
    for (u32 part = 0; part != 4; ++part) {
        u8* fields[]{nonce, aad, ciphertext, tag};
        constexpr u32 lengths[]{12, 20, 33, 16};
        for (u32 i = 0; i != lengths[part]; ++i) {
            fields[part][i] ^= 1;
            memset(output, 0xa5, sizeof(output));
            const auto dec =
                aes_gcm_decrypt(key, {nonce, 12}, {aad, 20}, {ciphertext, 33}, {tag, 16}, {output, 64});
            check(dec.error == AeadError::authentication_failed && dec.bytes == 0 &&
                      test_filled(output, 33, 0) && test_filled(output + 33, 31, 0xa5),
                  "AES rejects tampering at every nonce/AAD/ciphertext/tag byte and erases plaintext");
            fields[part][i] ^= 1;
        }
    }
    memset(output, 0xa5, sizeof(output));
    const auto truncated =
        aes_gcm_decrypt(key, {nonce, 12}, {aad, 20}, {ciphertext, 32}, {tag, 16}, {output, 64});
    check(truncated.error == AeadError::authentication_failed && truncated.bytes == 0 &&
              test_filled(output, 32, 0) && test_filled(output + 32, 32, 0xa5),
          "AES rejects truncated ciphertext without exposing plaintext");
    copy_bytes(output, ciphertext, 33);
    tag[0] ^= 1;
    const auto inplace_failure =
        aes_gcm_decrypt(key, {nonce, 12}, {aad, 20}, {output, 33}, {tag, 16}, {output, 64});
    check(inplace_failure.error == AeadError::authentication_failed && test_filled(output, 33, 0),
          "AES failed in-place authentication leaves no plaintext");
    aes_gcm_release(&key);
    check(aes_gcm_decrypt(key, {nonce, 12}, {}, {}, {tag, 16}, {}).error == AeadError::not_initialized,
          "AES rejects decryption after release");
    check(aes_gcm_initialize(&key, {secret, 16}).ok(), "AES released owner can initialize a new key");
    aes_gcm_release(&key);
}
} // namespace aes_gcm_cases
} // namespace

void test_aes_gcm(Check check) noexcept {
    using namespace aes_gcm_cases;
    known_answers(check);
    matrix(check);
    boundaries(check);
}

namespace {
namespace aes_gcm64_cases {
void known_answers(Check check) noexcept {
    // NIST zero-key/96-bit-IV GCM examples, with the specified MSB64 tag.
    constexpr u8 encrypted[]{0x03, 0x88, 0xda, 0xce, 0x60, 0xb6, 0xa3, 0x92,
                             0xf3, 0x28, 0xc2, 0xb9, 0x71, 0xb2, 0xfe, 0x78};
    constexpr u8 full_tag[]{0xab, 0x6e, 0x47, 0xd4, 0x2c, 0xec, 0x13, 0xbd};
    constexpr u8 empty_tag[]{0x58, 0xe2, 0xfc, 0xce, 0xfa, 0x7e, 0x30, 0x61};
    u8 secret[16]{}, nonce[12]{}, output[32];
    AesGcmKey key{};
    check(aes_gcm_initialize(&key, {secret, 16}).ok(), "GCM64 NIST key initialization");
    if (!key.storage.data) return;
    check(aes_gcm_decrypt(key, {nonce, 12}, {}, {encrypted, 16}, {full_tag, 8}, {output, 32}).ok() &&
              test_filled(output, 16, 0),
          "GCM64 decrypts published NIST zero-key block");
    const auto empty = aes_gcm_decrypt(key, {nonce, 12}, {}, {}, {empty_tag, 8}, {});
    check(empty.ok() && !empty.bytes, "GCM64 authenticates null empty payload");
    const auto rejected = aes_gcm_decrypt(key, {nonce, 12}, {}, {}, {full_tag, 8}, {});
    check(rejected.error == AeadError::authentication_failed && !rejected.bytes,
          "GCM64 does not mistake null output for an unauthenticated size query");
    aes_gcm_release(&key);
}
void matrix(Check check) noexcept {
    constexpr u32 sizes[]{0,    1,    2,    7,    15,   16,   17,   31,   32,   33,   63,    64,    65,
                          127,  128,  129,  255,  256,  257,  511,  512,  513,  1007, 1008,  1009,  1023,
                          1024, 1025, 1200, 1400, 2047, 2048, 2049, 4095, 4096, 4097, 16383, 16384, 16385};
    constexpr u32 aad_sizes[]{0,  1,   12,  15,  16,  17,  31,  32,   33,   64,
                              65, 127, 128, 129, 255, 256, 257, 1023, 1024, 1025};
    constexpr u8 expected_digest[]{0xd3, 0xef, 0x0a, 0x06, 0x02, 0xba, 0xf0, 0xa0, 0xe8, 0x1f, 0x57,
                                   0x8b, 0xe4, 0x0e, 0xab, 0x11, 0x6b, 0x0e, 0xbf, 0x44, 0x9b, 0x8d,
                                   0xcf, 0x89, 0x9a, 0x50, 0x8f, 0x35, 0x39, 0xd9, 0x9a, 0x12};
    u8 secret[16], nonce[12]{}, aad[1025], plain[16385], packet[16402], oracle[16402], digest[32];
    for (u32 i = 0; i != 16; ++i) secret[i] = static_cast<u8>(i * 13 + 23);
    for (u32 i = 0; i != 8; ++i) nonce[4 + i] = static_cast<u8>(i);
    for (u32 i = 0; i != sizeof(plain); ++i) plain[i] = static_cast<u8>(i * 37 + (i >> 3) + 11);
    for (u32 i = 0; i != sizeof(aad); ++i) aad[i] = static_cast<u8>(i * 19 + 5);
    AesGcmKey key{};
    AesGcmKey reference{};
    check(aes_gcm_initialize(&key, {secret, 16}).ok(), "GCM64 matrix key initialization");
    check(aes_gcm_initialize(&reference, {secret, 16}).ok(), "GCM64 full-tag reference key initialization");
    TestSha256 hash;
    test_sha256_begin(&hash);
    if (!key.storage.data || !reference.storage.data) {
        aes_gcm_release(&key);
        aes_gcm_release(&reference);
        return;
    }
    const auto* retained_storage = key.storage.data;
    u32 counter = 0;
    for (u32 size : sizes) {
        for (u32 aad_size : aad_sizes) {
            ++counter;
            for (u32 i = 0; i != 4; ++i) nonce[i] = static_cast<u8>(counter >> (24 - i * 8));
            const auto ref = aes_gcm_encrypt(reference, {nonce, 12}, {aad, aad_size}, {plain, size},
                                             {oracle, sizeof(oracle)}, {oracle + size, 16});
            check(ref.ok(), "GCM64 full-tag reference encryption");
            copy_bytes(packet, plain, size);
            memset(packet + size, 0xa5, sizeof(packet) - size);
            const auto enc = aes_gcm_encrypt(key, {nonce, 12}, {aad, aad_size}, {packet, size},
                                             {packet, sizeof(packet)}, {packet + size, 8});
            check(enc.ok() && enc.bytes == size && bytes_equal(packet, oracle, size + 8) &&
                      test_filled(packet + size + 8, sizeof(packet) - size - 8, 0xa5),
                  "GCM64 matches the full-tag ciphertext and tag prefix with untouched tail");
            test_sha256_update(&hash, packet, size + 8);
            memset(packet, 0xa5, sizeof(packet));
            const auto disjoint = aes_gcm_encrypt(key, {nonce, 12}, {aad, aad_size}, {plain, size},
                                                  {packet, sizeof(packet)}, {packet + size, 8});
            check(disjoint.ok() && disjoint.bytes == size && bytes_equal(packet, oracle, size + 8) &&
                      test_filled(packet + size + 8, sizeof(packet) - size - 8, 0xa5),
                  "GCM64 disjoint encryption matches the full-tag oracle and preserves tails");
            // Decrypt the full-tag ciphertext and tag prefix, not the 8-byte result.
            const auto dec = aes_gcm_decrypt(key, {nonce, 12}, {aad, aad_size}, {oracle, size},
                                             {oracle + size, 8}, {packet, sizeof(packet)});
            check(dec.ok() && dec.bytes == size && bytes_equal(packet, plain, size),
                  "GCM64 decrypts the full-tag ciphertext");
            copy_bytes(packet, oracle, size + 8);
            const auto in_place = aes_gcm_decrypt(key, {nonce, 12}, {aad, aad_size}, {packet, size},
                                                  {packet + size, 8}, {packet, sizeof(packet)});
            check(in_place.ok() && in_place.bytes == size && bytes_equal(packet, plain, size) &&
                      bytes_equal(packet + size, oracle + size, 8),
                  "GCM64 supports in-place authenticated decryption with adjacent tag");
            check(key.storage.data == retained_storage,
                  "GCM64 operations retain the original owner without allocations");
        }
    }
    test_sha256_finish(&hash, digest);
    check(bytes_equal(digest, expected_digest, 32),
          "GCM64 780-case ciphertext/tag digest matches independent OpenSSL oracle");
    aes_gcm_release(&key);
    aes_gcm_release(&reference);
}
void boundaries(Check check) noexcept {
    u8 secret[32]{}, nonce[12]{}, aad[33]{}, cipher[65]{}, tag[16]{}, output[160];
    AesGcmKey key{};
    check(aes_gcm_initialize(&key, {secret, 16}).ok(), "GCM64 boundary key initialization");
    if (!key.storage.data) return;
    constexpr u32 sizes[]{0, 1, 15, 16, 17, 65};
    for (u32 size : sizes) {
        ++nonce[11];
        memset(cipher, 0, sizeof(cipher));
        check(aes_gcm_encrypt(key, {nonce, 12}, {aad, 33}, {cipher, size}, {cipher, 65}, {tag, 8}).ok(),
              "GCM64 tamper fixture encryption");
        u8* fields[]{nonce, aad, cipher, tag};
        const u32 lengths[]{12, 33, size, 8};
        for (u32 part = 0; part != 4; ++part) {
            for (u32 i = 0; i != lengths[part]; ++i) {
                for (u32 bit = 0; bit != 8; ++bit) {
                    fields[part][i] ^= static_cast<u8>(1u << bit);
                    memset(output, 0xa5, sizeof(output));
                    const auto result = aes_gcm_decrypt(key, {nonce, 12}, {aad, 33}, {cipher, size},
                                                        {tag, 8}, {output, sizeof(output)});
                    check(result.error == AeadError::authentication_failed && !result.bytes &&
                              test_filled(output, size, 0) &&
                              test_filled(output + size, sizeof(output) - size, 0xa5),
                          "GCM64 rejects every nonce/AAD/cipher/tag bit change and wipes attempted output "
                          "only");
                    fields[part][i] ^= static_cast<u8>(1u << bit);
                }
            }
        }
    }
    // Guard-page inputs expose any full-block read of a partial final block.
    const usize page = pages_page_size();
    auto* pages = static_cast<u8*>(pages_allocate(page * 2));
    check(pages != nullptr, "GCM64 guard allocation");
    if (pages) {
        const bool guarded = pages_protect(pages + page, page, PageAccess::none);
        check(guarded, "GCM64 guard protection");
        if (guarded) {
            for (u32 size = 0; size != 130; ++size) {
                auto* tail = pages + page - size;
                ++nonce[11];
                const auto enc = aes_gcm_encrypt(key, {nonce, 12}, {tail, size}, {tail, size},
                                                 {output, 160}, {tag, 8});
                check(enc.ok() && enc.bytes == size,
                      "GCM64 partial blocks respect inaccessible trailing page");
            }
            // Exact-sized destinations end at the guard page, including the
            // disjoint whole-buffer path's threshold and partial final blocks.
            u8 plain[2049]{}, expected[2065];
            AesGcmKey reference{};
            const bool initialized = aes_gcm_initialize(&reference, {secret, 16}).ok();
            check(initialized, "GCM64 guarded-output reference key");
            if (initialized) {
                constexpr u32 guarded_sizes[]{1023, 1024, 1025, 2047, 2048, 2049};
                for (u32 size : guarded_sizes) {
                    auto* tail = pages + page - size;
                    ++nonce[11];
                    check(aes_gcm_encrypt(reference, {nonce, 12}, {aad, 33}, {plain, size},
                                          {expected, size}, {expected + size, 16})
                              .ok(),
                          "GCM64 guarded-output full-tag reference");
                    check(aes_gcm_encrypt(key, {nonce, 12}, {aad, 33}, {plain, size}, {tail, size},
                                          {tag, 8})
                                  .ok() &&
                              bytes_equal(tail, expected, size) && bytes_equal(tag, expected + size, 8),
                          "GCM64 disjoint encryption writes exactly through the guard boundary");
                    check(
                        aes_gcm_decrypt(key, {nonce, 12}, {aad, 33}, {tail, size}, {tag, 8}, {tail, size})
                                .ok() &&
                            test_filled(tail, size, 0),
                        "GCM64 in-place decryption respects the guard boundary");
                    check(aes_gcm_decrypt(key, {nonce, 12}, {aad, 33}, {expected, size}, {tag, 8},
                                          {tail, size})
                                  .ok() &&
                              test_filled(tail, size, 0),
                          "GCM64 disjoint decryption writes exactly through the guard boundary");
                    tag[7] ^= 1;
                    memset(tail, 0xa5, size);
                    const auto rejected = aes_gcm_decrypt(key, {nonce, 12}, {aad, 33}, {expected, size},
                                                          {tag, 8}, {tail, size});
                    check(rejected.error == AeadError::authentication_failed && !rejected.bytes &&
                              test_filled(tail, size, 0),
                          "GCM64 rejects a bad multi-block tag and wipes exactly to the guard boundary");
                }
            }
            aes_gcm_release(&reference);
        }
        pages_release(pages, page * 2);
    }
    aes_gcm_release(&key);
}
} // namespace aes_gcm64_cases
} // namespace
void test_aes_gcm64(Check check) noexcept {
    using namespace aes_gcm64_cases;
    known_answers(check);
    matrix(check);
    boundaries(check);
}

namespace {
namespace xchacha_cases {

bool workspace_erased(const XChaChaKey& key) noexcept {
    return key.storage.data && test_filled(key.storage.data + 32, 32, 0);
}

void draft_vector(Check check) noexcept {
    // draft-irtf-cfrg-xchacha-03 A.3.1, independently published ciphertext/tag.
    u8 secret[32], nonce[24], aad[12], plaintext[114], expected[114], tag[16], packet[131];
    test_unhex("808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f", secret);
    test_unhex("404142434445464748494a4b4c4d4e4f5051525354555657", nonce);
    test_unhex("50515253c0c1c2c3c4c5c6c7", aad);
    test_unhex("4c616469657320616e642047656e746c656d656e206f662074686520636c6173"
          "73206f66202739393a204966204920636f756c64206f6666657220796f75206f"
          "6e6c79206f6e652074697020666f7220746865206675747572652c2073756e73"
          "637265656e20776f756c642062652069742e",
          plaintext);
    test_unhex("bd6d179d3e83d43b9576579493c0e939572a1700252bfaccbed2902c21396cbb"
          "731c7f1b0b4aa6440bf3a82f4eda7e39ae64c6708c54c216cb96b72e1213b452"
          "2f8c9ba40db5d945b11b69b982c1bb9e3f3fac2bc369488f76b2383565d3fff9"
          "21f9664c97637da9768812f615c68b13b52e",
          expected);
    test_unhex("c0875924c1c7987947deafd8780acf49", tag);
    XChaChaKey key{};
    check(xchacha_initialize(&key, {secret, 32}).ok(), "XChaCha draft-vector initialization");
    if (!key.storage.data) return;
    memset(packet, 0xa5, sizeof(packet));
    const auto enc =
        xchacha_encrypt(key, {nonce, 24}, {aad, 12}, {plaintext, 114}, {packet, 131}, {packet + 114, 16});
    check(enc.ok() && enc.bytes == 114 && bytes_equal(packet, expected, 114) &&
              bytes_equal(packet + 114, tag, 16) && packet[130] == 0xa5 && workspace_erased(key),
          "XChaCha matches draft ciphertext/tag and erases derived-key workspace");
    const auto dec =
        xchacha_decrypt(key, {nonce, 24}, {aad, 12}, {expected, 114}, {tag, 16}, {packet, 131});
    check(dec.ok() && dec.bytes == 114 && bytes_equal(packet, plaintext, 114) && workspace_erased(key),
          "XChaCha decrypts independently published draft ciphertext");
    u8* fields[]{nonce, aad, expected, tag};
    constexpr u32 lengths[]{24, 12, 114, 16};
    for (u32 part = 0; part != 4; ++part) {
        for (u32 i = 0; i != lengths[part]; ++i) {
            fields[part][i] ^= 1;
            memset(packet, 0xa5, sizeof(packet));
            const auto bad =
                xchacha_decrypt(key, {nonce, 24}, {aad, 12}, {expected, 114}, {tag, 16}, {packet, 131});
            check(bad.error == AeadError::authentication_failed && bad.bytes == 0 &&
                      test_filled(packet, 114, 0) && test_filled(packet + 114, 17, 0xa5) &&
                      workspace_erased(key),
                  "XChaCha rejects each altered nonce/AAD/ciphertext/tag byte and erases plaintext/key "
                  "workspace");
            fields[part][i] ^= 1;
        }
    }
    check(bytes_equal(key.storage.data, secret, 32),
          "XChaCha retains only its original key");
    xchacha_release(&key);
}

void matrix(Check check) noexcept {
    // Every ciphertext and tag is checked against the libsodium oracle digest.
    // The digests came from tools/xchacha_oracle.py (removed in 5d2c32982), never from MaiCord code.
    constexpr u32 sizes[]{0,   1,   2,    7,    15,   16,   17,   31,    32,    33,
                          63,  64,  65,   127,  128,  129,  255,  256,   257,   511,
                          512, 513, 1200, 1400, 4095, 4096, 4097, 16383, 16384, 16385};
    constexpr u32 aad_sizes[]{0, 1, 12, 15, 16, 17, 31, 32, 33, 64, 65};
    const char* digests[]{"d6481325d750ec73d176b256e2cdc5e3a9e852ce321cf963984363804dac79ab",
                          "9e6fecd7e5157f2d0495c7a3515ab6304c3eb522b2eacca67d89be7107e59f94",
                          "2c98569497b7a9f4ebd12d530b2fbb5d15e63659fe4fe40bb02c74c9cc827758",
                          "8a6af968b36be9e3be94ab30620baa9893041b307562c1c2398144e278ac5c11"};
    u8 plain[16385], packet[16385 + 17], aad[65], secret[32], nonce[24], digest[32], expected[32];
    for (u32 i = 0; i != sizeof(plain); ++i) plain[i] = static_cast<u8>(i * 37 + (i >> 3) + 11);
    for (u32 i = 0; i != sizeof(aad); ++i) aad[i] = static_cast<u8>(i * 19 + 5);
    for (u32 k = 0; k != 4; ++k) {
        for (u32 i = 0; i != 32; ++i)
            secret[i] = static_cast<u8>(k == 0 ? 0 : k == 1 ? 255 : k == 2 ? i : i * 13 + 39);
        XChaChaKey key{};
        check(xchacha_initialize(&key, {secret, 32}).ok(), "XChaCha matrix initialization");
        if (!key.storage.data) continue;
        const u8* retained_storage = key.storage.data;
        TestSha256 hash;
        test_sha256_begin(&hash);
        u32 counter = 0;
        for (u32 size : sizes) {
            for (u32 aad_size : aad_sizes) {
                ++counter;
                for (u32 i = 0; i != 4; ++i) nonce[i] = static_cast<u8>(counter >> (24 - i * 8));
                for (u32 i = 4; i != 24; ++i) nonce[i] = static_cast<u8>(i * 23 + counter * (i + 1));
                copy_bytes(packet, plain, size);
                packet[size + 16] = 0xa5;
                const auto enc = xchacha_encrypt(key, {nonce, 24}, {aad, aad_size}, {packet, size},
                                                 {packet, sizeof(packet)}, {packet + size, 16});
                check(enc.ok() && enc.bytes == size && packet[size + 16] == 0xa5 && workspace_erased(key),
                      "XChaCha matrix in-place encryption, adjacent tag and workspace erasure");
                test_sha256_update(&hash, packet, size + 16);
                const auto dec = xchacha_decrypt(key, {nonce, 24}, {aad, aad_size}, {packet, size},
                                                 {packet + size, 16}, {packet, sizeof(packet)});
                check(
                    dec.ok() && dec.bytes == size && bytes_equal(packet, plain, size) &&
                        packet[size + 16] == 0xa5 && workspace_erased(key) &&
                        key.storage.data == retained_storage,
                    "XChaCha matrix in-place authenticated round trip retains only original key/workspace");
            }
        }
        test_sha256_finish(&hash, digest);
        test_unhex(digests[k], expected);
        check(bytes_equal(digest, expected, 32),
              "XChaCha ciphertexts/tags match independent libsodium matrix");
        check(bytes_equal(key.storage.data, secret, 32),
              "XChaCha matrix original key unchanged");
        xchacha_release(&key);
        check(!key.storage.data && !key.storage.capacity,
              "XChaCha releases all retained key storage");
        xchacha_release(&key);
    }
}

void boundaries(Check check) noexcept {
    u8 secret[32]{}, nonce[24]{}, plain[33]{}, tag[16], output[64];
    XChaChaKey key{};
    constexpr u32 invalid_key_sizes[]{0, 16, 24, 31, 33};
    for (u32 size : invalid_key_sizes)
        check(xchacha_initialize(&key, {secret, size}).error == AeadError::invalid_input &&
                  !key.storage.data,
              "XChaCha requires exactly 32 key bytes");
    check(xchacha_initialize(&key, {secret, 32}).ok(), "XChaCha boundary initialization");
    if (!key.storage.data) return;
    const u8* retained_storage = key.storage.data;
    check(xchacha_initialize(&key, {secret, 32}).error == AeadError::invalid_input &&
              key.storage.data == retained_storage,
          "XChaCha rejects overwriting live key storage");
    check(xchacha_encrypt(key, {nonce, 24}, {}, {}, {}, {tag, 16}).ok(),
          "XChaCha authenticates empty data with null payload pointers");
    tag[0] ^= 1;
    const auto bad_empty = xchacha_decrypt(key, {nonce, 24}, {}, {}, {tag, 16}, {});
    check(bad_empty.error == AeadError::authentication_failed && bad_empty.bytes == 0 &&
              workspace_erased(key),
          "XChaCha rejects wrong tag for empty data");
    check(xchacha_encrypt(key, {nonce, 24}, {}, {plain, 33}, {output, 64}, {tag, 16}).ok(),
          "XChaCha failure fixture encryption");
    tag[0] ^= 1;
    const auto bad_inplace = xchacha_decrypt(key, {nonce, 24}, {}, {output, 33}, {tag, 16}, {output, 64});
    check(bad_inplace.error == AeadError::authentication_failed && test_filled(output, 33, 0) &&
              workspace_erased(key),
          "XChaCha failed in-place authentication erases plaintext and key workspace");
    xchacha_release(&key);
    check(xchacha_decrypt(key, {nonce, 24}, {}, {}, {tag, 16}, {}).error == AeadError::not_initialized,
          "XChaCha rejects use after release");
    check(xchacha_initialize(&key, {secret, 32}).ok(), "XChaCha reinitializes released owner");
    xchacha_release(&key);
}
} // namespace xchacha_cases
} // namespace

void test_xchacha20_poly1305(Check check) noexcept {
    using namespace xchacha_cases;
    draft_vector(check);
    matrix(check);
    boundaries(check);
}

namespace {
namespace p256_cases {
#include "../../data/p256_vectors.hpp"
void scalar_corpus(Check check) noexcept {
    constexpr P256Kind kinds[]{P256Kind::ecdh, P256Kind::ecdsa};
    for (auto kind : kinds) {
        TestSha256 hash;
        test_sha256_begin(&hash);
        for (const auto* hex : p256_scalars) {
            u8 scalar[32], exported[48], point[80];
            test_unhex(hex, scalar);
            memset(exported, 0xa5, sizeof(exported));
            memset(point, 0xa5, sizeof(point));
            P256Key key{};
            check(p256_import_private(&key, kind, {scalar, 32}).ok(),
                  "CNG derives P256 public point directly from scalar");
            if (key.handle) {
                check(p256_export_public(key, {point, 80}).ok() && test_filled(point + 65, 15, 0xa5),
                      "P256 public export preserves tail");
                check(p256_export_private(key, {exported, 48}).ok() && bytes_equal(scalar, exported, 32) &&
                          test_filled(exported + 32, 16, 0xa5),
                      "P256 scalar import/export preserves exact full-width big-endian value");
                test_sha256_update(&hash, point, 65);
            }
            p256_release(&key);
            secure_clear_bytes(scalar, sizeof(scalar));
            secure_clear_bytes(exported, sizeof(exported));
        }
        u8 expected[32], actual[32];
        test_unhex(p256_public_digest, expected);
        test_sha256_finish(&hash, actual);
        check(bytes_equal(actual, expected, 32),
              "P256 all scalar bits, order boundary and random scalars match independent OpenSSL points");
    }
}
void vectors(Check check) noexcept {
    for (const auto& v : p256_vectors) {
        u8 scalar[32], point[65], peer[65], shared[32], output[80], digest[32], signature[64];
        test_unhex(v.scalar, scalar);
        test_unhex(v.point, point);
        test_unhex(v.peer, peer);
        test_unhex(v.shared, shared);
        test_unhex(v.digest, digest);
        test_unhex(v.signature, signature);
        P256Key dh{}, other{}, signing{}, verifier{};
        check(p256_import_private(&dh, P256Kind::ecdh, {scalar, 32}, {point, 65}).ok() &&
                  p256_import_public(&other, P256Kind::ecdh, {peer, 65}).ok(),
              "P256 independent ECDH key imports");
        memset(output, 0xa5, sizeof(output));
        check(p256_ecdh(dh, other, {output, 80}).ok() && bytes_equal(output, shared, 32) &&
                  test_filled(output + 32, 48, 0xa5),
              "P256 raw ECDH matches OpenSSL including leading-zero big-endian shared secret");
        check(p256_import_private(&signing, P256Kind::ecdsa, {scalar, 32}).ok() &&
                  p256_import_public(&verifier, P256Kind::ecdsa, {point, 65}).ok(),
              "P256 signature key imports");
        check(p256_verify_digest(verifier, {digest, 32}, {signature, 64}).ok(),
              "CNG verifies independent OpenSSL P1363 signature");
        for (u32 i = 0; i != 64; ++i) {
            signature[i] ^= 1;
            check(!p256_verify_digest(verifier, {digest, 32}, {signature, 64}).ok(),
                  "P256 signature tampering is rejected");
            signature[i] ^= 1;
        }
        digest[0] ^= 1;
        check(p256_verify_digest(verifier, {digest, 32}, {signature, 64}).error ==
                  P256Error::invalid_signature,
              "P256 wrong digest has distinct authentication failure");
        digest[0] ^= 1;
        memset(output, 0xa5, sizeof(output));
        check(p256_sign_digest(signing, {digest, 32}, {output, 80}).ok() && test_filled(output + 64, 16, 0xa5) &&
                  p256_verify_digest(verifier, {digest, 32}, {output, 64}).ok(),
              "P256 native signature verifies and preserves tail");
        p256_release(&dh);
        p256_release(&other);
        p256_release(&signing);
        p256_release(&verifier);
        secure_clear_bytes(scalar, sizeof(scalar));
        secure_clear_bytes(shared, sizeof(shared));
        secure_clear_bytes(output, sizeof(output));
    }
}
void boundaries(Check check) noexcept {
    P256Key key{}, pub{}, wrong{};
    u8 scalar[32]{}, point[65], output[80], digest[32]{}, signature[64];
    scalar[31] = 1;
    check(p256_import_private(&key, P256Kind::ecdsa, {scalar, 32}).ok(), "P256 boundary signing key");
    check(p256_export_public(key, {point, 65}).ok() &&
              p256_import_public(&pub, P256Kind::ecdsa, {point, 65}).ok(),
          "P256 boundary verifier");
    check(p256_generate(&key, P256Kind::ecdsa).error == P256Error::invalid_input,
          "P256 cannot replace a live key owner");
    memset(output, 0xa5, sizeof(output));
    for (u32 n = 0; n != 65; ++n)
        check(p256_export_public(key, {output, n}).error == P256Error::output_capacity &&
                  test_filled(output, 80, 0xa5),
              "P256 short public output unchanged");
    for (u32 n = 0; n != 64; ++n)
        check(p256_sign_digest(key, {digest, 32}, {output, n}).error == P256Error::output_capacity &&
                  test_filled(output, 80, 0xa5),
              "P256 short signature output unchanged");
    check(p256_export_private(pub, {output, 32}).error == P256Error::private_required &&
              p256_sign_digest(pub, {digest, 32}, {output, 64}).error == P256Error::private_required,
          "P256 public owner cannot expose private material or sign");
    scalar[31] = 2;
    check(!p256_import_private(&wrong, P256Kind::ecdh, {scalar, 32}, {point, 65}).ok() && !wrong.handle,
          "P256 rejects a mismatched public/private key pair");
    memset(scalar, 0, sizeof(scalar));
    check(!p256_import_private(&wrong, P256Kind::ecdh, {scalar, 32}).ok(), "P256 rejects zero scalar");
    test_unhex("ffffffff00000000ffffffffffffffffbce6faada7179e84f3b9cac2fc632551", scalar);
    check(!p256_import_private(&wrong, P256Kind::ecdh, {scalar, 32}).ok(),
          "P256 rejects group order instead of reducing it");
    memset(scalar, 0xff, sizeof(scalar));
    check(!p256_import_private(&wrong, P256Kind::ecdh, {scalar, 32}).ok(),
          "P256 rejects scalar beyond order");
    memset(point, 0, sizeof(point));
    point[0] = 4;
    check(!p256_import_public(&wrong, P256Kind::ecdh, {point, 65}).ok(),
          "P256 rejects point at infinity/zero coordinates");
    memset(point + 1, 0xff, 64);
    check(!p256_import_public(&wrong, P256Kind::ecdh, {point, 65}).ok(),
          "P256 CNG rejects off-curve coordinates");
    P256Key generated{}, second{}, verifier{};
    u8 generated_point[65], second_point[65];
    check(p256_generate(&generated, P256Kind::ecdsa).ok() &&
              p256_sign_digest(generated, {digest, 32}, {signature, 64}).ok(),
          "P256 generates fresh native signing key");
    check(p256_generate(&second, P256Kind::ecdsa).ok() &&
              p256_export_public(generated, {generated_point, 65}).ok() &&
              p256_export_public(second, {second_point, 65}).ok() && generated_point[0] == 4 &&
              !bytes_equal(generated_point, second_point, 65) &&
              p256_import_public(&verifier, P256Kind::ecdsa, {generated_point, 65}).ok() &&
              p256_verify_digest(verifier, {digest, 32}, {signature, 64}).ok(),
          "P256 generated keys are distinct and verify with their exported public point");
    p256_release(&verifier);
    p256_release(&second);
    p256_release(&generated);
    check(p256_generate(&wrong, P256Kind::ecdh).ok() &&
              p256_sign_digest(wrong, {digest, 32}, {output, 64}).error == P256Error::wrong_kind &&
              p256_ecdh(key, wrong, {output, 32}).error == P256Error::wrong_kind,
          "P256 purpose separation prevents ECDH/ECDSA misuse");
    p256_release(&key);
    p256_release(&pub);
    p256_release(&wrong);
    p256_release(&key);
    check(!key.handle && !key.has_private, "P256 release retires handle and private capability");
    secure_clear_bytes(scalar, sizeof(scalar));
}
void guards(Check check) noexcept {
    const usize page = pages_page_size();
    auto* input = static_cast<u8*>(pages_allocate(page * 2));
    auto* output = static_cast<u8*>(pages_allocate(page * 2));
    const bool ready = input && output && pages_protect(input + page, page, PageAccess::none) &&
                       pages_protect(output + page, page, PageAccess::none);
    check(ready, "P256 guarded input and output pages");
    P256Key signing{}, verifying{}, dh{}, peer{};
    if (ready) {
        auto* scalar = input + page - 32;
        test_unhex(p256_vectors[0].scalar, scalar);
        check(pages_protect(input, page, PageAccess::read), "P256 immutable scalar input");
        check(p256_import_private(&signing, P256Kind::ecdsa, {scalar, 32}).ok() &&
                  p256_import_private(&dh, P256Kind::ecdh, {scalar, 32}).ok(),
              "P256 scalar imports respect inaccessible following page");
        check(p256_export_private(signing, {output + page - 32, 32}).ok() &&
                  bytes_equal(scalar, output + page - 32, 32),
              "P256 private export respects exact guard capacity");
        check(p256_export_public(signing, {output + page - 65, 65}).ok() &&
                  p256_import_public(&verifying, P256Kind::ecdsa, {output + page - 65, 65}).ok() &&
                  p256_import_public(&peer, P256Kind::ecdh, {output + page - 65, 65}).ok(),
              "P256 public import/export respects exact SEC1 guarded boundary");
        check(pages_protect(input, page, PageAccess::read_write), "P256 guarded input restore");
        auto* digest = input + page - 32;
        test_unhex(p256_vectors[0].digest, digest);
        check(pages_protect(input, page, PageAccess::read), "P256 immutable digest input");
        check(p256_sign_digest(signing, {digest, 32}, {output + page - 64, 64}).ok() &&
                  p256_verify_digest(verifying, {digest, 32}, {output + page - 64, 64}).ok(),
              "P256 signature sign/verify respects exact digest and signature boundaries");
        u8 unchanged[32];
        memset(unchanged, 0xa5, sizeof(unchanged));
        for (u32 n = 0; n != 32; ++n)
            check(p256_ecdh(dh, peer, {unchanged, n}).error == P256Error::output_capacity &&
                      p256_export_private(signing, {unchanged, n}).error == P256Error::output_capacity &&
                      test_filled(unchanged, 32, 0xa5),
                  "P256 short private/shared-secret outputs remain untouched");
        check(p256_ecdh(dh, peer, {output + page - 32, 32}).ok(), "P256 raw shared-secret output respects guard");
    }
    p256_release(&signing);
    p256_release(&verifying);
    p256_release(&dh);
    p256_release(&peer);
    if (input) pages_release(input, page * 2);
    if (output) pages_release(output, page * 2);
}
} // namespace p256_cases
} // namespace
void test_p256(Check check) noexcept {
    using namespace p256_cases;
    scalar_corpus(check);
    vectors(check);
    boundaries(check);
    guards(check);
}

// SHA-256, HMAC-SHA-256 and HKDF-SHA-256 against the published vectors (FIPS 180-4 examples, RFC 4231, RFC 5869; an
// expansion is one block, so the RFC 5869 outputs are compared over their first 32 or 12 bytes) and the refusal of a
// workspace that was never initialized. Values that no RFC lists (the empty-key HMAC, a 16-byte pseudorandom key) come
// from Python's hashlib and hmac.
namespace {
namespace kdf_cases {

ConstSlice<u8> text(const char* value) noexcept {
    return {reinterpret_cast<const u8*>(value), c_string_length(value)};
}

bool equals_hex(const u8* actual, const char* hex) noexcept {
    u8 expected[256];
    const u32 bytes = test_unhex(hex, expected);
    return bytes_equal(actual, expected, bytes);
}

void sha256_vectors(Check check, KdfSha256Workspace& workspace) noexcept {
    u8 out[40];
    memset(out, 0xa5, sizeof(out));
    const auto empty = sha256(workspace, {}, {out, 40});
    check(empty.ok() && empty.bytes == 32 &&
              equals_hex(out, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855") &&
              test_filled(out + 32, 8, 0xa5),
          "SHA-256 of nothing, with the excess capacity preserved");
    const ConstSlice<u8> abc[]{text("abc")};
    check(sha256(workspace, {abc, 1}, {out, 32}).ok() &&
              equals_hex(out, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"),
          "SHA-256 of abc");
    const ConstSlice<u8> split[]{text("a"), text("b"), {}, text("c")};
    check(sha256(workspace, {split, 4}, {out, 32}).ok() &&
              equals_hex(out, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"),
          "SHA-256 over segments, an empty one included");
    const ConstSlice<u8> two_blocks[]{text("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")};
    check(sha256(workspace, {two_blocks, 1}, {out, 32}).ok() &&
              equals_hex(out, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"),
          "SHA-256 of the two-block FIPS message");
    static u8 thousand[1000];
    memset(thousand, 'a', sizeof(thousand));
    ConstSlice<u8> million[1000];
    for (auto& part : million) part = {thousand, 1000};
    check(sha256(workspace, {million, 1000}, {out, 32}).ok() &&
              equals_hex(out, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"),
          "SHA-256 of a million a in a thousand segments");
}

void hmac_vectors(Check check, KdfSha256Workspace& workspace) noexcept {
    u8 key[131], data[152], out[32];
    // RFC 4231 test cases 1 to 4, 6 and 7.
    memset(key, 0x0b, 20);
    const ConstSlice<u8> hi[]{text("Hi There")};
    check(hmac_sha256(workspace, {key, 20}, {hi, 1}, {out, 32}).ok() &&
              equals_hex(out, "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7"),
          "HMAC-SHA-256 RFC 4231 case 1");
    const ConstSlice<u8> jefe[]{text("what do ya want for nothing?")};
    check(hmac_sha256(workspace, text("Jefe"), {jefe, 1}, {out, 32}).ok() &&
              equals_hex(out, "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843"),
          "HMAC-SHA-256 RFC 4231 case 2");
    memset(key, 0xaa, 20);
    memset(data, 0xdd, 50);
    const ConstSlice<u8> dd[]{{data, 50}};
    check(hmac_sha256(workspace, {key, 20}, {dd, 1}, {out, 32}).ok() &&
              equals_hex(out, "773ea91e36800e46854db8ebd09181a72959098b3ef8c122d9635514ced565fe"),
          "HMAC-SHA-256 RFC 4231 case 3");
    for (u32 i = 0; i != 25; ++i) key[i] = static_cast<u8>(i + 1);
    memset(data, 0xcd, 50);
    check(hmac_sha256(workspace, {key, 25}, {dd, 1}, {out, 32}).ok() &&
              equals_hex(out, "82558a389a443c0ea4cc819899f2083a85f0faa3e578f8077a2e3ff46729665b"),
          "HMAC-SHA-256 RFC 4231 case 4");
    memset(key, 0xaa, 131);
    const ConstSlice<u8> first_hash[]{text("Test Using Larger Than Block-Size Key - Hash Key First")};
    check(hmac_sha256(workspace, {key, 131}, {first_hash, 1}, {out, 32}).ok() &&
              equals_hex(out, "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54"),
          "HMAC-SHA-256 RFC 4231 case 6, a key longer than the block");
    const ConstSlice<u8> long_data[]{text("This is a test using a larger than block-size key and a larger than block-size data. "),
                                     text("The key needs to be hashed before being used by the HMAC algorithm.")};
    check(hmac_sha256(workspace, {key, 131}, {long_data, 2}, {out, 32}).ok() &&
              equals_hex(out, "9b09ffa71b942fcb27635fbcd5b0e944bfdc63644f0713938a7f51535c3a35e2"),
          "HMAC-SHA-256 RFC 4231 case 7, in two segments");
    const ConstSlice<u8> abc[]{text("abc")};
    check(hmac_sha256(workspace, {}, {abc, 1}, {out, 32}).ok() &&
              equals_hex(out, "fd7adb152c05ef80dccf50a1fa4c05d5a3ec6da95575fc312ae7c5d091836351"),
          "an empty HMAC key is a valid key, not an unkeyed hash");
    memset(key, 0x0b, 20);
    const ConstSlice<u8> there[]{text("There")};
    check(hmac_sha256_prefixed(workspace, {key, 20}, text("Hi "), {there, 1}, {out, 32}).ok() &&
              equals_hex(out, "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7"),
          "a prefixed HMAC equals the HMAC of the concatenation");
}

void hkdf_vectors(Check check, KdfSha256Workspace& workspace) noexcept {
    u8 ikm[80], salt[80], info[80], prk[32], okm[32];
    // RFC 5869 A.1.
    memset(ikm, 0x0b, 22);
    for (u32 i = 0; i != 13; ++i) salt[i] = static_cast<u8>(i);
    for (u32 i = 0; i != 10; ++i) info[i] = static_cast<u8>(0xf0 + i);
    ConstSlice<u8> info_parts[]{{info, 10}};
    check(hkdf_sha256_extract(workspace, {salt, 13}, {ikm, 22}, {prk, 32}).ok() &&
              equals_hex(prk, "077709362c2e32df0ddc3f0dc47bba6390b6c73bb50f9c3122ec844ad7c2b3e5"),
          "HKDF RFC 5869 A.1 extract");
    check(hkdf_sha256_expand(workspace, {prk, 32}, {info_parts, 1}, {okm, 32}).ok() &&
              equals_hex(okm, "3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf"),
          "HKDF RFC 5869 A.1 expand");
    // A.2: 80-byte inputs, the info in two segments.
    u8 long_salt[80], long_info[80];
    for (u32 i = 0; i != 80; ++i) {
        ikm[i] = static_cast<u8>(i);
        long_salt[i] = static_cast<u8>(0x60 + i);
        long_info[i] = static_cast<u8>(0xb0 + i);
    }
    const ConstSlice<u8> long_info_parts[]{{long_info, 30}, {long_info + 30, 50}};
    check(hkdf_sha256_extract(workspace, {long_salt, 80}, {ikm, 80}, {prk, 32}).ok() &&
              equals_hex(prk, "06a6b88c5853361a06104c9ceb35b45cef760014904671014a193f40c15fc244"),
          "HKDF RFC 5869 A.2 extract");
    check(hkdf_sha256_expand(workspace, {prk, 32}, {long_info_parts, 2}, {okm, 32}).ok() &&
              equals_hex(okm, "b11e398dc80327a1c8e7f78c596a49344f012eda2d4efad8a050cc4c19afa97c"),
          "HKDF RFC 5869 A.2 expand");
    // A.3: empty salt and info.
    memset(ikm, 0x0b, 22);
    check(hkdf_sha256_extract(workspace, {}, {ikm, 22}, {prk, 32}).ok() &&
              equals_hex(prk, "19ef24a32c717b167f33a91d6f648bdf96596776afdb6377ac434c1c293ccb04"),
          "HKDF RFC 5869 A.3 extract with an empty salt");
    const auto short_output = hkdf_sha256_expand(workspace, {prk, 32}, {}, {okm, 12});
    check(short_output.ok() && short_output.bytes == 12 && equals_hex(okm, "8da4e775a563c18f715f802a"),
          "HKDF RFC 5869 A.3 expand with no info, to a 12-byte nonce");
    // A 16-byte pseudorandom key is accepted (the DAVE ratchet seed).
    u8 short_prk[16];
    for (u32 i = 0; i != 16; ++i) short_prk[i] = static_cast<u8>(i);
    const ConstSlice<u8> word[]{text("info")};
    check(hkdf_sha256_expand(workspace, {short_prk, 16}, {word, 1}, {okm, 32}).ok() &&
              equals_hex(okm, "80fead2937e205140e296c7af7d6ebaecc6f0e7f105ce1d370eeefc9676e8551"),
          "HKDF expands a 16-byte key");
}

} // namespace kdf_cases
} // namespace

void test_kdf_sha256(Check check) noexcept {
    using namespace kdf_cases;
    KdfSha256Workspace workspace{};
    check(kdf_sha256_initialize(&workspace).ok() && workspace.storage.data,
          "KDF workspace initialization");
    if (!workspace.storage.data) return;
    sha256_vectors(check, workspace);
    hmac_vectors(check, workspace);
    hkdf_vectors(check, workspace);
    kdf_sha256_release(&workspace);
    check(!workspace.storage.data, "KDF workspace release clears the owner");
    kdf_sha256_release(&workspace);
}

namespace {
namespace random_cases {

// How many distinct byte values the bytes hold.
u32 distinct(const u8* data, u32 count) noexcept {
    bool seen[256]{};
    u32 total = 0;
    for (u32 i = 0; i != count; ++i)
        if (!seen[data[i]]) {
            seen[data[i]] = true;
            ++total;
        }
    return total;
}

} // namespace random_cases
} // namespace

void test_secure_random(Check check) noexcept {
    using namespace random_cases;
    u8 first[32], second[32];
    check(secure_random_fill({first, 32}).ok() && secure_random_fill({second, 32}).ok() && !bytes_equal(first, second, 32),
          "two 32-byte random fills differ");
    check(distinct(first, 32) > 8, "a random fill is not a constant run");
    // Larger than any single getrandom guarantee: the fill loops until every byte is written.
    static u8 large[1 << 20];
    memset(large, 0, sizeof(large));
    check(secure_random_fill({large, sizeof(large)}).ok() && distinct(large, sizeof(large)) == 256 &&
              distinct(large + sizeof(large) - 4096, 4096) > 200,
          "a 1 MiB random fill reaches its last byte");
    // An exact-size destination at the end of a page does not write past it.
    u8 edge[300];
    memset(edge, 0xa5, sizeof(edge));
    check(secure_random_fill({edge + 1, 257}).ok() && edge[0] == 0xa5 && test_filled(edge + 258, 42, 0xa5),
          "random fill writes exactly the requested bytes");
    u32 a = 0, b = 0;
    check(secure_random_u32(&a).ok() && secure_random_u32(&b).ok() && (a != b || a != 0),
          "random u32 values come from the generator");
}

// The incremental SHA-256 and MD5 of hash_stream.hpp: published digests, chunk-size independence and the lifecycle.
namespace {
namespace hash_stream_cases {

bool equals_hex(const u8* actual, const char* hex) noexcept {
    u8 expected[32];
    const u32 bytes = test_unhex(hex, expected);
    return bytes_equal(actual, expected, bytes);
}

// Hashes `data` in chunks of `chunk` bytes; false when any call failed.
bool run(HashAlgorithm algorithm, const u8* data, u32 bytes, u32 chunk, u8* digest, u32 digest_bytes) noexcept {
    HashStream stream = nullptr;
    if (hash_stream_begin(&stream, algorithm) < 0 || !stream) return false;
    bool good = true;
    for (u32 at = 0; good && at < bytes; at += chunk)
        good = hash_stream_update(stream, data + at, bytes - at < chunk ? bytes - at : chunk) >= 0;
    good = good && hash_stream_finish(stream, digest, digest_bytes) >= 0;
    hash_stream_destroy(stream);
    return good;
}

} // namespace hash_stream_cases
} // namespace

void test_hash_stream(Check check) noexcept {
    using namespace hash_stream_cases;
    u8 digest[40];
    memset(digest, 0xa5, sizeof(digest));
    check(run(HashAlgorithm::sha256, nullptr, 0, 1, digest, 32) &&
              equals_hex(digest, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"),
          "SHA-256 stream of nothing");
    const u8 abc[]{'a', 'b', 'c'};
    check(run(HashAlgorithm::sha256, abc, 3, 3, digest, 32) &&
              equals_hex(digest, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"),
          "SHA-256 stream of abc");
    check(run(HashAlgorithm::md5, abc, 3, 1, digest, 16) && equals_hex(digest, "900150983cd24fb0d6963f7d28e17f72"),
          "MD5 stream of abc");
    check(run(HashAlgorithm::md5, nullptr, 0, 1, digest, 16) && equals_hex(digest, "d41d8cd98f00b204e9800998ecf8427e"),
          "MD5 stream of nothing");

    // Any chunking of 100,003 bytes gives the digest of an independent implementation.
    static u8 data[100003];
    for (u32 i = 0; i != sizeof(data); ++i) data[i] = static_cast<u8>(i * 31 + (i >> 7));
    TestSha256 reference;
    test_sha256_begin(&reference);
    test_sha256_update(&reference, data, sizeof(data));
    u8 expected[32];
    test_sha256_finish(&reference, expected);
    constexpr u32 chunks[]{1, 63, 64, 65, 4096, 8192, 100003};
    bool chunking = true;
    for (u32 chunk : chunks)
        chunking = chunking && run(HashAlgorithm::sha256, data, sizeof(data), chunk, digest, 32) && bytes_equal(digest, expected, 32);
    check(chunking, "SHA-256 stream digests do not depend on the chunking");

    // Lifecycle: the digest is written into the front of a larger buffer and its tail is kept.
    memset(digest, 0xa5, sizeof(digest));
    HashStream stream = nullptr;
    check(hash_stream_begin(&stream, HashAlgorithm::sha256) >= 0 && hash_stream_update(stream, abc, 3) >= 0 &&
              hash_stream_finish(stream, digest, 32) >= 0 &&
              equals_hex(digest, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") &&
              test_filled(digest + 32, 8, 0xa5),
          "a stream finishes into the front of a larger buffer and keeps its tail");
    check(hash_stream_destroy(stream) >= 0, "a stream is destroyed");
}
} // namespace maicord
