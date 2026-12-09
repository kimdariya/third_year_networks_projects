#pragma once
#include <arpa/inet.h>
#include <netinet/in.h>
#include <cctype>
#include <cstdint>
#include <optional>
#include <string>
#include <tuple>

class Endpoint {
public:
    Endpoint() = default;
    Endpoint(uint32_t ip, uint16_t port) : ip_(ip), port_(port) {}

    uint32_t ip() const { return ip_; }
    uint16_t port() const { return port_; }
    bool valid() const { return port_ != 0; }

    bool operator==(const Endpoint& o) const { return ip_ == o.ip_ && port_ == o.port_; }
    bool operator!=(const Endpoint& o) const { return !(*this == o); }
    bool operator<(const Endpoint& o) const { return std::tie(ip_, port_) < std::tie(o.ip_, o.port_); }

    std::string ipString() const {
        return std::to_string((ip_ >> kOctet3Shift) & kOctetMask) + "." +
               std::to_string((ip_ >> kOctet2Shift) & kOctetMask) + "." +
               std::to_string((ip_ >> kOctet1Shift) & kOctetMask) + "." +
               std::to_string(ip_ & kOctetMask);
    }
    std::string toString() const { return ipString() + ":" + std::to_string(port_); }

    static std::optional<uint32_t> parseIp(const std::string& s) {
        if (s.empty() || s.size() > kMaxIpv4StringBytes) return std::nullopt;
        uint32_t result = 0;
        size_t pos = 0;
        for (int part = 0; part < kIpv4OctetCount; ++part) {
            size_t start = pos;
            while (pos < s.size() && std::isdigit(static_cast<unsigned char>(s[pos]))) ++pos;
            size_t len = pos - start;
            if (len == 0 || len > kMaxOctetDigits || (len > 1 && s[start] == '0')) return std::nullopt;
            int v = std::stoi(s.substr(start, len));
            if (v > static_cast<int>(kOctetMask)) return std::nullopt;
            result = (result << kOctetBits) | static_cast<uint32_t>(v);
            if (part + 1 < kIpv4OctetCount) {
                if (pos >= s.size() || s[pos] != '.') return std::nullopt;
                ++pos;
            }
        }
        if (pos != s.size()) return std::nullopt;
        return result;
    }

    sockaddr_in toSockaddr() const {
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(ip_);
        a.sin_port = htons(port_);
        return a;
    }
    static Endpoint fromSockaddr(const sockaddr_in& a) {
        return Endpoint(ntohl(a.sin_addr.s_addr), ntohs(a.sin_port));
    }

private:
    static constexpr int kIpv4OctetCount = 4;
    static constexpr size_t kMaxIpv4StringBytes = 15;
    static constexpr size_t kMaxOctetDigits = 3;
    static constexpr int kOctetBits = 8;
    static constexpr int kOctet1Shift = 8;
    static constexpr int kOctet2Shift = 16;
    static constexpr int kOctet3Shift = 24;
    static constexpr uint32_t kOctetMask = 255u;

    uint32_t ip_ = 0;
    uint16_t port_ = 0;
};
