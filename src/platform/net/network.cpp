#include "maicord/core/win32_process.hpp"
#include "maicord/core/memory.hpp"
#include "native.hpp"

#include "maicord/sys/winsock.hpp"

#if defined(MAICORD_TEST_HOOKS)
#include "maicord/platform/net/test_server.hpp"
#endif

namespace maicord {
namespace {

volatile LONG g_winsock_pinned = 0;

NetworkResult success() noexcept {
    return NetworkResult{0, NetworkError::none};
}

NetworkResult failure(NetworkError error, i32 native_error) noexcept {
    return NetworkResult{native_error, error};
}

bool post_resolve_complete(NetworkResolver* resolver, DWORD native_error) noexcept {
    resolver->native_error = static_cast<i32>(native_error);
    // Publication transfers ownership to the consumer, which may immediately
    // release the resolver. Do not access it after posting the packet.
    return PostQueuedCompletionStatus(resolver->completion_port, 0,
                                      reinterpret_cast<ULONG_PTR>(resolver),
                                      native(&resolver->operation.overlapped)) != FALSE;
}

void CALLBACK resolve_complete(DWORD native_error, DWORD, OVERLAPPED* overlapped) noexcept {
    auto* operation = reinterpret_cast<NetworkOperation*>(overlapped);
    post_resolve_complete(static_cast<NetworkResolver*>(operation->owner), native_error);
}

// Moves the answers of a finished lookup out of the system's list into the resolver, and frees the list. Entries
// that are not IPv4 or IPv6 socket addresses are skipped, as the connect loops always did.
void publish_addresses(NetworkResolver* resolver) noexcept {
    resolver->address_count = 0;
    for (ADDRINFOEXW* entry = resolver->results;
         entry && resolver->address_count < kNetworkResolverMaximumAddresses; entry = entry->ai_next) {
        if (network_address_from_socket(entry->ai_addr, entry->ai_addrlen,
                                        &resolver->addresses[resolver->address_count])) {
            ++resolver->address_count;
        }
    }
    network_interleave_families(resolver->addresses, resolver->address_count);
    if (resolver->results) {
        FreeAddrInfoExW(resolver->results);
        resolver->results = nullptr;
    }
}

} // namespace

bool network_socket_skip_port(SOCKET socket) noexcept {
    SOCKET base = INVALID_SOCKET;
    DWORD returned = 0;
    return WSAIoctl(socket, SIO_BASE_HANDLE, nullptr, 0, &base, sizeof(base), &returned, nullptr, nullptr) == 0 &&
           base == socket &&
           SetFileCompletionNotificationModes(reinterpret_cast<HANDLE>(socket), FILE_SKIP_COMPLETION_PORT_ON_SUCCESS |
                                                                                    FILE_SKIP_SET_EVENT_ON_HANDLE);
}

NetworkResult network_socket_start(SOCKET socket, NetworkLoop* loop, NetworkOperation* operation, u8* pending,
                                   u8 pending_bit, bool after_port) noexcept {
    const bool receive = operation->kind == NetworkOperationKind::receive ||
                         operation->kind == NetworkOperationKind::datagram_receive;
    DWORD transferred = 0;
    const i32 started =
        receive ? WSARecv(socket, native(&operation->buffer), 1, &transferred, &operation->receive_flags,
                          native(&operation->overlapped), nullptr)
                : WSASend(socket, native(&operation->buffer), 1, &transferred, 0, native(&operation->overlapped), nullptr);
    if (started == SOCKET_ERROR) {
        const i32 native_error = WSAGetLastError();
        if (native_error != WSA_IO_PENDING) {
            return failure(receive ? NetworkError::receive_start : NetworkError::send_start, native_error);
        }
    } else if (loop) {
        operation->overlapped.Internal = 0;
        // The port also gets its turn: after a batch of ready operations with no wait on it, the next ones go
        // through it.
        const bool posted =
            (after_port || loop->ready_since_wait >= kNetworkLoopBatch) &&
            PostQueuedCompletionStatus(loop->completion_port, transferred,
                                       reinterpret_cast<ULONG_PTR>(operation->owner), native(&operation->overlapped));
        if (!posted) {
            ++loop->ready_since_wait;
            operation->overlapped.InternalHigh = transferred;
            operation->overlapped.hEvent = nullptr;
            if (loop->ready_tail) {
                loop->ready_tail->overlapped.hEvent = operation;
            } else {
                loop->ready_head = operation;
            }
            loop->ready_tail = operation;
        }
    }
    // Only the loop's thread polls, so no completion of the operation can be seen before this flag is set.
    *pending = static_cast<u8>(*pending | pending_bit);
    return success();
}

NetworkResult network_loop_initialize(NetworkLoop* loop) noexcept {
    reset_value<NetworkLoop>(loop);

    WSADATA data{};
    const i32 startup_error = WSAStartup(MAKEWORD(2, 2), &data);
    if (startup_error != 0) {
        return failure(NetworkError::winsock_startup, startup_error);
    }
    loop->winsock_started = true;
    // A cancelled GetAddrInfoExW lookup keeps running on a Winsock pool thread
    // after its WSA_E_CANCELLED completion, and the last WSACleanup frees the
    // namespace catalog under it. Pin one reference for the process lifetime.
    if (InterlockedCompareExchange(&g_winsock_pinned, 1, 0) == 0 && WSAStartup(MAKEWORD(2, 2), &data) != 0) {
        InterlockedExchange(&g_winsock_pinned, 0);
    }

    loop->completion_port = CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, 1);
    if (!loop->completion_port) {
        const i32 native_error = static_cast<i32>(thread_last_error());
        network_loop_release(loop);
        return failure(NetworkError::completion_port_create, native_error);
    }
    return success();
}

