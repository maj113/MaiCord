#include "maicord/platform/net/network.hpp"
#include "maicord/app/net/https_file_upload.hpp"
#include "maicord/core/win32_kernel.hpp"
#include "maicord/sys/process_info.hpp"

namespace maicord {
namespace {
u32 page_faults() noexcept {
    PROCESS_MEMORY_COUNTERS counters{};
    counters.cb = sizeof(counters);
    return GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)) ? counters.PageFaultCount : 0;
}
// The pages of an allocation (one committed region) and how many of them are in the working set.
struct Residency {
    u32 pages, resident;
};
Residency residency(void* base) noexcept {
    MEMORY_BASIC_INFORMATION region{};
    if (VirtualQuery(base, &region, sizeof(region)) != sizeof(region)) return {};
    Residency result{static_cast<u32>(region.RegionSize / 4096), 0};
    for (u32 page = 0; page < result.pages; ++page) {
        PSAPI_WORKING_SET_EX_INFORMATION info{};
        info.VirtualAddress = static_cast<u8*>(base) + page * 4096ull;
        result.resident += QueryWorkingSetEx(GetCurrentProcess(), &info, sizeof(info)) && info.VirtualAttributes.Valid;
    }
    return result;
}
}
void test_network_file(void (*check)(bool, const char*) noexcept) noexcept {
    wchar_t directory[MAX_PATH]{}, path[MAX_PATH]{};
    if (!GetTempPathW(MAX_PATH, directory) || !GetTempFileNameW(directory, L"mcu", 0, path)) {
        check(false, "async file fixture creates private temporary path"); return;
    }
    HANDLE seed = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, nullptr);
    u8 expected[257]{};
    for (u32 i = 0; i < sizeof(expected); ++i) expected[i] = static_cast<u8>(i);
    DWORD written = 0;
    const bool seeded = seed != INVALID_HANDLE_VALUE && WriteFile(seed, expected, sizeof(expected), &written, nullptr) && written == sizeof(expected);
    if (seed != INVALID_HANDLE_VALUE) CloseHandle(seed);
    NetworkLoop loop{};
    NetworkFile file{};
    if (!seeded || !network_loop_initialize(&loop).ok() || !network_file_open(&loop, &file, path).ok()) {
        check(false, "async file fixture opens file on completion loop");
        network_file_close(&file); network_loop_release(&loop); DeleteFileW(path); return;
    }
    check(file.bytes == sizeof(expected), "file reader retains exact disk byte count");
    const FileIdentity selected_identity = file.identity;
    HANDLE conflicting = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    check(conflicting == INVALID_HANDLE_VALUE, "retained upload source rejects concurrent writers");
    if (conflicting != INVALID_HANDLE_VALUE) CloseHandle(conflicting);
    network_file_close(&file); network_loop_release(&loop);

    u32 units = 0;
    while (path[units]) ++units;
    HttpsFileUpload upload{};
    check(https_file_upload_start(&upload, utf8_literal("https://uploads.example.invalid/x"), {path, units}, 258, 5000) == HttpsFileUploadError::none,
        "upload worker starts with owned URL/path copies");
    if (upload.runtime) {
        const DWORD done = WaitForSingleObject(upload.notification, 5000);
        const auto result = https_file_upload_status(&upload);
        check(done == WAIT_OBJECT_0 && result.phase == HttpsFileUploadPhase::complete &&
            result.error == HttpsFileUploadError::file_size && !result.committed_bytes,
            "source size change fails before any connection or upload bytes");
        // A finished upload wipes the bytes it wrote, not the whole runtime: most of it was never touched. Windows
        // may map zero pages in 64 KiB clusters around a first touch, hence the bounds of a quarter and 16 faults.
        const Residency pages = residency(upload.runtime);
        check(pages.pages && pages.resident < pages.pages / 4, "a finished upload keeps its unwritten pages out of memory");
        const u32 faults = page_faults();
        check(https_file_upload_release(&upload, 5000) && !upload.runtime && !upload.worker.thread,
            "completed upload owner joins and clears every handle");
        check(page_faults() - faults < 16, "a released upload does not fault in its unwritten pages to wipe them");
    }
    const HANDLE changed = CreateFileW(path, FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    const u64 changed_time = selected_identity.last_write + 10000000;
    const FILETIME modified{static_cast<DWORD>(changed_time), static_cast<DWORD>(changed_time >> 32)};
    const bool marked_changed = changed != INVALID_HANDLE_VALUE && SetFileTime(changed, nullptr, nullptr, &modified);
    if (changed != INVALID_HANDLE_VALUE) CloseHandle(changed);
    check(marked_changed && https_file_upload_start(&upload, utf8_literal("https://uploads.example.invalid/x"),
        {path, units}, sizeof(expected), 5000, &selected_identity) == HttpsFileUploadError::none,
        "source identity fixture modifies timestamp without changing file length");
    if (upload.runtime) {
        WaitForSingleObject(upload.notification, 5000);
        const auto result = https_file_upload_status(&upload);
        check(result.phase == HttpsFileUploadPhase::complete && result.error == HttpsFileUploadError::source_changed && !result.committed_bytes,
            "selected file changed at the same size is rejected before DNS or upload bytes");
        check(https_file_upload_release(&upload, 5000), "changed-source upload worker releases cleanly");
    }
    DeleteFileW(path);
    check(https_file_upload_start(&upload, utf8_literal("https://uploads.example.invalid/x"), {path, units}, 257, 5000) == HttpsFileUploadError::none,
        "upload worker accepts owned request for missing-source error handling");
    if (upload.runtime) {
        WaitForSingleObject(upload.notification, 5000);
        const auto result = https_file_upload_status(&upload);
        check(result.phase == HttpsFileUploadPhase::complete && result.error == HttpsFileUploadError::file_open && !result.committed_bytes,
            "missing file fails locally before DNS/TLS and reports no progress");
        check(https_file_upload_release(&upload, 5000), "failed upload worker releases cleanly");
    }
}
}
