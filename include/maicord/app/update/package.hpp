#pragma once

#include "maicord/app/update/artifact.hpp"

namespace maicord {

inline constexpr u32 kUpdatePackageReadBufferBytes = 32 * 1024;
inline constexpr u32 kUpdatePackageMaximumSections = 96;
inline constexpr u64 kUpdatePackageMaximumBytes = 0xfffffffeull;
#if defined(_WIN32)
// A package is a stored ZIP of exactly one member, this AMD64 executable.
inline constexpr Utf8View kUpdatePackageExecutable = utf8_literal("MaiCord.exe");
#else
// A package is the release tarball (packaging/build_tarball.py): one gzip stream of a tar whose directory
// maicord-<X.Y.Z>-linux-x86_64/ holds this x86-64 ELF executable and the flat directories fonts/ and licenses/.
// Everything else in it (the desktop entry, icons, install scripts, the marker) is left alone.
inline constexpr Utf8View kUpdatePackageExecutable = utf8_literal("MaiCord");
inline constexpr Utf8View kUpdatePackageFontDirectory = utf8_literal("fonts");
inline constexpr Utf8View kUpdatePackageLicenseDirectory = utf8_literal("licenses");
// The tar after gunzip, one member, a directory's entries and one file, and the ELF's tables.
inline constexpr u64 kUpdatePackageMaximumTarBytes = 192ull * 1024 * 1024;
inline constexpr u32 kUpdatePackageMaximumEntries = 512;
inline constexpr u32 kUpdatePackageMaximumFiles = 128;
inline constexpr u64 kUpdatePackageMaximumFileBytes = 64ull * 1024 * 1024;
inline constexpr u32 kUpdatePackageMaximumSegments = 32;
inline constexpr u32 kUpdatePackageMaximumNameBytes = 64;
#endif

enum class UpdatePackageError : u8 {
    none, invalid_input, file = 5, size, read, hash, digest,
    zip, crc, pe, create, write, flush, seal, release,
    // Linux: the gzip stream or the tar inside it is not the producer's layout; the executable is not an x86-64 ELF.
    // Android: the zstd frame or the APK in it is not the producer's (src/app/update/android/package.cpp).
    archive, elf,
};
struct UpdatePackageResult {
    UpdatePackageError error;
    DWORD native_error;
    i32 crypto_status;
    // A failed disposal of the partial output; that file stays on disk as a
    // stale stage, which is never swapped in and is deleted at the next start.
    DWORD cleanup_error;
    constexpr bool ok() const noexcept { return error == UpdatePackageError::none; }
};
// The verified executable on disk. file has read and DELETE access only, and
// its sharing denies writers and deletion while it is held.
struct UpdatePackage {
    HANDLE file;
    u64 version;
    u64 bytes;
    u8 sha256[32];
};

// Unpacks the artifact update_artifact_verify verified, while the caller holds
// the acceptance lock of its commit and the artifact's handle, which denies
// writers. Checks the ZIP metadata before creating any output,
// then creates destination with CREATE_NEW and streams the single MaiCord.exe
// member into it in one pass of fixed 32 KiB chunks, taking its SHA-256 and
// CRC; no heap, archive runtime or code execution. Flushes the file, reduces
// the handle to read+DELETE and re-hashes and checks the offline AMD64 image of
// that file before returning it. Any failure deletes the partial output through
// its handle and leaves output unchanged. Output must own no handle.
UpdatePackageResult update_package_extract(const UpdateArtifact& source, ConstSlice<wchar_t> destination,
    UpdatePackage* output) noexcept;

// discard deletes the file through its handle, never through a pathname.
// A failed disposition or close keeps the handle for a retry.
UpdatePackageResult update_package_release(UpdatePackage* package, bool discard) noexcept;

// Android's update_package_extract (src/app/update/android/package.cpp) takes the same inputs: the package, read whole
// while its SHA-256 is taken, is one zstd frame that declares its content size, and holds a signed APK (a zip whose
// central directory follows an APK signing block). It is written to `destination` (a new file), flushed, read back and
// hashed again, and `output` holds that read-only descriptor for the package installer. The other checks of the APK
// (its signature, its package name, its version above the installed one) are the installer's.
#if !defined(_WIN32) && !defined(__ANDROID__)
// On Linux update_package_extract takes the same inputs, with these differences. Every check runs before it creates
// anything. `destination` names a directory that must not exist yet: the call creates it and fills it with the
// program and the files of fonts/ and licenses/ (so a swap can move each into the install). The package is read whole
// into memory while its SHA-256 is taken, then gunzipped (gzip_inflate checks the CRC-32 and the length) and walked as a
// tar, so what is verified is exactly what is unpacked. The program is the only file written, flushed, read back and
// hashed again; `output` holds that read-only descriptor. Any failure removes the whole destination. A package fails when
// it is not one gzip member of a tar in the version's directory; when a member is neither a file nor a directory, is
// outside that directory or has a name with an empty, "." or ".." part; when fonts/ or licenses/ holds a nested or oddly
// named file; when a file repeats; or when the program is missing, not executable, or not an x86-64 ELF executable
// image. Every other member (the desktop entry, icons, scripts, the marker) is checked as a name and left alone.
// update_package_release removes the program's name; the stage directory itself goes with remove_stage (service.cpp).
//
// Sharing is advisory on Linux, so before the stage is moved into the install the swap asks whether `stage` still
// holds the file that was verified: the same file as the held descriptor, one link, and the SHA-256 it was given.
bool update_package_intact(const UpdatePackage& package, ConstSlice<wchar_t> stage) noexcept;
#endif

}