void network_loop_release(NetworkLoop* loop) noexcept {
    if (loop->completion_port) {
        CloseHandle(loop->completion_port);
    }
    if (loop->winsock_started) {
        WSACleanup();
    }
    reset_value<NetworkLoop>(loop);
}

NetworkResult network_connection_connect(NetworkLoop* loop, NetworkConnection* connection,
                                         const NetworkAddress& address) noexcept {
    sockaddr_storage target;
    const i32 address_bytes = socket_address(address, &target);
    if (!loop->completion_port || address_bytes <= 0) {
        return failure(NetworkError::invalid_argument, WSAEINVAL);
    }
    const i32 family = target.ss_family;

    reset_value<NetworkConnection>(connection);
    connection->socket = INVALID_SOCKET;
    connection->generation = 1;
    const SOCKET socket_value = WSASocketW(family, SOCK_STREAM, IPPROTO_TCP, nullptr, 0, WSA_FLAG_OVERLAPPED);
    if (socket_value == INVALID_SOCKET) {
        return failure(NetworkError::socket_create, WSAGetLastError());
    }
    connection->socket = socket_value;
    const BOOL no_delay = TRUE;
    if (setsockopt(socket_value, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&no_delay),
                   sizeof(no_delay)) == SOCKET_ERROR) {
        const i32 native_error = WSAGetLastError();
        network_connection_close(connection);
        return failure(NetworkError::socket_create, native_error);
    }
    // An address whose packets vanish (an IPv6 route that a VPN drops) fails in 3 s, as on Linux: a SYN, one more
    // 1 s later, and WSAETIMEDOUT 2 s after that, where Windows waits 21 s by default. The owner then has the time of
    // its budget to try the next address. A provider without the control keeps the default.
    TCP_INITIAL_RTO_PARAMETERS initial_rto{1000, 1};
    DWORD returned = 0;
    WSAIoctl(socket_value, SIO_TCP_INITIAL_RTO, &initial_rto, sizeof(initial_rto), nullptr, 0, &returned, nullptr,
             nullptr);

    const HANDLE associated =
        CreateIoCompletionPort(reinterpret_cast<HANDLE>(socket_value), loop->completion_port,
                               reinterpret_cast<ULONG_PTR>(connection), 0);
    if (!associated) {
        const i32 native_error = static_cast<i32>(thread_last_error());
        network_connection_close(connection);
        return failure(NetworkError::completion_port_associate, native_error);
    }

    GUID identifier = WSAID_CONNECTEX;
    LPFN_CONNECTEX connect_ex = nullptr;
    if (WSAIoctl(socket_value, SIO_GET_EXTENSION_FUNCTION_POINTER, &identifier, sizeof(identifier),
                 &connect_ex, sizeof(connect_ex), &returned, nullptr, nullptr) == SOCKET_ERROR ||
        !connect_ex) {
        const i32 native_error = WSAGetLastError();
        network_connection_close(connection);
        return failure(NetworkError::connect_extension, native_error);
    }
    // ConnectEx needs a bound socket: the wildcard address of the family.
    sockaddr_storage local{};
    local.ss_family = target.ss_family;
    if (bind(socket_value, reinterpret_cast<const sockaddr*>(&local), address_bytes) != 0) {
        const i32 native_error = WSAGetLastError();
        network_connection_close(connection);
        return failure(NetworkError::bind_local, native_error);
    }

    network_operation_initialize(&connection->connect_operation, connection, NetworkOperationKind::connect,
                                 connection->generation);
    connection->state = NetworkConnectionState::connecting;
    connection->connect_pending = true;
    const BOOL started = connect_ex(socket_value, reinterpret_cast<const sockaddr*>(&target), address_bytes, nullptr, 0,
                                    nullptr,
                                    native(&connection->connect_operation.overlapped));
    if (!started) {
        const i32 native_error = WSAGetLastError();
        if (native_error != WSA_IO_PENDING) {
            connection->connect_pending = false;
            connection->state = NetworkConnectionState::failed;
            network_connection_close(connection);
            return failure(NetworkError::connect_start, native_error);
        }
    }
    return success();
}

