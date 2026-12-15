// The connection and signal calls of network.hpp, the same for the io_uring loop (network.cpp) and Android's epoll loop
// (../android/network.cpp); each includes it inside namespace maicord after network_connection_connect.

// Every caller gives the address of its connection and a buffer with bytes (the TLS stream and the Gateway check the
// queue space and the send span first).
NetworkResult network_connection_receive(NetworkConnection* connection, Slice<u8> buffer) noexcept {
    if (connection->state != NetworkConnectionState::connected || connection->receive_pending)
        return failure(NetworkError::invalid_argument, WSAEINVAL);
    network_operation_initialize(&connection->receive_operation, connection, NetworkOperationKind::receive,
                                 connection->generation);
    connection->receive_operation.buffer.buf = reinterpret_cast<char*>(buffer.data);
    connection->receive_operation.buffer.len = buffer.count;
    connection->receive_pending = true;
    start(connection->loop, &connection->receive_operation);
    return success();
}

NetworkResult network_connection_send(NetworkConnection* connection, ConstSlice<u8> buffer) noexcept {
    if (connection->state != NetworkConnectionState::connected || connection->send_pending)
        return failure(NetworkError::invalid_argument, WSAEINVAL);
    network_operation_initialize(&connection->send_operation, connection, NetworkOperationKind::send,
                                 connection->generation);
    connection->send_operation.buffer.buf = reinterpret_cast<char*>(const_cast<u8*>(buffer.data));
    connection->send_operation.buffer.len = buffer.count;
    connection->send_pending = true;
    start(connection->loop, &connection->send_operation);
    return success();
}

void network_connection_close(NetworkConnection* connection) noexcept {
    if (connection->socket != 0) {
        const int fd = descriptor(connection->socket);
        // The requests under way are cancelled before the descriptor goes: each finishes once, as a stale completion.
        if (connection->connect_pending || connection->receive_pending || connection->send_pending)
            cancel_socket(connection->loop, fd);
        sys_close(fd);
        connection->socket = 0;
    }
    ++connection->generation;
    connection->state = NetworkConnectionState::closed;
}

void network_connection_reset(NetworkConnection* connection) noexcept { connection->socket = 0; }

NetworkResult network_signal_post(NetworkLoop* loop, NetworkSignal* signal, u32 value) noexcept {
    if (!loop->ready || InterlockedCompareExchange(&signal->pending, 1, 0) != 0)
        return failure(NetworkError::invalid_argument, ERROR_INVALID_PARAMETER);
    network_operation_initialize(&signal->operation, signal, NetworkOperationKind::signal, 0);
    signal->value = value;
    post(loop, &signal->operation, true, 0, 0);
    return success();
}
