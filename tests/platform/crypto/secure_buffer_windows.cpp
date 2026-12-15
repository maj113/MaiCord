// secure_buffer.hpp on Windows (src/platform/crypto/secure_buffer.cpp): a released buffer and DPAPI's plaintext output
// are cleared before their memory is freed, and a decryption that fails or opens no bytes leaves the destination as it
// was. The source is compiled here with its free and decrypt calls wrapped, so the test sees the bytes as they are
// freed.
#include "maicord/platform/crypto/secure_buffer.hpp"
#include "maicord/sys/crypto.hpp"
#include "../../support/test_check.hpp"

namespace maicord::secure_buffer_test {
const void* watched; // the block whose bytes the next free of it inspects
u32 watched_bytes;
bool freed, cleared, fail_decrypt;

void inspect(const void* block) noexcept {
    if (!watched || block != watched) return;
    cleared = test_filled(static_cast<const u8*>(block), watched_bytes, 0);
    freed = true;
    watched = nullptr;
}
void watch(const void* block, u32 bytes) noexcept {
    watched = block;
    watched_bytes = bytes;
    freed = cleared = false;
}
BOOL WINAPI heap_free(HANDLE heap, DWORD flags, LPVOID block) noexcept {
    inspect(block);
    return HeapFree(heap, flags, block);
}
HLOCAL WINAPI local_free(HLOCAL block) noexcept {
    inspect(block);
    return LocalFree(block);
}
BOOL WINAPI decrypt(DATA_BLOB* input, LPWSTR* description, DATA_BLOB* entropy, PVOID reserved,
                    CRYPTPROTECT_PROMPTSTRUCT* prompt, DWORD flags, DATA_BLOB* output) noexcept {
    if (fail_decrypt) {
        SetLastError(ERROR_INVALID_DATA);
        return FALSE;
    }
    const BOOL result = CryptUnprotectData(input, description, entropy, reserved, prompt, flags, output);
    if (result) watch(output->pbData, output->cbData);
    return result;
}
} // namespace maicord::secure_buffer_test

// Before the first include of core/heap.hpp, so that heap_free calls the wrapper.
#define HeapFree maicord::secure_buffer_test::heap_free
#define LocalFree maicord::secure_buffer_test::local_free
#define CryptUnprotectData maicord::secure_buffer_test::decrypt
#include "../../../src/platform/crypto/secure_buffer.cpp"
#undef HeapFree
#undef LocalFree
#undef CryptUnprotectData

namespace maicord::secure_buffer_test {

void release_case() noexcept {
    SecureBuffer buffer{};
    u8 secret[100];
    memset(secret, 0x5a, sizeof(secret));
    check(secure_buffer_initialize(&buffer, sizeof(secret)).ok() && buffer.data &&
              buffer.capacity == sizeof(secret) && secure_buffer_assign(&buffer, {secret, sizeof(secret)}).ok(),
          "secure buffer holds a value");
    watch(buffer.data, buffer.capacity);
    secure_buffer_release(&buffer);
    check(freed && cleared && !buffer.data && !buffer.capacity && !buffer.bytes,
          "release clears the whole capacity before the memory is freed");
}

void dpapi_cases() noexcept {
    const u8 secret[] = {'f', 'i', 'x', 't', 'u', 'r', 'e'};
    const u8 sentinel[] = {0x7e, 0x53, 0x19};
    SecureBuffer input{}, output{};
    u8 sealed[1024];
    const bool ready = secure_buffer_initialize(&input, 64).ok() && secure_buffer_initialize(&output, 64).ok() &&
                       secure_buffer_assign(&input, {secret, sizeof(secret)}).ok();
    const SecureBufferResult protected_result =
        ready ? secure_buffer_protect_user_bound(input, {}, {sealed, sizeof(sealed)}) : SecureBufferResult{};
    check(ready && protected_result.ok(), "DPAPI protects a secret");
    if (protected_result.ok()) {
        check(secure_buffer_unprotect_user_bound({sealed, protected_result.bytes}, {}, &output).ok() &&
                  output.bytes == sizeof(secret) && bytes_equal(output.data, secret, sizeof(secret)),
              "DPAPI opens the secret into the destination");
        check(freed && cleared, "DPAPI's plaintext output is cleared before it is freed");

        secure_buffer_assign(&output, {sentinel, sizeof(sentinel)});
        fail_decrypt = true;
        const SecureBufferResult failed =
            secure_buffer_unprotect_user_bound({sealed, protected_result.bytes}, {}, &output);
        fail_decrypt = false;
        check(failed.error == SecureBufferError::unprotect_failed && failed.native_error == ERROR_INVALID_DATA &&
                  output.bytes == sizeof(sentinel) && bytes_equal(output.data, sentinel, sizeof(sentinel)),
              "a failed decryption reports its error and keeps the destination");
    }
    // DPAPI seals an empty plaintext too; such a blob (from a file) opens to nothing, which is no secret.
    DATA_BLOB empty_input{0, sealed};
    DATA_BLOB empty_blob{};
    if (CryptProtectData(&empty_input, L"empty", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &empty_blob)) {
        secure_buffer_assign(&output, {sentinel, sizeof(sentinel)});
        const SecureBufferResult empty =
            secure_buffer_unprotect_user_bound({empty_blob.pbData, empty_blob.cbData}, {}, &output);
        check(empty.error == SecureBufferError::unprotect_failed && empty.native_error == ERROR_INVALID_DATA &&
                  output.bytes == sizeof(sentinel) && bytes_equal(output.data, sentinel, sizeof(sentinel)),
              "an empty plaintext is refused and keeps the destination");
        LocalFree(empty_blob.pbData);
    } else {
        check(false, "DPAPI protects an empty plaintext");
    }
    secure_buffer_release(&input);
    secure_buffer_release(&output);
}

} // namespace maicord::secure_buffer_test

MAICORD_TEST_ENTRY(maicord_secure_buffer_windows_entry) {
    maicord::secure_buffer_test::release_case();
    maicord::secure_buffer_test::dpapi_cases();
    maicord::test_exit(maicord::g_failures, "maicord_secure_buffer_windows");
}
