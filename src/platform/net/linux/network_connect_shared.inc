// The first part of network_connection_connect, the same for the io_uring loop (network.cpp) and Android's epoll loop
// (../android/network.cpp): the address, the reset connection and its socket. Each includes it as the start of the
// function's body (a function of its own changes the code of the Linux program), which then has `target`,
// `address_bytes` and `fd` and starts the connect its own way.
    SockAddrStorage target;
    const u32 address_bytes = to_socket_address(address, &target);
    if (!loop->ready || address_bytes == 0) return failure(NetworkError::invalid_argument, WSAEINVAL);
    reset_value<NetworkConnection>(connection);
    connection->generation = 1;
    connection->loop = loop;
    const int family = address.family == 4 ? kAfInet : kAfInet6;
    const long opened = sys_socket(family, kSockStream | kSockNonBlock | kSockCloseOnExec, 0);
    if (syscall_failed(opened)) return failure(NetworkError::socket_create, map_result(opened));
    const int fd = static_cast<int>(opened);
    connection->socket = token(fd);
    const int no_delay = 1;
    const long option = sys_setsockopt(fd, kSolTcp, kTcpNoDelay, &no_delay, sizeof(no_delay));
    if (syscall_failed(option)) {
        const i32 native_error = map_result(option);
        network_connection_close(connection);
        return failure(NetworkError::socket_create, native_error);
    }
    // An address whose packets vanish (an IPv6 route that a VPN drops) fails in 3 s, as on Windows: a SYN, one more
    // 1 s later, and ETIMEDOUT 2 s after that, where the default of six more SYNs waits 127 s. The owner then has the
    // time of its budget to try the next address.
    const int syn_count = 1;
    sys_setsockopt(fd, kSolTcp, kTcpSynCount, &syn_count, sizeof(syn_count));
