#pragma once

#include "maicord/core/memory.hpp"
#include "maicord/platform/net/network.hpp"
#include "maicord/sys/winsock.hpp"

// The Windows tests that talk to a Winsock peer directly name its address as a sockaddr; the network layer takes a
// NetworkAddress.

namespace maicord {

// The NetworkAddress of an IPv4 or IPv6 sockaddr (`bytes` long); an empty one for anything else.
inline NetworkAddress test_network_address(const void* socket_address, u32 bytes) noexcept {
    NetworkAddress address{};
    const auto* generic = static_cast<const sockaddr*>(socket_address);
    if (generic->sa_family == AF_INET && bytes >= sizeof(sockaddr_in)) {
        const auto* v4 = static_cast<const sockaddr_in*>(socket_address);
        address.family = 4;
        address.port = ntohs(v4->sin_port);
        copy_bytes(address.ip, &v4->sin_addr, 4);
    } else if (generic->sa_family == AF_INET6 && bytes >= sizeof(sockaddr_in6)) {
        const auto* v6 = static_cast<const sockaddr_in6*>(socket_address);
        address.family = 6;
        address.port = ntohs(v6->sin6_port);
        copy_bytes(address.ip, &v6->sin6_addr, 16);
        address.scope_id = v6->sin6_scope_id;
    }
    return address;
}

// The loopback address of an address family (AF_INET or AF_INET6) with port 0, for a bind; its size.
inline i32 test_loopback_address(int family, sockaddr_storage* address) noexcept {
    *address = {};
    if (family == AF_INET) {
        auto* a = reinterpret_cast<sockaddr_in*>(address);
        a->sin_family = AF_INET;
        a->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        return sizeof(*a);
    }
    auto* a = reinterpret_cast<sockaddr_in6*>(address);
    a->sin6_family = AF_INET6;
    a->sin6_addr = in6addr_loopback;
    return sizeof(*a);
}

} // namespace maicord
