#pragma once
#include <netinet/in.h>
#include <chrono>
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>
#include "UniqueFd.h"

class DnsResolver {
public:
    using Callback = std::function<void(bool ok, uint32_t ipNetworkOrder)>;

    explicit DnsResolver(const std::string& dnsServer = "");

    int fd() const { return sock_.get(); }
    int resolve(const std::string& host, Callback cb);
    void cancel(int id);

    void onReadable();
    void expireOld();

    int timeoutMs() const;

private:
    using Clock = std::chrono::steady_clock;

    struct Pending {
        Callback cb;
        std::vector<uint8_t> query;
        std::string host;
        Clock::time_point sentAt;
        Clock::time_point deadline;
        int attempts = 1;
    };

    struct CacheEntry {
        uint32_t ip = 0;
        Clock::time_point expires{};
    };

    void sendQuery(Pending& p);
    void remember(const std::string& host, uint32_t ip, long ttl);

    UniqueFd sock_;
    sockaddr_in server_{};
    std::unordered_map<uint16_t, Pending> pending_;
    std::unordered_map<std::string, CacheEntry> cache_;
    uint16_t nextId_ = 1;
};