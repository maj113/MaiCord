// The connected UDP sockets of maicord/platform/net/network.hpp on Linux, on the same ring as the streams (Android: the
// same epoll loop, src/platform/net/android).
//
// Each of the eight receive slots is a posted buffer; a datagram goes to the slot that was posted first, which is how
// overlapped reads on a Windows socket are served. The kernel is asked for one read at a time (the oldest slot's):
// several reads waiting on one socket are woken in no promised order. A datagram larger than its buffer completes as
// a failure with WSAEMSGSIZE and the bytes that fit (the voice code drops it); a zero-length datagram is a valid
// receive. Closing delivers one cancelled completion for every read that was still waiting.
#include "internal.hpp"
#include "maicord/core/win32_error.hpp"

namespace maicord {
namespace {

using namespace net_detail;

NetworkResult fail(NetworkError error, i32 native = WSAEINVAL) noexcept { return failure(error, native); }

NetworkOperation& receive_operation(NetworkDatagram* datagram, u32 slot) noexcept {
    return slot ? datagram->extra_receive_operations[slot - 1] : datagram->receive_operation;
}

// Starts the read of the slot posted first, when none is under way.
void next_receive(NetworkDatagram* datagram) noexcept {
    if (datagram->receive_running || datagram->receive_queued == 0 || datagram->socket == 0) return;
    const u32 slot = datagram->receive_queue[0];
    for (u32 index = 1; index < datagram->receive_queued; ++index)
        datagram->receive_queue[index - 1] = datagram->receive_queue[index];
    --datagram->receive_queued;
    datagram->receive_running = true;
    start(datagram->loop, &receive_operation(datagram, slot));
}

} // namespace

namespace net_detail {

i32 datagram_error(long result) noexcept {
    const int error = static_cast<int>(-result);
    return error == kErrorConnectionRefused ? WSAECONNRESET : map_errno(error);
}

void translate_datagram(NetworkOperation* operation, NetworkPollResult* result) noexcept {
    auto* datagram = static_cast<NetworkDatagram*>(operation->owner);
    NetworkCompletion& completion = result->completion;
    completion.datagram = datagram;
    const bool is_owned = datagram && operation->generation == datagram->generation;
    completion.stale = !is_owned || !datagram->open;
    // Even a cancelled/closed owner's completion retires the corresponding I/O. A zero-length receive is a valid
    // datagram, never a peer-close signal.
    if (is_owned) {
        if (operation->kind == NetworkOperationKind::datagram_send) {
            datagram->send_pending = false;
        } else if (operation == &datagram->receive_operation) {
            datagram->receive_pending = false;
        } else {
            const auto slot = static_cast<u32>(operation - datagram->extra_receive_operations);
            completion.datagram_slot = static_cast<u8>(slot + 1);
            datagram->extra_receive_pending = static_cast<u8>(datagram->extra_receive_pending & ~(1u << slot));
        }
    }
}

void receive_finished(NetworkDatagram* datagram) noexcept {
    datagram->receive_running = false;
    next_receive(datagram);
}

} // namespace net_detail

NetworkResult network_datagram_open(NetworkLoop* loop, NetworkDatagram* datagram,
                                    const NetworkAddress& peer) noexcept {
    SockAddrStorage target;
    const u32 peer_bytes = to_socket_address(peer, &target);
    if (!loop || !loop->ready || !datagram || datagram->open || !network_datagram_idle(*datagram) ||
        datagram->generation == ~u32{0} || peer_bytes == 0 || !peer.port)
        return fail(NetworkError::invalid_argument);
    const long opened = sys_socket(peer.family == 4 ? kAfInet : kAfInet6,
                                   kSockDatagram | kSockNonBlock | kSockCloseOnExec, 0);
    if (syscall_failed(opened)) return fail(NetworkError::socket_create, map_result(opened));
    const int fd = static_cast<int>(opened);
    const long connected = sys_connect(fd, &target, peer_bytes);
    if (syscall_failed(connected)) {
        const i32 error = map_result(connected);
        sys_close(fd);
        return fail(NetworkError::connect_start, error);
    }
#if defined(__ANDROID__)
    const long watched = watch_socket(loop, fd);
    if (syscall_failed(watched)) {
        const i32 error = map_result(watched);
        sys_close(fd);
        return fail(NetworkError::completion_port_associate, error);
    }
#endif
    const u32 generation = datagram->generation + 1;
    reset_value(datagram);
    datagram->socket = token(fd);
    datagram->loop = loop;
    datagram->generation = generation;
    datagram->open = true;
    return success();
}

// Callers give their socket member, a slot below kNetworkDatagramReceiveSlots and a nonempty buffer slice.
NetworkResult network_datagram_receive_slot(NetworkDatagram* datagram, u32 slot, Slice<u8> buffer) noexcept {
    if (!datagram->open) return fail(NetworkError::invalid_argument);
    // Slot 0's flag is receive_pending (a bool: 0 or 1), slot n's is bit n - 1 of extra_receive_pending.
    const u8 bit = static_cast<u8>(slot ? 1u << (slot - 1) : 1u);
    u8* const pending = slot ? &datagram->extra_receive_pending : reinterpret_cast<u8*>(&datagram->receive_pending);
    if (*pending & bit) return fail(NetworkError::invalid_argument);
    NetworkOperation& receive = receive_operation(datagram, slot);
    network_operation_initialize(&receive, datagram, NetworkOperationKind::datagram_receive, datagram->generation);
    receive.buffer = {buffer.count, reinterpret_cast<char*>(buffer.data)};
    *pending = static_cast<u8>(*pending | bit);
    datagram->receive_queue[datagram->receive_queued++] = static_cast<u8>(slot);
    next_receive(datagram);
    return success();
}

bool network_datagram_set_receive_buffer(NetworkDatagram* datagram, u32 bytes) noexcept {
    if (!datagram->open) return false;
    const int value = static_cast<int>(bytes);
    return !syscall_failed(
        sys_setsockopt(descriptor(datagram->socket), kSolSocket, kSocketReceiveBuffer, &value, sizeof(value)));
}

NetworkResult network_datagram_send(NetworkDatagram* datagram, ConstSlice<u8> buffer) noexcept {
    if (!datagram->open || datagram->send_pending) return fail(NetworkError::invalid_argument);
    NetworkOperation& send = datagram->send_operation;
    network_operation_initialize(&send, datagram, NetworkOperationKind::datagram_send, datagram->generation);
    send.buffer = {buffer.count, reinterpret_cast<char*>(const_cast<u8*>(buffer.data))};
    datagram->send_pending = true;
    start(datagram->loop, &send);
    return success();
}

void network_datagram_close(NetworkDatagram* datagram) noexcept {
    if (!datagram->open) return;
    // The read under way and the send are cancelled with the descriptor; reads that never started finish at once.
    if (datagram->receive_running || datagram->send_pending)
        cancel_socket(datagram->loop, descriptor(datagram->socket));
    for (u32 index = 0; index < datagram->receive_queued; ++index) {
        complete(datagram->loop, &receive_operation(datagram, datagram->receive_queue[index]), false, 0,
                 ERROR_OPERATION_ABORTED);
    }
    datagram->receive_queued = 0;
    sys_close(descriptor(datagram->socket));
    datagram->socket = 0;
    datagram->open = false;
}

} // namespace maicord
