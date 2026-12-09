#include "net/UdpSocket.hpp"
#include <arpa/inet.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <sys/socket.h>
#include <unistd.h>
#include <cerrno>
#include <cstring>
#include <stdexcept>

namespace {
constexpr size_t kMaxUdpDatagramBytes = 65536;
}

UdpSocket::UdpSocket() {
    fd_ = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (fd_ < 0) throw std::runtime_error("Failed to create UDP socket");
    int flags = ::fcntl(fd_, F_GETFL, 0);
    ::fcntl(fd_, F_SETFL, flags | O_NONBLOCK);
}

UdpSocket::~UdpSocket() {
    if (fd_ >= 0) ::close(fd_);
}

Endpoint UdpSocket::localEndpoint() const {
    sockaddr_in addr{};
    socklen_t len = sizeof addr;
    if (::getsockname(fd_, reinterpret_cast<sockaddr*>(&addr), &len) != 0) return Endpoint();
    return Endpoint::fromSockaddr(addr);
}

void UdpSocket::bindAny(uint16_t port, bool shared) {
    if (shared) {
        int on = 1;
        ::setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
#ifdef SO_REUSEPORT
        ::setsockopt(fd_, SOL_SOCKET, SO_REUSEPORT, &on, sizeof on);
#endif
    }
    sockaddr_in addr = Endpoint(INADDR_ANY, port).toSockaddr();
    if (::bind(fd_, reinterpret_cast<sockaddr*>(&addr), sizeof addr) < 0)
        throw std::runtime_error(std::string("bind: ") + std::strerror(errno));
}

std::vector<in_addr> UdpSocket::multicastInterfaces() {
    std::vector<in_addr> result;
    ifaddrs* list = nullptr;
    if (::getifaddrs(&list) != 0) return result;
    for (ifaddrs* it = list; it; it = it->ifa_next) {
        if (!it->ifa_addr || it->ifa_addr->sa_family != AF_INET) continue;
        if (!(it->ifa_flags & IFF_UP) || !(it->ifa_flags & IFF_MULTICAST)) continue;
        result.push_back(reinterpret_cast<sockaddr_in*>(it->ifa_addr)->sin_addr);
    }
    ::freeifaddrs(list);
    return result;
}

void UdpSocket::joinGroup(uint32_t group) {
    auto ifaces = multicastInterfaces();
    if (ifaces.empty()) ifaces.push_back(in_addr{htonl(INADDR_ANY)});
    for (const in_addr& iface : ifaces) {
        ip_mreq mreq{};
        mreq.imr_multiaddr.s_addr = htonl(group);
        mreq.imr_interface = iface;
        ::setsockopt(fd_, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof mreq);
    }
}

bool UdpSocket::sendTo(const Endpoint& to, const std::string& data) {
    sockaddr_in addr = to.toSockaddr();
    return ::sendto(fd_, data.data(), data.size(), 0, reinterpret_cast<sockaddr*>(&addr), sizeof addr) >= 0;
}

void UdpSocket::sendToGroup(uint32_t group, uint16_t port, const std::string& data) {
    auto ifaces = multicastInterfaces();
    if (ifaces.empty()) ifaces.push_back(in_addr{htonl(INADDR_ANY)});
    for (const in_addr& iface : ifaces) {
        ::setsockopt(fd_, IPPROTO_IP, IP_MULTICAST_IF, &iface, sizeof iface);
        sendTo(Endpoint(group, port), data);
    }
}

bool UdpSocket::receive(Endpoint& from, std::string& data) {
    static char buffer[kMaxUdpDatagramBytes];
    sockaddr_in addr{};
    socklen_t len = sizeof addr;
    ssize_t n = ::recvfrom(fd_, buffer, sizeof buffer, 0, reinterpret_cast<sockaddr*>(&addr), &len);
    if (n < 0) return false;
    from = Endpoint::fromSockaddr(addr);
    data.assign(buffer, static_cast<size_t>(n));
    return true;
}
