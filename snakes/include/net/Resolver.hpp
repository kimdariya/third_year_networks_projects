#pragma once
#include <netdb.h>
#include <optional>
#include <string>
#include "common/Endpoint.hpp"

inline std::optional<Endpoint> resolveIpv4(const std::string& host, uint16_t port) {
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    addrinfo* res = nullptr;
    if (::getaddrinfo(host.c_str(), nullptr, &hints, &res) != 0 || !res) return std::nullopt;
    auto* sin = reinterpret_cast<sockaddr_in*>(res->ai_addr);
    Endpoint ep(ntohl(sin->sin_addr.s_addr), port);
    ::freeaddrinfo(res);
    return ep;
}
