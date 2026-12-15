#pragma once

// Raw Linux system calls without libc. A result in [-4095, -1] is the negated errno. The numbers are the kernel's; add
// what you use, for both architectures.
//
// x86-64: rax = number, rdi, rsi, rdx, r10, r8, r9 = arguments; rcx and r11 are clobbered
// (arch/x86/entry/syscalls/syscall_64.tbl).
// AArch64 (Android): x8 = number, x0-x5 = arguments, the result in x0; svc #0 keeps every other register
// (include/uapi/asm-generic/unistd.h). It has no chmod and no epoll_wait: calls.hpp issues fchmodat and epoll_pwait.

namespace maicord {

#if defined(__x86_64__)
enum SyscallNumber : long {
    kSysRead = 0,
    kSysWrite = 1,
    kSysClose = 3,
    kSysLseek = 8,
    kSysMmap = 9,
    kSysMprotect = 10,
    kSysMunmap = 11,
    kSysRtSigaction = 13,
    kSysRtSigprocmask = 14,
    kSysIoctl = 16,
    kSysPread64 = 17,
    kSysPwrite64 = 18,
    kSysSchedYield = 24,
    kSysMadvise = 28,
    kSysNanosleep = 35,
    kSysGetpid = 39,
    kSysSendfile = 40,
    kSysSocket = 41,
    kSysConnect = 42,
    kSysSendto = 44,
    kSysRecvfrom = 45,
    kSysShutdown = 48,
    kSysBind = 49,
    kSysListen = 50,
    kSysGetsockname = 51,
    kSysSetsockopt = 54,
    kSysClone = 56,
    kSysExecve = 59,
    kSysWait4 = 61,
    kSysKill = 62,
    kSysUname = 63,
    kSysFcntl = 72,
    kSysFlock = 73,
    kSysFsync = 74,
    kSysFtruncate = 77,
    kSysChdir = 80,
    kSysChmod = 90,
    kSysFchmod = 91,
    kSysGeteuid = 107,
    kSysFstatfs = 138,
    kSysSchedSetscheduler = 144,
    kSysPrctl = 157,
    kSysGettid = 186,
    kSysFutex = 202,
    kSysSchedSetaffinity = 203,
    kSysSchedGetaffinity = 204,
    kSysGetdents64 = 217,
    kSysFadvise64 = 221,
    kSysClockGettime = 228,
    kSysExitGroup = 231,
    kSysEpollWait = 232,
    kSysEpollCtl = 233,
    kSysInotifyAddWatch = 254,
    kSysOpenat = 257,
    kSysMkdirat = 258,
    kSysUnlinkat = 263,
    kSysRenameat = 264,
    kSysLinkat = 265,
    kSysReadlinkat = 267,
    kSysFaccessat = 269,
    kSysPpoll = 271,
    kSysUtimensat = 280,
    kSysTimerfdCreate = 283,
    kSysTimerfdSettime = 286,
    kSysAccept4 = 288,
    kSysSignalfd4 = 289,
    kSysEventfd2 = 290,
    kSysEpollCreate1 = 291,
    kSysDup3 = 292,
    kSysInotifyInit1 = 294,
    kSysRenameat2 = 316,
    kSysGetrandom = 318,
    kSysMemfdCreate = 319,
    kSysMembarrier = 324,
    kSysStatx = 332,
    kSysCloseRange = 436,
};

inline long syscall0(long number) noexcept {
    long result;
    __asm__ volatile("syscall" : "=a"(result) : "0"(number) : "rcx", "r11", "memory");
    return result;
}

inline long syscall1(long number, long a) noexcept {
    long result;
    __asm__ volatile("syscall" : "=a"(result) : "0"(number), "D"(a) : "rcx", "r11", "memory");
    return result;
}

inline long syscall2(long number, long a, long b) noexcept {
    long result;
    __asm__ volatile("syscall" : "=a"(result) : "0"(number), "D"(a), "S"(b) : "rcx", "r11", "memory");
    return result;
}

inline long syscall3(long number, long a, long b, long c) noexcept {
    long result;
    __asm__ volatile("syscall" : "=a"(result) : "0"(number), "D"(a), "S"(b), "d"(c) : "rcx", "r11", "memory");
    return result;
}

inline long syscall4(long number, long a, long b, long c, long d) noexcept {
    long result;
    register long r10 __asm__("r10") = d;
    __asm__ volatile("syscall" : "=a"(result) : "0"(number), "D"(a), "S"(b), "d"(c), "r"(r10) : "rcx", "r11", "memory");
    return result;
}

inline long syscall5(long number, long a, long b, long c, long d, long e) noexcept {
    long result;
    register long r10 __asm__("r10") = d;
    register long r8 __asm__("r8") = e;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "0"(number), "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8)
                     : "rcx", "r11", "memory");
    return result;
}

inline long syscall6(long number, long a, long b, long c, long d, long e, long f) noexcept {
    long result;
    register long r10 __asm__("r10") = d;
    register long r8 __asm__("r8") = e;
    register long r9 __asm__("r9") = f;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "0"(number), "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9)
                     : "rcx", "r11", "memory");
    return result;
}

