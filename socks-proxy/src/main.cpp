#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <exception>

#include "Socks5Proxy.h"

namespace {
    constexpr long kMinPort = 1;
    constexpr long kMaxPort = 65535;
}

int main(int argc, char** argv) {
    if (argc < 2 || argc > 3) {
        std::fprintf(stderr, "usage: %s <port> [dns_server:port]\n", argv[0]);
        return 1;
    }
    char* end = nullptr;
    errno = 0;
    const long port = std::strtol(argv[1], &end, 10);
    std::string dnsServer = (argc == 3) ? argv[2] : "";
    if (errno != 0 || end == argv[1] || *end != '\0' || port < kMinPort || port > kMaxPort) {
        std::fprintf(stderr, "bad port: %s\n", argv[1]);
        return 1;
    }
    try {
        Socks5Proxy proxy(static_cast<uint16_t>(port), dnsServer);
        proxy.run();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
    return 0;
}