#pragma once

// The Linux system calls that only tests make, beside the client's in maicord/sys/linux/calls.hpp.
#include "maicord/core/time.hpp"
#include "maicord/sys/linux/calls.hpp"

namespace maicord {

// Sets the modification time of the file at `path` (the access time stays), as utimensat(2) with UTIME_OMIT.
inline long sys_set_modification_time(const char* path, i64 seconds, i64 nanoseconds) noexcept {
    constexpr i64 kTimeOmit = (1 << 30) - 2;
    const TimeSpec times[2]{{0, kTimeOmit}, {seconds, nanoseconds}};
    return syscall4(kSysUtimensat, kAtCurrentDirectory, reinterpret_cast<long>(path), reinterpret_cast<long>(times), 0);
}

inline long sys_ioctl(int fd, unsigned long request, void* argument) noexcept {
    return syscall3(kSysIoctl, fd, static_cast<long>(request), reinterpret_cast<long>(argument));
}

// recvfrom(2) and sendto(2) with an address.
inline long sys_recv_from(int fd, void* buffer, usize bytes, int flags, void* address, u32* address_bytes) noexcept {
    return syscall6(kSysRecvfrom, fd, reinterpret_cast<long>(buffer), static_cast<long>(bytes), flags,
                    reinterpret_cast<long>(address), reinterpret_cast<long>(address_bytes));
}

inline long sys_send_to(int fd, const void* buffer, usize bytes, int flags, const void* address,
                        u32 address_bytes) noexcept {
    return syscall6(kSysSendto, fd, reinterpret_cast<long>(buffer), static_cast<long>(bytes), flags,
                    reinterpret_cast<long>(address), static_cast<long>(address_bytes));
}

inline long sys_gettid() noexcept { return syscall0(kSysGettid); }

// kill(2): sends `signal` to the process `pid`.
inline long sys_kill(int pid, int signal) noexcept { return syscall2(kSysKill, pid, signal); }

} // namespace maicord