#elif defined(__aarch64__)
enum SyscallNumber : long {
    kSysEventfd2 = 19,
    kSysEpollCreate1 = 20,
    kSysEpollCtl = 21,
    kSysEpollPwait = 22,
    kSysDup3 = 24,
    kSysFcntl = 25,
    kSysInotifyInit1 = 26,
    kSysInotifyAddWatch = 27,
    kSysIoctl = 29,
    kSysFlock = 32,
    kSysMkdirat = 34,
    kSysUnlinkat = 35,
    kSysLinkat = 37,
    kSysRenameat = 38,
    kSysFstatfs = 44,
    kSysFtruncate = 46,
    kSysFaccessat = 48,
    kSysChdir = 49,
    kSysFchmod = 52,
    kSysFchmodat = 53,
    kSysOpenat = 56,
    kSysClose = 57,
    kSysGetdents64 = 61,
    kSysLseek = 62,
    kSysRead = 63,
    kSysWrite = 64,
    kSysPread64 = 67,
    kSysPwrite64 = 68,
    kSysSendfile = 71,
    kSysPpoll = 73,
    kSysSignalfd4 = 74,
    kSysReadlinkat = 78,
    kSysFsync = 82,
    kSysTimerfdCreate = 85,
    kSysTimerfdSettime = 86,
    kSysUtimensat = 88,
    kSysExitGroup = 94,
    kSysFutex = 98,
    kSysNanosleep = 101,
    kSysClockGettime = 113,
    kSysSchedSetscheduler = 119,
    kSysSchedSetaffinity = 122,
    kSysSchedGetaffinity = 123,
    kSysSchedYield = 124,
    kSysKill = 129,
    kSysRtSigaction = 134,
    kSysRtSigprocmask = 135,
    kSysUname = 160,
    kSysPrctl = 167,
    kSysGetpid = 172,
    kSysGeteuid = 175,
    kSysGettid = 178,
    kSysSocket = 198,
    kSysBind = 200,
    kSysListen = 201,
    kSysConnect = 203,
    kSysGetsockname = 204,
    kSysSendto = 206,
    kSysRecvfrom = 207,
    kSysSetsockopt = 208,
    kSysShutdown = 210,
    kSysMunmap = 215,
    kSysClone = 220,
    kSysExecve = 221,
    kSysMmap = 222,
    kSysFadvise64 = 223,
    kSysMprotect = 226,
    kSysMadvise = 233,
    kSysAccept4 = 242,
    kSysWait4 = 260,
    kSysRenameat2 = 276,
    kSysGetrandom = 278,
    kSysMemfdCreate = 279,
    kSysMembarrier = 283,
    kSysStatx = 291,
    kSysCloseRange = 436,
};

inline long syscall0(long number) noexcept {
    register long x8 __asm__("x8") = number;
    register long x0 __asm__("x0");
    __asm__ volatile("svc #0" : "=r"(x0) : "r"(x8) : "memory");
    return x0;
}

inline long syscall1(long number, long a) noexcept {
    register long x8 __asm__("x8") = number;
    register long x0 __asm__("x0") = a;
    __asm__ volatile("svc #0" : "+r"(x0) : "r"(x8) : "memory");
    return x0;
}

inline long syscall2(long number, long a, long b) noexcept {
    register long x8 __asm__("x8") = number;
    register long x0 __asm__("x0") = a;
    register long x1 __asm__("x1") = b;
    __asm__ volatile("svc #0" : "+r"(x0) : "r"(x8), "r"(x1) : "memory");
    return x0;
}

inline long syscall3(long number, long a, long b, long c) noexcept {
    register long x8 __asm__("x8") = number;
    register long x0 __asm__("x0") = a;
    register long x1 __asm__("x1") = b;
    register long x2 __asm__("x2") = c;
    __asm__ volatile("svc #0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2) : "memory");
    return x0;
}

inline long syscall4(long number, long a, long b, long c, long d) noexcept {
    register long x8 __asm__("x8") = number;
    register long x0 __asm__("x0") = a;
    register long x1 __asm__("x1") = b;
    register long x2 __asm__("x2") = c;
    register long x3 __asm__("x3") = d;
    __asm__ volatile("svc #0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3) : "memory");
    return x0;
}

inline long syscall5(long number, long a, long b, long c, long d, long e) noexcept {
    register long x8 __asm__("x8") = number;
    register long x0 __asm__("x0") = a;
    register long x1 __asm__("x1") = b;
    register long x2 __asm__("x2") = c;
    register long x3 __asm__("x3") = d;
    register long x4 __asm__("x4") = e;
    __asm__ volatile("svc #0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4) : "memory");
    return x0;
}

inline long syscall6(long number, long a, long b, long c, long d, long e, long f) noexcept {
    register long x8 __asm__("x8") = number;
    register long x0 __asm__("x0") = a;
    register long x1 __asm__("x1") = b;
    register long x2 __asm__("x2") = c;
    register long x3 __asm__("x3") = d;
    register long x4 __asm__("x4") = e;
    register long x5 __asm__("x5") = f;
    __asm__ volatile("svc #0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5) : "memory");
    return x0;
}
#endif

// True when a raw result is a negated errno.
constexpr bool syscall_failed(long result) noexcept {
    return static_cast<unsigned long>(result) > static_cast<unsigned long>(-4096);
}

} // namespace maicord