// Every caller gives the address of its connection and a buffer with bytes (the TLS stream and the Gateway check the
// queue space and the send span first).
NetworkResult network_connection_receive(NetworkConnection* connection, Slice<u8> buffer) noexcept {
    if (connection->state != NetworkConnectionState::connected || connection->receive_pending) {
        return failure(NetworkError::invalid_argument, WSAEINVAL);
    }
    network_operation_initialize(&connection->receive_operation, connection, NetworkOperationKind::receive,
                                 connection->generation);
    connection->receive_operation.buffer.buf = reinterpret_cast<char*>(buffer.data);
    connection->receive_operation.buffer.len = buffer.count;
    return network_socket_start(connection->socket, connection->loop, &connection->receive_operation,
                                reinterpret_cast<u8*>(&connection->receive_pending), 1, false);
}

NetworkResult network_connection_send(NetworkConnection* connection, ConstSlice<u8> buffer) noexcept {
    if (connection->state != NetworkConnectionState::connected || connection->send_pending) {
        return failure(NetworkError::invalid_argument, WSAEINVAL);
    }
    network_operation_initialize(&connection->send_operation, connection, NetworkOperationKind::send,
                                 connection->generation);
    connection->send_operation.buffer.buf = reinterpret_cast<char*>(const_cast<u8*>(buffer.data));
    connection->send_operation.buffer.len = buffer.count;
    return network_socket_start(connection->socket, connection->loop, &connection->send_operation,
                                reinterpret_cast<u8*>(&connection->send_pending), 1, false);
}

void network_connection_close(NetworkConnection* connection) noexcept {
    if (connection->socket != INVALID_SOCKET && connection->socket != 0) {
        closesocket(connection->socket);
    }
    connection->socket = INVALID_SOCKET;
    ++connection->generation;
    connection->state = NetworkConnectionState::closed;
}

