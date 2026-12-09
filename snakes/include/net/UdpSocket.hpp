#pragma once
#include <netinet/in.h>
#include <string>
#include <vector>
#include "common/Endpoint.hpp"

class UdpSocket {
public:
    UdpSocket();
    ~UdpSocket();
    UdpSocket(const UdpSocket&) = delete;
    UdpSocket& operator=(const UdpSocket&) = delete;

    int fd() const { return fd_; }
    Endpoint localEndpoint() const;
    void bindAny(uint16_t port, bool shared = false);
    void joinGroup(uint32_t group);
    bool sendTo(const Endpoint& to, const std::string& data);
    void sendToGroup(uint32_t group, uint16_t port, const std::string& data);
    bool receive(Endpoint& from, std::string& data);

private:
    static std::vector<in_addr> multicastInterfaces();
    int fd_ = -1;
};
