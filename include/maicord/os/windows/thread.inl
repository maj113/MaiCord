// The Windows bodies of maicord/os/thread.hpp: inline forwarders to the Win32 calls. Included by thread.hpp only.
#include "maicord/core/win32_process.hpp"
#include "maicord/sys/com.hpp"

namespace maicord {

// x64 Windows has one calling convention, so a `u32 (*)(void*)` is called exactly as an LPTHREAD_START_ROUTINE.
__forceinline Thread* thread_start(ThreadProc procedure, void* argument, u32 stack_reserve_bytes,
                                   u32* native_error) noexcept {
    HANDLE handle = CreateThread(nullptr, stack_reserve_bytes, reinterpret_cast<LPTHREAD_START_ROUTINE>(procedure),
                                 argument, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    if (handle == nullptr && native_error != nullptr) {
        *native_error = thread_last_error();
    }
    return reinterpret_cast<Thread*>(handle);
}

__forceinline bool thread_wait(Thread* thread, u32 timeout_ms) noexcept {
    return WaitForSingleObject(reinterpret_cast<HANDLE>(thread), timeout_ms) == WAIT_OBJECT_0;
}

__forceinline bool threads_wait_all(Thread* const* threads, u32 count, u32 timeout_ms) noexcept {
    return WaitForMultipleObjects(count, reinterpret_cast<const HANDLE*>(threads), TRUE, timeout_ms) == WAIT_OBJECT_0;
}

__forceinline void thread_close(Thread* thread) noexcept {
    CloseHandle(reinterpret_cast<HANDLE>(thread));
}

__forceinline Waitable thread_waitable(Thread* thread) noexcept {
    return reinterpret_cast<HANDLE>(thread);
}

__forceinline void thread_cancel_synchronous_io(Thread* thread) noexcept {
    CancelSynchronousIo(reinterpret_cast<HANDLE>(thread));
}

__forceinline bool thread_com_enter() noexcept {
    return SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
}

__forceinline void thread_com_leave() noexcept {
    CoUninitialize();
}

// Windows only: joins the UI thread to its single-threaded apartment at the process's first call (S_OK after it), for
// the shell, speech, spelling, device and toast objects there. The thread stays in it until the process exits.
inline HRESULT thread_com_enter_ui() noexcept {
    static bool joined;
    const HRESULT h = joined ? S_OK : CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    joined = SUCCEEDED(h);
    return h;
}

__forceinline void thread_boost_realtime() noexcept {
    SetThreadPriority(current_thread(), THREAD_PRIORITY_TIME_CRITICAL);
}

__forceinline void thread_process_barrier() noexcept {
    FlushProcessWriteBuffers();
}

__forceinline void thread_sleep(u32 milliseconds) noexcept {
    Sleep(milliseconds);
}

// KUSER_SHARED_DATA.ActiveProcessorCount (0x7FFE03C0, ntddk.h C_ASSERT), which ntdll's thread pool reads.
__forceinline u32 processor_count() noexcept {
    return *reinterpret_cast<const volatile u32*>(0x7FFE03C0ull);
}

} // namespace maicord