NetworkResult network_resolver_start(NetworkLoop* loop, NetworkResolver* resolver,
                                     const wchar_t* hostname, const wchar_t* service) noexcept {
    if (!loop->completion_port || resolver->pending || resolver->results || hostname[0] == 0) {
        return failure(NetworkError::invalid_argument, WSAEINVAL);
    }

#if defined(MAICORD_TEST_HOOKS)
    // MAICORD_TEST_SERVER: every lookup answers with the fake server's address (platform/net/test_server.hpp).
    const TestServerEndpoint* test_server = nullptr;
    const TestServerState test_server_state = test_server_endpoint(&test_server);
    if (test_server_state == TestServerState::invalid) {
        return failure(NetworkError::invalid_argument, WSAEINVAL);
    }
    if (test_server_state == TestServerState::active) {
        hostname = test_server->host;
        service = test_server->service;
    }
#endif

    reset_value<NetworkResolver>(resolver);
    resolver->generation = 1;
    resolver->operation.owner = resolver;
    resolver->operation.generation = resolver->generation;
    resolver->operation.kind = NetworkOperationKind::resolve;
    resolver->hints.ai_family = AF_UNSPEC;
    resolver->hints.ai_socktype = SOCK_STREAM;
    resolver->hints.ai_protocol = IPPROTO_TCP;
    resolver->completion_port = loop->completion_port;
    resolver->state = NetworkResolverState::resolving;
    resolver->pending = true;

    const i32 started = GetAddrInfoExW(hostname, service, NS_DNS, nullptr, native(&resolver->hints),
                                      &resolver->results, nullptr, native(&resolver->operation.overlapped),
                                      resolve_complete, &resolver->cancel_handle);
    if (started == WSA_IO_PENDING) {
        return success();
    }

    // Winsock only invokes the callback for the pending path. Normalize an
    // immediate success or failure into the same NetworkLoop completion stream.
    if (!post_resolve_complete(resolver, static_cast<DWORD>(started))) {
        resolver->pending = false;
        resolver->state = NetworkResolverState::failed;
        return failure(NetworkError::resolve_start, static_cast<i32>(thread_last_error()));
    }
    return success();
}

NetworkResult network_resolver_cancel(NetworkResolver* resolver) noexcept {
    if (!resolver->pending || resolver->state != NetworkResolverState::resolving ||
        !resolver->cancel_handle) {
        return failure(NetworkError::invalid_argument, WSAEINVAL);
    }
    const i32 cancelled = GetAddrInfoExCancel(&resolver->cancel_handle);
    if (cancelled != 0) {
        return failure(NetworkError::resolve_cancel, cancelled);
    }
    return success();
}

bool network_resolver_release(NetworkResolver* resolver) noexcept {
    if (resolver->pending) {
        return false;
    }
    if (resolver->results) {
        FreeAddrInfoExW(resolver->results);
    }
    reset_value<NetworkResolver>(resolver);
    return true;
}

NetworkResult network_signal_post(NetworkLoop* loop, NetworkSignal* signal, u32 value) noexcept {
    if (!loop->completion_port || InterlockedCompareExchange(&signal->pending, 1, 0) != 0) {
        return failure(NetworkError::invalid_argument, ERROR_INVALID_PARAMETER);
    }
    network_operation_initialize(&signal->operation, signal, NetworkOperationKind::signal, 0);
    signal->value = value;
    if (!PostQueuedCompletionStatus(loop->completion_port, 0, reinterpret_cast<ULONG_PTR>(signal),
                                    native(&signal->operation.overlapped))) {
        const i32 native_error = static_cast<i32>(thread_last_error());
        InterlockedExchange(&signal->pending, 0);
        return failure(NetworkError::signal_post, native_error);
    }
    return success();
}

