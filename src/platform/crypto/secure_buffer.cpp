#include "maicord/core/win32_process.hpp"
#include "maicord/platform/crypto/secure_buffer.hpp"
#include "maicord/core/heap.hpp"
#include "maicord/core/memory.hpp"
#include "maicord/core/scratch_pages.hpp"

#include "maicord/sys/crypto.hpp"

#include "secure_buffer_shared.inc"

namespace maicord {
namespace {

SecureBufferResult invalid_input() noexcept {
    return failure(SecureBufferError::invalid_input, ERROR_INVALID_PARAMETER);
}

// HeapAlloc sets no error number.
SecureBufferResult no_memory() noexcept {
    return failure(SecureBufferError::allocation_failed, ERROR_NOT_ENOUGH_MEMORY);
}

// A DPAPI blob is the plaintext plus a few hundred bytes; this leaves headroom.
constexpr u32 kProtectedOverheadGuess = 1024;

} // namespace

// The callers (plugin secrets, the startup shell key and the two _block callers) give a filled plaintext and arrays of
// their own.
SecureBufferResult secure_buffer_protect_user_bound(const SecureBuffer& plaintext, ConstSlice<u8> entropy,
                                                    Slice<u8> protected_output) noexcept {
    DATA_BLOB input{plaintext.bytes, plaintext.data};
    DATA_BLOB entropy_blob{entropy.count, const_cast<u8*>(entropy.data)};
    DATA_BLOB* entropy_pointer = entropy.count == 0 ? nullptr : &entropy_blob;
    DATA_BLOB output{};
    if (!CryptProtectData(&input, L"MaiCord credential", entropy_pointer, nullptr, nullptr,
                          CRYPTPROTECT_UI_FORBIDDEN, &output))
        return failure(SecureBufferError::protect_failed, thread_last_error());
    const u32 required = output.cbData;
    SecureBufferResult result = success(required);
    if (required > protected_output.count) {
        result = failure(SecureBufferError::output_too_small, 0, required);
    } else {
        copy_bytes(protected_output.data, output.pbData, required);
    }
    SecureZeroMemory(output.pbData, output.cbData);
    LocalFree(output.pbData);
    return result;
}

// The callers (account profile and session store) give their own outputs and a constant header below the maximum.
SecureBufferResult secure_buffer_protect_user_bound_block(const SecureBuffer& plaintext, ConstSlice<u8> entropy,
                                                          u32 header_bytes, u32 maximum_bytes, u8** block,
                                                          u32* block_bytes) noexcept {
    *block = nullptr;
    *block_bytes = 0;
    const u32 maximum_protected = maximum_bytes - header_bytes;
    // DPAPI adds a few hundred bytes (description, GUIDs, salt, MAC, padding) to the plaintext:
    // guess that, and retry once with the reported size when the guess was short.
    u32 capacity = plaintext.bytes + kProtectedOverheadGuess;
    if (capacity > maximum_protected) capacity = maximum_protected;
    for (u32 attempt = 0; attempt < 2; ++attempt) {
        const u32 total = header_bytes + capacity;
        auto* bytes = static_cast<u8*>(commit_pages(total));
        if (!bytes) return failure(SecureBufferError::allocation_failed, thread_last_error());
        const SecureBufferResult result =
            secure_buffer_protect_user_bound(plaintext, entropy, Slice<u8>{bytes + header_bytes, capacity});
        if (result.ok() && result.bytes != 0) {
            *block = bytes;
            *block_bytes = total;
            return result;
        }
        SecureZeroMemory(bytes, total);
        VirtualFree(bytes, 0, MEM_RELEASE);
        if (result.ok()) return failure(SecureBufferError::protect_failed);
        if (result.error != SecureBufferError::output_too_small || result.bytes <= capacity ||
            result.bytes > maximum_protected)
            return result;
        capacity = result.bytes;
    }
    return failure(SecureBufferError::protect_failed);
}

// Every caller initializes the plaintext first and gives an entropy array. The input size comes from a file, and an
// empty plaintext is refused as a malformed blob.
SecureBufferResult secure_buffer_unprotect_user_bound(ConstSlice<u8> protected_input,
                                                      ConstSlice<u8> entropy,
                                                      SecureBuffer* plaintext) noexcept {
    if (protected_input.count == 0) return invalid_input();
    DATA_BLOB input{protected_input.count, const_cast<u8*>(protected_input.data)};
    DATA_BLOB entropy_blob{entropy.count, const_cast<u8*>(entropy.data)};
    DATA_BLOB* entropy_pointer = entropy.count == 0 ? nullptr : &entropy_blob;
    DATA_BLOB output{};
    if (!CryptUnprotectData(&input, nullptr, entropy_pointer, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN,
                            &output))
        return failure(SecureBufferError::unprotect_failed, thread_last_error());
    const SecureBufferResult result =
        output.cbData ? secure_buffer_assign(plaintext, ConstSlice<u8>{output.pbData, output.cbData})
                      : failure(SecureBufferError::unprotect_failed, ERROR_INVALID_DATA);
    SecureZeroMemory(output.pbData, output.cbData);
    LocalFree(output.pbData);
    return result;
}

} // namespace maicord
