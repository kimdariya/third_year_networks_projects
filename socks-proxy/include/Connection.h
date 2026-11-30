#pragma once
#include <chrono>
#include <cstdint>
#include <netinet/in.h>
#include "Buffer.h"
#include "DnsResolver.h"
#include "UniqueFd.h"

class Connection {
public:
    using Clock = std::chrono::steady_clock;

    Connection(UniqueFd client, DnsResolver& dns);
    ~Connection();

    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;

    bool closed() const { return closed_; }

    int clientFd() const { return client_.get(); }
    int remoteFd() const { return remote_.get(); }

    Clock::time_point deadline() const { return deadline_; }
    bool expired(Clock::time_point now) const { return now >= deadline_; }
    void expire();

    short clientEvents() const;
    short remoteEvents() const;

    void onClientEvent(short revents);
    void onRemoteEvent(int fd, short revents);

private:
    enum class State { Greeting, Request, Resolving, Connecting, Relay, Closing };

    void parseHandshake();
    bool parseGreeting();
    void parseRequest();
    void onResolved(bool ok, uint32_t ip);
    void startConnect(uint32_t ipNetworkOrder);
    void onConnectDone();
    void onConnected();
    void putReply(uint8_t rep, const sockaddr_in* bound);
    void replyAndClose(uint8_t rep);

    void readClient();
    void writeClient();
    void readRemote();
    void writeRemote();
    void afterEvent();
    void terminate();

    void arm(std::chrono::milliseconds after) { deadline_ = Clock::now() + after; }

    UniqueFd client_;
    UniqueFd remote_;
    DnsResolver& dns_;
    State state_ = State::Greeting;
    Buffer toRemote_;
    Buffer toClient_;
    bool clientEof_ = false;
    bool remoteEof_ = false;
    bool clientHangup_ = false;
    bool remoteHangup_ = false;
    bool remoteWrShut_ = false;
    bool clientWrShut_ = false;
    bool closed_ = false;
    int dnsId_ = -1;
    uint16_t portBe_ = 0;
    Clock::time_point deadline_{};
};