NetworkPollResult network_loop_poll(NetworkLoop* loop, u32 timeout_milliseconds) noexcept {
    NetworkPollResult result{};
    result.state = NetworkPollState::error;
    if (!loop->completion_port) {
        result.completion.native_error = ERROR_INVALID_PARAMETER;
        return result;
    }

    // The order of a poll's sources: the batch that the last wait removed from the port, then the ready list, then
    // one wait, which removes every completion already queued, up to a batch. Only the wait is a system call.
    NetworkOperation* operation = nullptr;
    ULONG_PTR completion_key = 0;
    DWORD transferred = 0;
    if (loop->batch_next == loop->batch_count && loop->ready_head) {
        operation = loop->ready_head;
        loop->ready_head = static_cast<NetworkOperation*>(operation->overlapped.hEvent);
        if (!loop->ready_head) {
            loop->ready_tail = nullptr;
        }
        completion_key = reinterpret_cast<ULONG_PTR>(operation->owner);
        transferred = static_cast<DWORD>(operation->overlapped.InternalHigh);
    } else {
        if (loop->batch_next == loop->batch_count) {
            ULONG removed = 0;
            loop->ready_since_wait = 0;
            if (!GetQueuedCompletionStatusEx(loop->completion_port, native(loop->batch), kNetworkLoopBatch, &removed,
                                             timeout_milliseconds, FALSE)) {
                const i32 native_error = static_cast<i32>(thread_last_error());
                if (native_error == WAIT_TIMEOUT) {
                    result.state = NetworkPollState::timeout;
                    return result;
                }
                result.completion.native_error = native_error;
                return result;
            }
            loop->batch_next = 0;
            loop->batch_count = removed;
        }
        const NetworkCompletionEntry& entry = loop->batch[loop->batch_next++];
        if (!entry.lpOverlapped) {
            result.completion.native_error = 0;
            return result;
        }
        operation = reinterpret_cast<NetworkOperation*>(entry.lpOverlapped);
        completion_key = entry.lpCompletionKey;
        transferred = entry.dwNumberOfBytesTransferred;
    }
    const auto owned = [&](const auto* owner) noexcept {
        return owner && operation->generation == owner->generation &&
               completion_key == reinterpret_cast<ULONG_PTR>(owner);
    };
    result.state = NetworkPollState::completion;
    if (operation->kind == NetworkOperationKind::signal) {
        auto* signal = static_cast<NetworkSignal*>(operation->owner);
        result.completion.signal = signal;
        result.completion.signal_value = signal ? signal->value : 0;
        result.completion.kind = NetworkOperationKind::signal;
        result.completion.succeeded = signal != nullptr;
        result.completion.stale = !signal || completion_key != reinterpret_cast<ULONG_PTR>(signal);
        if (signal) {
            InterlockedExchange(&signal->pending, 0);
        }
        return result;
    }
    if (operation->kind == NetworkOperationKind::resolve) {
        auto* resolver = static_cast<NetworkResolver*>(operation->owner);
        result.completion.resolver = resolver;
        result.completion.native_error = resolver ? resolver->native_error : WSAEINVAL;
        result.completion.kind = NetworkOperationKind::resolve;
        result.completion.succeeded = resolver && resolver->native_error == 0;
        result.completion.stale = !owned(resolver);
        if (result.completion.stale) {
            return result;
        }
        resolver->pending = false;
        resolver->cancel_handle = nullptr;
        if (resolver->native_error == 0) {
            resolver->state = NetworkResolverState::resolved;
            publish_addresses(resolver);
        } else if (resolver->native_error == WSA_E_CANCELLED) {
            resolver->state = NetworkResolverState::cancelled;
        } else {
            resolver->state = NetworkResolverState::failed;
        }
        return result;
    }

    // The request's status, which GetQueuedCompletionStatus turned into its result and last error.
    const NTSTATUS status = static_cast<NTSTATUS>(operation->overlapped.Internal);
    const bool succeeded = status >= 0;
    result.completion.transferred = transferred;
    result.completion.native_error = succeeded ? 0 : static_cast<i32>(RtlNtStatusToDosError(status));
    result.completion.kind = operation->kind;
    result.completion.succeeded = succeeded;
    if (operation->kind == NetworkOperationKind::file_read || operation->kind == NetworkOperationKind::file_write) {
        auto* file = static_cast<NetworkFile*>(operation->owner);
        result.completion.file = file;
        result.completion.stale = !owned(file);
        if (!result.completion.stale) file->pending = false;
        return result;
    }

    if (operation->kind == NetworkOperationKind::datagram_receive || operation->kind == NetworkOperationKind::datagram_send) {
        auto* datagram = static_cast<NetworkDatagram*>(operation->owner);
        result.completion.datagram = datagram;
        const bool is_owned = owned(datagram);
        result.completion.stale = !is_owned || !datagram->open;
        // Even a cancelled/closed owner's packet retires the corresponding I/O.
        // A zero-length receive is a valid datagram, never a peer-close signal.
        if (is_owned) {
            if (operation->kind == NetworkOperationKind::datagram_send) {
                datagram->send_pending = false;
            } else if (operation == &datagram->receive_operation) {
                datagram->receive_pending = false;
            } else {
                const auto slot = static_cast<u32>(operation - datagram->extra_receive_operations);
                result.completion.datagram_slot = static_cast<u8>(slot + 1);
                datagram->extra_receive_pending = static_cast<u8>(datagram->extra_receive_pending & ~(1u << slot));
            }
        }
        return result;
    }
    auto* connection = static_cast<NetworkConnection*>(operation->owner);
    result.completion.connection = connection;
    result.completion.stale = !owned(connection);
    if (result.completion.stale) {
        return result;
    }

    switch (operation->kind) {
    case NetworkOperationKind::connect:
        connection->connect_pending = false;
        if (succeeded &&
            setsockopt(connection->socket, SOL_SOCKET, SO_UPDATE_CONNECT_CONTEXT, nullptr, 0) == 0) {
            connection->state = NetworkConnectionState::connected;
            if (network_socket_skip_port(connection->socket)) {
                connection->loop = loop;
            }
        } else {
            if (succeeded) {
                result.completion.succeeded = false;
                result.completion.native_error = WSAGetLastError();
            }
            connection->state = NetworkConnectionState::failed;
        }
        break;
    case NetworkOperationKind::receive:
        connection->receive_pending = false;
        if (!succeeded) {
            connection->state = NetworkConnectionState::failed;
        } else if (transferred == 0) {
            connection->state = NetworkConnectionState::peer_closed;
        }
        break;
    case NetworkOperationKind::send:
        connection->send_pending = false;
        if (!succeeded) {
            connection->state = NetworkConnectionState::failed;
        }
        break;
    case NetworkOperationKind::resolve:
    case NetworkOperationKind::signal:
    case NetworkOperationKind::file_read:
    case NetworkOperationKind::file_write:
    case NetworkOperationKind::datagram_receive:
    case NetworkOperationKind::datagram_send:
        break;
    }
    return result;
}

void network_connection_reset(NetworkConnection* connection) noexcept {
    connection->socket = INVALID_SOCKET;
}

bool network_connection_has_socket(const NetworkConnection& connection) noexcept {
    return connection.socket != INVALID_SOCKET && connection.socket != 0;
}

i32 network_last_error() noexcept {
    return WSAGetLastError();
}

bool network_address_parse(const char* text, u16 port, NetworkAddress* address) noexcept {
    clear_bytes(address, sizeof(*address));
    IN_ADDR v4{};
    IN6_ADDR v6{};
    if (!text) {
        return false;
    }
    if (InetPtonA(AF_INET, text, &v4) == 1) {
        address->family = 4;
        copy_bytes(address->ip, &v4, 4);
    } else if (InetPtonA(AF_INET6, text, &v6) == 1) {
        address->family = 6;
        copy_bytes(address->ip, &v6, 16);
    } else {
        return false;
    }
    address->port = port;
    return true;
}

bool network_address_is_ipv6_literal(const wchar_t* text) noexcept {
    IN6_ADDR address{};
    return text && InetPtonW(AF_INET6, text, &address) == 1;
}

} // namespace maicord
