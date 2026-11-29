#include "maicord/core/win32_process.hpp"
#include "maicord/app/account/account_profile.hpp"
#include "maicord/app/net/file_persistence.hpp"
#include "maicord/core/byte_order.hpp"

#include "maicord/core/memory.hpp"
#include "maicord/core/scratch_pages.hpp"

namespace maicord {
namespace {

inline constexpr u8 kProfileMagic[8] = {'M', 'A', 'I', 'C', 'U', 'S', 'E', 'R'};
inline constexpr u32 kProfileHeaderBytes = 48;

AccountFileResult failure(AccountFileError error, u32 native_error = 0, u32 bytes = 0) noexcept {
    return AccountFileResult{bytes, native_error, error};
}

bool valid_credential(const SecureBuffer& credential) noexcept {
    if (!credential.data || !credential.locked || credential.bytes == 0 ||
        credential.bytes > kAccountProfileMaximumCredentialBytes) {
        return false;
    }
    for (u32 index = 0; index < credential.bytes; ++index) {
        if (credential.data[index] < 0x21 || credential.data[index] > 0x7E) {
            return false;
        }
    }
    return true;
}

// The caller's array is zeroed: only the magic, version and profile id are stored.
void make_entropy(u64 profile_id, u8 (&entropy)[kAccountFileEntropyBytes]) noexcept {
    copy_bytes(entropy, kProfileMagic, sizeof(kProfileMagic));
    byte_store_le32(entropy + 8, kAccountProfileVersion);
    byte_store_le64(entropy + 24, profile_id);
}

// Bytes 24..32 and 40..48 are zero; the profile id is at 32. The context receives the metadata.
AccountFileError check_header(ConstSlice<u8> file, void* context, u8 (&entropy)[kAccountFileEntropyBytes]) noexcept {
    if (byte_load_le32(file.data + 8) != kAccountProfileVersion)
        return AccountFileError::version;
    const u64 profile_id = byte_load_le64(file.data + 32);
    if (!bytes_equal(file.data, kProfileMagic, sizeof(kProfileMagic)) || byte_load_le64(file.data + 24) != 0 ||
        byte_load_le64(file.data + 40) != 0 || profile_id == 0)
        return AccountFileError::format;
    static_cast<AccountProfileMetadata*>(context)->profile_id = profile_id;
    make_entropy(profile_id, entropy);
    return AccountFileError::none;
}

} // namespace

AccountFileResult account_file_save(const wchar_t* path, ConstSlice<u8> header, const SecureBuffer& plaintext,
                                    const u8 (&entropy)[kAccountFileEntropyBytes], u32 maximum_bytes) noexcept {
    const u32 characters = wide_length(path, kAccountProfileMaximumPathCharacters);
    if (characters == 0 || characters + 4 >= kAccountProfileMaximumPathCharacters)
        return failure(AccountFileError::invalid_input, ERROR_INVALID_PARAMETER);
    u8* file_bytes = nullptr;
    u32 allocation_bytes = 0;
    const SecureBufferResult sealed = secure_buffer_protect_user_bound_block(
        plaintext, ConstSlice<u8>{entropy, kAccountFileEntropyBytes}, header.count, maximum_bytes, &file_bytes,
        &allocation_bytes);
    if (!sealed.ok()) {
        return sealed.error == SecureBufferError::allocation_failed
                   ? failure(AccountFileError::memory, sealed.native_error)
                   : failure(AccountFileError::protect, sealed.native_error, sealed.bytes);
    }
    const u32 file_size = header.count + sealed.bytes;
    copy_bytes(file_bytes, header.data, header.count);
    byte_store_le32(file_bytes + 16, file_size);
    byte_store_le32(file_bytes + 20, sealed.bytes);
    const FilePersistenceWriteResult stored =
        file_persistence_write_atomic(path, characters, ConstSlice<u8>{file_bytes, file_size});
    file_persistence_secure_release(file_bytes, allocation_bytes);
    if (!stored.ok()) {
        const AccountFileError error = stored.error == FilePersistenceWriteError::open    ? AccountFileError::open
                                       : stored.error == FilePersistenceWriteError::write ? AccountFileError::write
                                       : stored.error == FilePersistenceWriteError::flush ? AccountFileError::flush
                                                                                          : AccountFileError::commit;
        return failure(error, stored.native_error);
    }
    return failure(AccountFileError::none, 0, file_size);
}

AccountFileResult account_file_load(const wchar_t* path, u32 header_bytes, u32 maximum_bytes, u32 capacity,
                                    AccountFileCheck check, void* context, SecureBuffer* plaintext) noexcept {
    const u32 characters = wide_length(path, kAccountProfileMaximumPathCharacters);
    if (characters == 0 || characters >= kAccountProfileMaximumPathCharacters)
        return failure(AccountFileError::invalid_input, ERROR_INVALID_PARAMETER);
    auto* file_bytes = static_cast<u8*>(commit_pages(maximum_bytes));
    if (!file_bytes)
        return failure(AccountFileError::memory, thread_last_error());
    const FileReadResult read = file_persistence_read_file(path, {file_bytes, maximum_bytes}, header_bytes);
    if (!read.ok()) {
        file_persistence_secure_release(file_bytes, maximum_bytes);
        return failure(read.error == FileReadError::size   ? AccountFileError::size
                       : read.error == FileReadError::read ? AccountFileError::read
                                                           : AccountFileError::open,
                       read.native_error);
    }
    u8 entropy[kAccountFileEntropyBytes]{};
    AccountFileError error = check(ConstSlice<u8>{file_bytes, read.bytes}, context, entropy);
    const u32 sealed_bytes = byte_load_le32(file_bytes + 20);
    if (error == AccountFileError::none &&
        (byte_load_le32(file_bytes + 12) != header_bytes || byte_load_le32(file_bytes + 16) != read.bytes ||
         sealed_bytes == 0 || sealed_bytes != read.bytes - header_bytes))
        error = AccountFileError::format;
    AccountFileResult result = failure(error, 0, error == AccountFileError::none ? read.bytes : 0);
    if (error == AccountFileError::none) {
        const SecureBufferResult initialized = secure_buffer_initialize(plaintext, capacity);
        const SecureBufferResult opened =
            initialized.ok() ? secure_buffer_unprotect_user_bound(ConstSlice<u8>{file_bytes + header_bytes, sealed_bytes},
                                                                  ConstSlice<u8>{entropy, sizeof(entropy)}, plaintext)
                             : initialized;
        if (!opened.ok()) {
            secure_buffer_release(plaintext);
            result = failure(initialized.ok() ? AccountFileError::unprotect : AccountFileError::memory,
                             opened.native_error);
        }
    }
    file_persistence_secure_release(file_bytes, read.bytes);
    return result;
}

AccountFileResult account_profile_save(const wchar_t* path, const AccountProfileMetadata& metadata,
                                       const SecureBuffer& credential) noexcept {
    if (metadata.profile_id == 0 || !valid_credential(credential))
        return failure(AccountFileError::invalid_input, ERROR_INVALID_PARAMETER);
    u8 entropy[kAccountFileEntropyBytes]{};
    make_entropy(metadata.profile_id, entropy);
    u8 header[kProfileHeaderBytes]{};
    copy_bytes(header, kProfileMagic, sizeof(kProfileMagic));
    byte_store_le32(header + 8, kAccountProfileVersion);
    byte_store_le32(header + 12, kProfileHeaderBytes);
    byte_store_le64(header + 32, metadata.profile_id);
    return account_file_save(path, ConstSlice<u8>{header, kProfileHeaderBytes}, credential, entropy,
                             kAccountProfileMaximumFileBytes);
}

AccountFileResult account_profile_load(const wchar_t* path, AccountProfile* profile) noexcept {
    AccountProfileMetadata metadata{};
    SecureBuffer credential{};
    AccountFileResult loaded = account_file_load(path, kProfileHeaderBytes, kAccountProfileMaximumFileBytes,
                                                 kAccountProfileMaximumCredentialBytes, check_header, &metadata,
                                                 &credential);
    if (!loaded.ok())
        return loaded;
    if (!valid_credential(credential)) {
        secure_buffer_release(&credential);
        return failure(AccountFileError::unprotect);
    }
    *profile = AccountProfile{credential, metadata};
    return loaded;
}

void account_profile_release(AccountProfile* profile) noexcept {
    secure_buffer_release(&profile->credential);
    reset_value<AccountProfile>(profile);
}

} // namespace maicord
