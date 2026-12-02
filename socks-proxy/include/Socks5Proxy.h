#pragma once
#include <poll.h>
#include <chrono>
#include <cstdint>
#include <string>
#include <memory>
#include <vector>
#include "Connection.h"
#include "DnsResolver.h"
#include "UniqueFd.h"

class Socks5Proxy {
public:
    using Clock = std::chrono::steady_clock;

    explicit Socks5Proxy(uint16_t port, const std::string& dnsServer = "");
    void run();

private:
    enum class Kind { Listen, Dns, Client, Remote };
    struct Entry {
        Kind kind;
        Connection* conn;
    };

    void buildPollSet(bool acceptNew, Clock::time_point now);
    void dispatch();
    void acceptClient();
    void maintainConnections(Clock::time_point now);
    int pollTimeoutMs(Clock::time_point now) const;

    UniqueFd listen_;
    DnsResolver dns_;
    std::vector<std::unique_ptr<Connection>> conns_;
    size_t maxConns_ = 1;
    bool acceptPaused_ = false;
    Clock::time_point acceptRetryAt_ = Clock::time_point::max();
    Clock::time_point stopDeadline_ = Clock::time_point::max();
    Clock::time_point nextConnDeadline_ = Clock::time_point::max();
    std::vector<pollfd> pfds_;
    std::vector<Entry> entries_;
};