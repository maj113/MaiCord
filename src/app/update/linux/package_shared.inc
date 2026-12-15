// The file, hash and page helpers of an update package, the same for the release tarball (package.cpp) and for the APK
// frame (src/app/update/android/package.cpp): included inside the anonymous namespace of both. They use
// kUpdatePackageReadBufferBytes and UpdatePackageResult of maicord/app/update/package.hpp.

bool file_owner(HANDLE file) noexcept { return file && file != INVALID_HANDLE_VALUE; }
constexpr u32 kIoChunkBytes = 1u << 20;

struct Failure {
    UpdatePackageResult result;
    bool fail(UpdatePackageError error, DWORD native = 0, i32 crypto = 0) noexcept {
        result.error = error; result.native_error = native; result.crypto_status = crypto;
        return false;
    }
};

// Zeroed pages, released when the owner leaves its scope.
struct Pages {
    u8* data = nullptr;
    usize bytes = 0;
    bool allocate(u64 count) noexcept {
        bytes = static_cast<usize>(count);
        data = static_cast<u8*>(pages_allocate(bytes));
        return data != nullptr;
    }
    void release() noexcept { if (data) pages_release(data, bytes); data = nullptr; }
    ~Pages() noexcept { release(); }
};

bool regular_file(HANDLE file, u64 bytes, Failure* out) noexcept {
    FileStat info{};
    if (!file_owner(file) || !file_stat(file, &info) || info.kind == FileKind::other)
        return out->fail(UpdatePackageError::file, thread_last_error());
    if (info.kind != FileKind::regular || info.links != 1 || info.bytes != bytes) return out->fail(UpdatePackageError::size);
    return true;
}

// The SHA-256 of the `bytes` of `file`, read in bounded chunks: into `into` when it is given (the package, kept for
// its decoder), else through a small buffer.
bool read_hashed(HANDLE file, u64 bytes, u8* into, u8* digest, Failure* out) noexcept {
    HashStream hash = nullptr;
    i32 native = hash_stream_begin(&hash, HashAlgorithm::sha256);
    if (native < 0) return out->fail(UpdatePackageError::hash, 0, native);
    u8 buffer[kUpdatePackageReadBufferBytes];
    bool ok = true;
    for (u64 done = 0; ok && done < bytes; ) {
        u8* at = into ? into + done : buffer;
        const u32 chunk = static_cast<u32>(minimum<u64>(bytes - done, into ? kIoChunkBytes : sizeof(buffer)));
        u32 got = 0;
        if (!file_read_at(file, done, at, chunk, &got)) ok = out->fail(UpdatePackageError::read, thread_last_error());
        else if (got != chunk) ok = out->fail(UpdatePackageError::size);
        else if ((native = hash_stream_update(hash, at, chunk)) < 0) ok = out->fail(UpdatePackageError::hash, 0, native);
        done += chunk;
    }
    if (ok && (native = hash_stream_finish(hash, digest, 32)) < 0) ok = out->fail(UpdatePackageError::hash, 0, native);
    if (hash_stream_destroy(hash) < 0 && ok) ok = out->fail(UpdatePackageError::hash);
    return ok;
}
