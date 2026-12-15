// maicord/platform/net/network.hpp on Android: the Windows completion-port model on epoll (README.md beside this file:
// the backend and its rules). Each socket has at most one waiting operation per kind (one connect, receive and send; a
// datagram's oldest read), so the waiting list stays short.
#include "../linux/internal.hpp"
#include "maicord/core/time.hpp"
#include "maicord/core/win32_error.hpp"
#include "maicord/core/win32_kernel.hpp"

namespace maicord {
namespace {

using namespace net_detail;

constexpr u32 kInfinite = 0xFFFFFFFFu;
constexpr i64 kNanosecondsPerMillisecond = 1'000'000;
constexpr int kErrorIsConnected = 106; // EISCONN
constexpr int kErrorAlready = 114;     // EALREADY
// The epoll data of the wake eventfd; a socket's is its descriptor.
constexpr u64 kWakeData = ~u64{0};
constexpr u32 kSocketEvents = kEpollIn | kEpollOut | kEpollReadHangUp | kEpollEdgeTriggered;
// Most events one epoll wait takes.
constexpr u32 kEventBatch = 32;

bool is_datagram(NetworkOperationKind kind) noexcept {
    return kind == NetworkOperationKind::datagram_receive || kind == NetworkOperationKind::datagram_send;
}

int descriptor_of(const NetworkOperation* operation) noexcept {
    if (is_datagram(operation->kind))
        return descriptor(static_cast<const NetworkDatagram*>(operation->owner)->socket);
    return descriptor(static_cast<const NetworkConnection*>(operation->owner)->socket);
}

u32 wake_events(NetworkOperationKind kind) noexcept {
    const bool reads = kind == NetworkOperationKind::receive || kind == NetworkOperationKind::datagram_receive;
    return (reads ? kEpollIn | kEpollReadHangUp : kEpollOut) | kEpollError | kEpollHangUp;
}

// Takes the waiting operations of `fd` that `events` concern (all of them when `events` is zero) out of the waiting
// list, in the list's order.
NetworkOperation* take_waiting(NetworkLoop* loop, int fd, u32 events) noexcept {
    NetworkOperation* taken = nullptr;
    NetworkOperation** tail = &taken;
    for (NetworkOperation** link = &loop->waiting; *link;) {
        NetworkOperation* operation = *link;
        if (descriptor_of(operation) == fd && (!events || (events & wake_events(operation->kind)))) {
            *link = operation->next;
            *tail = operation;
            tail = &operation->next;
        } else {
            link = &operation->next;
        }
    }
    *tail = nullptr;
    return taken;
}

void run_connect(NetworkLoop* loop, NetworkOperation* operation) noexcept {
    auto* connection = static_cast<NetworkConnection*>(operation->owner);
    const u32 bytes = reinterpret_cast<const u16*>(connection->connect_address)[0] == kAfInet ? sizeof(SockAddrIn)
                                                                                                 : sizeof(SockAddrIn6);
    long result;
    do {
        result = sys_connect(descriptor(connection->socket), connection->connect_address, bytes);
    } while (result == -kErrorInterrupted);
    if (result == -kErrorInProgress || result == -kErrorAlready) {
        operation->next = loop->waiting;
        loop->waiting = operation;
    } else if (result == 0 || result == -kErrorIsConnected) {
        complete(loop, operation, true, 0, 0);
    } else {
        complete(loop, operation, false, 0, map_errno(static_cast<int>(-result)));
    }
}

// A socket operation's system call, made until it finishes or would block. A send that moves part of its buffer asks
// for the rest; it completes with everything or an error.
void run(NetworkLoop* loop, NetworkOperation* operation) noexcept {
    const NetworkOperationKind kind = operation->kind;
    if (kind == NetworkOperationKind::connect) {
        run_connect(loop, operation);
        return;
    }
    const int fd = descriptor_of(operation);
    for (;;) {
        char* const at = operation->buffer.buf + operation->transferred;
        const u32 left = operation->buffer.len - operation->transferred;
        long result;
        if (kind == NetworkOperationKind::receive) {
            result = sys_recv(fd, at, left, 0);
        } else if (kind == NetworkOperationKind::datagram_receive) {
            result = sys_recv(fd, at, left, kMessageTruncate);
        } else {
            result = sys_send(fd, at, left, kMessageNoSignal);
        }
        if (result == -kErrorInterrupted) continue;
        if (result == -kErrorAgain) {
            operation->next = loop->waiting;
            loop->waiting = operation;
            return;
        }
        if (result < 0) {
            complete(loop, operation, false, operation->transferred,
                     is_datagram(kind) ? datagram_error(result) : map_errno(static_cast<int>(-result)));
            break;
        }
        const u32 bytes = static_cast<u32>(result);
        if (kind == NetworkOperationKind::datagram_receive && bytes > operation->buffer.len) {
            // A datagram larger than its buffer: the bytes that fit, as the error that Windows reports.
            complete(loop, operation, false, operation->buffer.len, WSAEMSGSIZE);
            break;
        }
        if (kind == NetworkOperationKind::send && bytes > 0 && bytes < left) {
            operation->transferred += bytes;
            continue;
        }
        // Zero from a receive is the peer closing; poll turns it into peer_closed.
        complete(loop, operation, true, operation->transferred + bytes, 0);
        break;
    }
    if (kind == NetworkOperationKind::datagram_receive)
        receive_finished(static_cast<NetworkDatagram*>(operation->owner));
}

// A file operation, whole: it completes with everything, the bytes up to the end of the file or the error.
void run_file(NetworkLoop* loop, NetworkOperation* operation) noexcept {
    const auto* file = static_cast<const NetworkFile*>(operation->owner);
    const int fd = static_cast<int>(reinterpret_cast<u64>(file->job_handle)) - 1;
    while (operation->transferred < operation->buffer.len) {
        char* const at = operation->buffer.buf + operation->transferred;
        const u32 left = operation->buffer.len - operation->transferred;
        const u64 offset = file->offset + operation->transferred;
        const long result = operation->kind == NetworkOperationKind::file_read ? sys_pread(fd, at, left, offset)
                                                                                : sys_pwrite(fd, at, left, offset);
        if (result == -kErrorInterrupted) continue;
        if (result < 0) {
            complete(loop, operation, false, operation->transferred, map_errno(static_cast<int>(-result)));
            return;
        }
        if (result == 0) break;
        operation->transferred += static_cast<u32>(result);
    }
    complete(loop, operation, true, operation->transferred, 0);
}

void dispatch(NetworkLoop* loop, int fd, u32 events) noexcept {
    NetworkOperation* operation = take_waiting(loop, fd, events);
    while (operation) {
        NetworkOperation* next = operation->next;
        run(loop, operation);
        operation = next;
    }
}

} // namespace

namespace net_detail {

long watch_socket(NetworkLoop* loop, int fd) noexcept {
    EpollEvent event{kSocketEvents, static_cast<u64>(fd)};
    return sys_epoll_ctl(loop->epoll, kEpollAdd, fd, &event);
}

void start(NetworkLoop* loop, NetworkOperation* operation) noexcept {
    if (operation->kind == NetworkOperationKind::file_read || operation->kind == NetworkOperationKind::file_write) {
        run_file(loop, operation);
    } else {
        run(loop, operation);
    }
}

void cancel_socket(NetworkLoop* loop, int fd) noexcept {
    NetworkOperation* operation = take_waiting(loop, fd, 0);
    while (operation) {
        NetworkOperation* next = operation->next;
        complete(loop, operation, false, operation->transferred, ERROR_OPERATION_ABORTED);
        operation = next;
    }
}

// A file operation finished when it started: there is nothing to cancel.
void cancel_operation(NetworkLoop*, NetworkOperation*) noexcept {
}

} // namespace net_detail

#include "../linux/network_completion_shared.inc"

NetworkResult network_loop_initialize(NetworkLoop* loop) noexcept {
    reset_value<NetworkLoop>(loop);
    const long epoll = sys_epoll_create(kEpollCloseOnExec);
    if (syscall_failed(epoll)) return failure(NetworkError::completion_port_create, map_result(epoll));
    // Level-triggered: each wake reads the counter back to zero.
    const long wake = sys_eventfd(0, kEventfdCloseOnExec | kEventfdNonBlock);
    EpollEvent event{kEpollIn, kWakeData};
    const long added = syscall_failed(wake) ? wake : sys_epoll_ctl(static_cast<int>(epoll), kEpollAdd,
                                                                    static_cast<int>(wake), &event);
    if (syscall_failed(added)) {
        if (!syscall_failed(wake)) sys_close(static_cast<int>(wake));
        sys_close(static_cast<int>(epoll));
        return failure(NetworkError::completion_port_create, map_result(added));
    }
    loop->epoll = static_cast<int>(epoll);
    loop->wake = static_cast<int>(wake);
    loop->ready = true;
    return success();
}

void network_loop_release(NetworkLoop* loop) noexcept {
    if (loop->ready) {
        resolver_forget_loop(loop);
        sys_close(loop->epoll);
        sys_close(loop->wake);
    }
    reset_value<NetworkLoop>(loop);
}

NetworkResult network_connection_connect(NetworkLoop* loop, NetworkConnection* connection,
                                         const NetworkAddress& address) noexcept {
#include "../linux/network_connect_shared.inc"
    const long watched = watch_socket(loop, fd);
    if (syscall_failed(watched)) {
        const i32 native_error = map_result(watched);
        network_connection_close(connection);
        return failure(NetworkError::completion_port_associate, native_error);
    }
    // The connect starts at once, as a Windows one does: a peer may accept it before the loop is polled. Each later
    // step of it reads the address again.
    copy_bytes(connection->connect_address, &target, address_bytes);
    network_operation_initialize(&connection->connect_operation, connection, NetworkOperationKind::connect,
                                 connection->generation);
    connection->state = NetworkConnectionState::connecting;
    connection->connect_pending = true;
    run_connect(loop, &connection->connect_operation);
    return success();
}

#include "../linux/network_calls_shared.inc"

NetworkPollResult network_loop_poll(NetworkLoop* loop, u32 timeout_milliseconds) noexcept {
    NetworkPollResult result{};
    result.state = NetworkPollState::error;
    if (!loop->ready) {
        result.completion.native_error = ERROR_INVALID_PARAMETER;
        return result;
    }
    const bool finite = timeout_milliseconds != kInfinite;
    // Only a poll that waits reads the clock: one time for the deadline, then one time for each more wait.
    i64 remaining = timeout_milliseconds * kNanosecondsPerMillisecond;
    i64 deadline = -1;
    for (;;) {
        if (!loop->ready_head) drain_posted(loop);
        if (NetworkOperation* operation = ready_pop(loop)) return translate(operation);
        int wait_milliseconds = -1;
        if (finite) {
            // Even a poll that must not wait makes the calls of the descriptors that are ready.
            if (remaining > 0) {
                const i64 now = clock_now();
                if (deadline < 0) {
                    deadline = now + remaining;
                } else {
                    remaining = maximum<i64>(deadline - now, 0);
                }
            }
            wait_milliseconds =
                static_cast<int>((remaining + kNanosecondsPerMillisecond - 1) / kNanosecondsPerMillisecond);
        }
        EpollEvent events[kEventBatch];
        const long count = sys_epoll_wait(loop->epoll, events, kEventBatch, wait_milliseconds);
        if (count == -kErrorInterrupted) continue;
        if (syscall_failed(count)) {
            result.completion.native_error = map_result(count);
            return result;
        }
        for (long index = 0; index < count; ++index) {
            if (events[index].data == kWakeData) {
                u64 counter;
                sys_read(loop->wake, &counter, sizeof(counter));
            } else {
                dispatch(loop, static_cast<int>(events[index].data), events[index].events);
            }
        }
        // epoll says when the wait ran out. A wake with no work and time left waits again.
        if (count == 0 && !loop->ready_head && !loop->posted) {
            result.state = NetworkPollState::timeout;
            return result;
        }
    }
}

} // namespace maicord
