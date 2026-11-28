#pragma once

#if !defined(_WIN32)
// Linux: the process id from the entry state, the thread's last error from the os layer; the TEB and PEB
// accessors below are Windows-only.
#include "maicord/os/linux/error.hpp"
#include "maicord/sys/linux/process.hpp"
#else

#include "maicord/core/base.hpp"
#include "maicord/core/win32_types.hpp"
#include "maicord/sys/intrin.hpp"

#if !defined(_M_X64)
#error MaiCord's TEB/PEB accessors require native Windows x64.
#endif

namespace maicord {

// Native Windows x64 ABI: GS:[0x60] is TEB.ProcessEnvironmentBlock;
// PEB+0x30 is ProcessHeap. These private offsets are isolated here and checked
// against the public APIs by tests/core/process_accessors.cpp. Revalidate for a new ABI.
__forceinline HANDLE process_heap() noexcept {
    const auto* peb = reinterpret_cast<const u8*>(__readgsqword(0x60));
    return *reinterpret_cast<HANDLE const*>(peb + 0x30);
}

// PEB.OSMajorVersion (+0x118), PEB.OSMinorVersion (+0x11C) and PEB.OSBuildNumber (+0x120, a USHORT): what
// RtlGetVersion copies into an OSVERSIONINFOW, compatibility shims included (the public PDB's PEB type; ntdll reads
// the same offsets from Windows 10 1809 to Windows 11). Checked against RtlGetVersion by tests/core/process_accessors.cpp.
struct WindowsVersion {
    u32 major, minor, build;
};
__forceinline WindowsVersion windows_version() noexcept {
    const auto* peb = reinterpret_cast<const u8*>(__readgsqword(0x60));
    return {*reinterpret_cast<const u32*>(peb + 0x118), *reinterpret_cast<const u32*>(peb + 0x11C),
            *reinterpret_cast<const u16*>(peb + 0x120)};
}

// TEB.ClientId.UniqueProcess. The Win32 API returns its low DWORD.
__forceinline u32 process_id() noexcept {
    return static_cast<u32>(__readgsqword(0x40));
}

// PEB+0x20 is ProcessParameters (winternl.h's PEB); RTL_USER_PROCESS_PARAMETERS+0x70 is CommandLine (winternl.h), a
// UNICODE_STRING: its length in bytes, then its terminated buffer at +8. GetCommandLineW returns kernelbase's copy of
// this string (the same buffer). Its length in characters goes to *characters. MAICORD_ANY_PROCESSOR: the entry, which
// runs before the processor check returns, reads it.
MAICORD_ANY_PROCESSOR __forceinline const wchar_t* process_command_line(u32* characters) noexcept {
    const auto* peb = reinterpret_cast<const u8*>(__readgsqword(0x60));
    const auto* parameters = *reinterpret_cast<const u8* const*>(peb + 0x20);
    *characters = *reinterpret_cast<const u16*>(parameters + 0x70) / 2u;
    return *reinterpret_cast<const wchar_t* const*>(parameters + 0x78);
}

// Mutable TEB.LastErrorValue: read at the failure site, never cache it.
__forceinline u32 thread_last_error() noexcept {
    return __readgsdword(0x68);
}

// The pseudo handles of the calling process and thread: the constants GetCurrentProcess and GetCurrentThread return
// (NtCurrentProcess and NtCurrentThread of the WDK's wdm.h).
__forceinline HANDLE current_process() noexcept {
    return reinterpret_cast<HANDLE>(-1ll);
}
__forceinline HANDLE current_thread() noexcept {
    return reinterpret_cast<HANDLE>(-2ll);
}

} // namespace maicord

#endif // _WIN32
