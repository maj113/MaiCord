#pragma once

#include "maicord/core/base.hpp"

#if defined(_WIN32)
#include "maicord/core/win32_kernel.hpp"
#else
#include "maicord/sys/linux/calls.hpp"
#include "maicord/sys/linux/process.hpp"
#endif

// Page-granular address space. A range is reserved first (no access, no memory charged), committed in
// page-multiple pieces (zeroed, read and write) and decommitted again (contents dropped, access removed); the
// whole reservation is released at once. On Windows each function is the VirtualAlloc or VirtualFree call it
// stands for; elsewhere mmap, mprotect and madvise. Sizes are multiples of the page size and addresses page
// aligned, as the system requires; for commits and decommits, a 4 KiB page also on an Android device whose pages are
// 16 KiB.
//
// A reservation is released by its base alone, as VirtualFree(base, 0, MEM_RELEASE) does. munmap needs the length,
// so on Linux pages_reserve and pages_allocate record each range they return (src/os/linux/pages.cpp) and the
// release looks the length up; the callers of the Windows API keep their one-argument form.

namespace maicord {

#if !defined(_WIN32)
// The Linux bodies of pages_reserve, pages_allocate and the releases: map a range (readable and writable when
// `committed`, else without access) and record it; unmap a recorded range, or `hint_bytes` bytes of an unrecorded
// one. Null and false when the system refuses.
void* pages_map(usize bytes, bool committed) noexcept;
bool pages_unmap(void* base, usize hint_bytes) noexcept;
#else
// The one copy of each page call that the Windows call sites share: it sets the constant arguments and jumps to
// VirtualAlloc or VirtualFree, so each site is a 5-byte call and the call (a system call) gains only that jump.
__declspec(noinline) inline void* pages_reserve_call(usize bytes) noexcept {
    return VirtualAlloc(nullptr, bytes, MEM_RESERVE, PAGE_READWRITE);
}
__declspec(noinline) inline void* pages_allocate_call(usize bytes) noexcept {
    return VirtualAlloc(nullptr, bytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
}
__declspec(noinline) inline void* pages_commit_call(void* address, usize bytes) noexcept {
    return VirtualAlloc(address, bytes, MEM_COMMIT, PAGE_READWRITE);
}
__declspec(noinline) inline BOOL pages_decommit_call(void* address, usize bytes) noexcept {
    return VirtualFree(address, bytes, MEM_DECOMMIT);
}
__declspec(noinline) inline BOOL pages_release_call(void* base) noexcept {
    return VirtualFree(base, 0, MEM_RELEASE);
}
#endif

__forceinline void* pages_reserve(usize bytes) noexcept {
#if defined(_WIN32)
    return pages_reserve_call(bytes);
#else
    return pages_map(bytes, false);
#endif
}

// pages_reserve, with the PAGE_NOACCESS protection some Windows call sites name for a reservation (the protection
// of a MEM_RESERVE call is not used, but it is part of the call a caller already compiles to).
__forceinline void* pages_reserve_no_access(usize bytes) noexcept {
#if defined(_WIN32)
    return VirtualAlloc(nullptr, bytes, MEM_RESERVE, PAGE_NOACCESS);
#else
    return pages_reserve(bytes);
#endif
}

__forceinline bool pages_commit(void* address, usize bytes) noexcept {
#if defined(_WIN32)
    return pages_commit_call(address, bytes) == address;
#elif defined(__ANDROID__)
    // An Android device may have 16 KiB pages under callers that commit 4 KiB pieces (the arenas' steps): the whole
    // pages around the range. The part of a page committed before keeps its contents, and the rest is still zero.
    const usize page = process_startup().page_size;
    const usize start = reinterpret_cast<usize>(address) & ~(page - 1);
    const usize end = align_up(reinterpret_cast<usize>(address) + bytes, page);
    return !syscall_failed(sys_mprotect(reinterpret_cast<void*>(start), end - start, kProtectRead | kProtectWrite));
#else
    return !syscall_failed(sys_mprotect(address, bytes, kProtectRead | kProtectWrite));
#endif
}

// pages_commit for a caller that tests or compares the result as VirtualAlloc's: `address` on success, null when
// the system refuses. Like VirtualAlloc it commits whole pages: an address inside a page commits that page and a size
// that ends inside one commits through its end.
__forceinline void* pages_commit_at(void* address, usize bytes) noexcept {
#if defined(_WIN32)
    return pages_commit_call(address, bytes);
#else
    // The whole pages around the range, as pages_commit gives on Android: mprotect directly, without rounding twice.
    const usize page = process_startup().page_size;
    const usize start = reinterpret_cast<usize>(address) & ~(page - 1);
    const usize end = align_up(reinterpret_cast<usize>(address) + bytes, page);
    return syscall_failed(sys_mprotect(reinterpret_cast<void*>(start), end - start, kProtectRead | kProtectWrite))
               ? nullptr
               : address;
#endif
}

// Returns the pages to the system; the range stays reserved and a later commit gives zero pages.
__forceinline bool pages_decommit(void* address, usize bytes) noexcept {
#if defined(_WIN32)
    return pages_decommit_call(address, bytes) != 0;
#elif defined(__ANDROID__)
    // With pages larger than the caller's pieces (see pages_commit) only the whole pages inside the range go back; the
    // parts of pages at its ends are zeroed, so a later commit still gives zeros there.
    const usize page = process_startup().page_size;
    const usize first = reinterpret_cast<usize>(address), last = first + bytes;
    const usize start = align_up(first, page), end = last & ~(page - 1);
    if (end <= start) {
        __builtin_memset(address, 0, bytes);
        return true;
    }
    __builtin_memset(address, 0, start - first);
    __builtin_memset(reinterpret_cast<void*>(end), 0, last - end);
    return !syscall_failed(sys_madvise(reinterpret_cast<void*>(start), end - start, kAdviseDontNeed)) &&
           !syscall_failed(sys_mprotect(reinterpret_cast<void*>(start), end - start, kProtectNone));
#else
    return !syscall_failed(sys_madvise(address, bytes, kAdviseDontNeed)) &&
           !syscall_failed(sys_mprotect(address, bytes, kProtectNone));
#endif
}

// Releases a whole reservation by its base (the size it was reserved with is not needed: Windows takes none, and
// Linux looks it up). False when the system refuses.
__forceinline bool pages_release(void* base) noexcept {
#if defined(_WIN32)
    return pages_release_call(base) != 0;
#else
    return pages_unmap(base, 0);
#endif
}

// The same, for a caller that knows the size it reserved (the size only matters for a range that was not mapped by
// pages_reserve or pages_allocate).
__forceinline bool pages_release(void* base, usize bytes) noexcept {
#if defined(_WIN32)
    (void)bytes;
    return pages_release_call(base) != 0;
#else
    return pages_unmap(base, bytes);
#endif
}

// Whether the system is short of physical memory: Windows' low-memory resource notification (created at first use and
// kept), MemAvailable of /proc/meminfo under 3 percent of MemTotal or a quarter of a gibibyte on Linux.
#if defined(_WIN32)
__forceinline bool system_memory_low() noexcept {
    static HANDLE notification;
    if (!notification) notification = CreateMemoryResourceNotification(LowMemoryResourceNotification);
    BOOL low = FALSE;
    return notification && QueryMemoryResourceNotification(notification, &low) && low;
}
#else
bool system_memory_low() noexcept;
#endif

// The physical memory the system has, in kibibytes: the page count of KUSER_SHARED_DATA (the page every Windows process
// maps at 0x7FFE0000) on Windows, MemTotal of /proc/meminfo on Linux. 0 when unknown.
#if defined(_WIN32)
__forceinline u64 system_memory_total_kib() noexcept {
    return u64{*reinterpret_cast<const volatile u32*>(0x7FFE02E8ull)} * 4; // NumberOfPhysicalPages, 4 KiB pages
}
#else
u64 system_memory_total_kib() noexcept;
#endif

// Zeroed pages, reserved and committed in one call; null when the system refuses.
__forceinline void* pages_allocate(usize bytes) noexcept {
#if defined(_WIN32)
    return pages_allocate_call(bytes);
#else
    return pages_map(bytes, true);
#endif
}

enum class PageAccess : u8 { none, read, read_write };

// Changes the access of committed pages (guard pages for tests and bounds probes).
__forceinline bool pages_protect(void* address, usize bytes, PageAccess access) noexcept {
#if defined(_WIN32)
    DWORD previous = 0;
    return VirtualProtect(address, bytes,
                          access == PageAccess::none   ? PAGE_NOACCESS
                          : access == PageAccess::read ? PAGE_READONLY
                                                       : PAGE_READWRITE,
                          &previous) != 0;
#else
    return !syscall_failed(sys_mprotect(address, bytes,
                                        access == PageAccess::none   ? kProtectNone
                                        : access == PageAccess::read ? kProtectRead
                                                                     : kProtectRead | kProtectWrite));
#endif
}

// The system page size: the granularity of the functions above. Windows on x64 has 4 KiB pages only (as
// system_memory_total_kib above counts them); GetSystemInfo would make two system calls to report it.
__forceinline usize pages_page_size() noexcept {
#if defined(_WIN32)
    return 4096;
#else
    return process_startup().page_size;
#endif
}

} // namespace maicord
