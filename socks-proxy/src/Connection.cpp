#include "Connection.h"
#include <arpa/inet.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <cerrno>
#include <cstring>
#include <string>

namespace {

constexpr uint8_t kVersion = 0x05;
constexpr uint8_t kMethodNoAuth = 0x00;
constexpr uint8_t kMethodNoneAcceptable = 0xFF;
constexpr uint8_t kCmdConnect = 0x01;
constexpr uint8_t kAtypIPv4 = 0x01;
constexpr uint8_t kAtypDomain = 0x03;

constexpr uint8_t kRepSucceeded = 0x00;
constexpr uint8_t kRepGeneralFailure = 0x01;
constexpr uint8_t kRepNetworkUnreachable = 0x03;
constexpr uint8_t kRepHostUnreachable = 0x04;
constexpr uint8_t kRepConnectionRefused = 0x05;
constexpr uint8_t kRepTtlExpired = 0x06;
constexpr uint8_t kRepCommandNotSupported = 0x07;
constexpr uint8_t kRepAddressNotSupported = 0x08;

constexpr size_t kGreetingFixedSize = 2;

constexpr size_t kRequestFixedSize = 4;
constexpr size_t kDomainOffset = kRequestFixedSize + 1;
constexpr size_t kIPv4Size = 4;
constexpr size_t kPortSize = 2;

constexpr size_t kReplyAddrOffset = 4;
constexpr size_t kReplyPortOffset = kReplyAddrOffset + kIPv4Size;
constexpr size_t kReplySize = kReplyPortOffset + kPortSize;

constexpr std::chrono::milliseconds kHandshakeTimeout{10000};
constexpr std::chrono::milliseconds kResolveTimeout{7000};
constexpr std::chrono::milliseconds kConnectTimeout{10000};
constexpr std::chrono::milliseconds kReplyTimeout{2000};

bool retry(int e) { return e == EAGAIN || e == EWOULDBLOCK || e == EINTR; }

uint8_t replyFromErrno(int e) {
    switch (e) {
        case ENETUNREACH: return kRepNetworkUnreachable;
        case EHOSTUNREACH: return kRepHostUnreachable;
        case ECONNREFUSED: return kRepConnectionRefused;
        case ETIMEDOUT: return kRepHostUnreachable;
        default: return kRepGeneralFailure;
    }
}

bool setNonBlock(int fd) {
    int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags < 0) return false;
    return ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

bool failed(int fd) {
    int err = 0;
    socklen_t len = sizeof err;
    if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) < 0) return true;
    return err != 0;
}

}

Connection::Connection(UniqueFd client, DnsResolver& dns)
    : client_(std::move(client)), dns_(dns) {
    arm(kHandshakeTimeout);
}

Connection::~Connection() { terminate(); }

void Connection::terminate() {
    if (closed_) return;
    closed_ = true;
    if (dnsId_ >= 0) {
        dns_.cancel(dnsId_);
        dnsId_ = -1;
    }
    remote_.reset();
    client_.reset();
}

void Connection::expire() {
    if (closed_) return;
    if (state_ == State::Connecting) {
        replyAndClose(kRepTtlExpired);
    } else if (state_ == State::Resolving) {
        replyAndClose(kRepHostUnreachable);
    } else {
        terminate();
    }
}

short Connection::clientEvents() const {
    if (state_ == State::Closing) return POLLOUT;
    short ev = 0;
    if ((!clientEof_ || clientHangup_) && toRemote_.space() > 0) ev |= POLLIN;
    if (!toClient_.empty()) ev |= POLLOUT;
    return ev;
}

short Connection::remoteEvents() const {
    if (!remote_.valid()) return 0;
    if (state_ == State::Connecting) return POLLOUT;
    short ev = 0;
    if (state_ == State::Relay) {
        if ((!remoteEof_ || remoteHangup_) && toClient_.space() > 0) ev |= POLLIN;
        if (!toRemote_.empty()) ev |= POLLOUT;
    }
    return ev;
}

void Connection::onClientEvent(short revents) {
    if (closed_) return;
    if (state_ == State::Closing && (revents & (POLLERR | POLLHUP))) {
        terminate();
        return;
    }
    if (revents & POLLERR) {
        if (failed(client_.get())) {
            terminate();
            return;
        }
    }
    if (revents & POLLHUP) {
        clientHangup_ = true;
    }
    if ((revents & (POLLIN | POLLHUP)) || clientHangup_) {
        if (toRemote_.space() > 0) {
            readClient();
        }
    }
    if (!closed_ && (revents & POLLOUT)) writeClient();
    afterEvent();
}

void Connection::onRemoteEvent(int fd, short revents) {
    if (closed_ || fd != remote_.get()) return;
    if (state_ == State::Connecting) {
        if (revents & (POLLOUT | POLLERR | POLLHUP)) onConnectDone();
        afterEvent();
        return;
    }
    if (revents & POLLERR) {
        if (failed(fd)) {
            terminate();
            return;
        }
    }
    if (revents & POLLHUP) {
        remoteHangup_ = true;
    }
    if ((revents & (POLLIN | POLLHUP)) || remoteHangup_) {
        if (toClient_.space() > 0) {
            readRemote();
        }
    }
    if (!closed_ && (revents & POLLOUT)) writeRemote();
    afterEvent();
}

void Connection::parseHandshake() {
    while (!closed_) {
        if (state_ == State::Greeting) {
            if (!parseGreeting()) return;
        } else {
            if (state_ == State::Request) parseRequest();
            return;
        }
    }
}

bool Connection::parseGreeting() {
    if (toRemote_.size() < kGreetingFixedSize) return false;
    const uint8_t* p = toRemote_.data();
    if (p[0] != kVersion) {
        terminate();
        return false;
    }
    const size_t methods = p[1];
    if (toRemote_.size() < kGreetingFixedSize + methods) return false;
    bool noAuth = false;
    for (size_t i = 0; i < methods; i++) {
        noAuth |= (p[kGreetingFixedSize + i] == kMethodNoAuth);
    }
    const uint8_t rep[kGreetingFixedSize] = {
        kVersion, static_cast<uint8_t>(noAuth ? kMethodNoAuth : kMethodNoneAcceptable)};
    toClient_.append(rep, kGreetingFixedSize);
    toRemote_.consume(kGreetingFixedSize + methods);
    if (noAuth) {
        state_ = State::Request;
    } else {
        state_ = State::Closing;
        arm(kReplyTimeout);
    }
    return noAuth;
}

void Connection::parseRequest() {
    if (toRemote_.size() < kRequestFixedSize) return;
    const uint8_t* p = toRemote_.data();
    if (p[0] != kVersion) {
        terminate();
        return;
    }
    if (p[2] != 0) {
        replyAndClose(kRepGeneralFailure);
        return;
    }
    const uint8_t cmd = p[1];
    const uint8_t atyp = p[3];
    size_t need;
    size_t nameLen = 0;
    if (atyp == kAtypIPv4) {
        need = kRequestFixedSize + kIPv4Size + kPortSize;
    } else if (atyp == kAtypDomain) {
        if (toRemote_.size() < kDomainOffset) return;
        nameLen = p[kRequestFixedSize];
        if (nameLen == 0) {
            replyAndClose(kRepHostUnreachable);
            return;
        }
        need = kDomainOffset + nameLen + kPortSize;
    } else {
        replyAndClose(kRepAddressNotSupported);
        return;
    }
    if (toRemote_.size() < need) return;
    if (cmd != kCmdConnect) {
        replyAndClose(kRepCommandNotSupported);
        return;
    }

    std::memcpy(&portBe_, p + need - kPortSize, kPortSize);
    if (atyp == kAtypIPv4) {
        uint32_t ip;
        std::memcpy(&ip, p + kRequestFixedSize, kIPv4Size);
        toRemote_.consume(need);
        startConnect(ip);
        return;
    }
    std::string host(reinterpret_cast<const char*>(p + kDomainOffset), nameLen);
    toRemote_.consume(need);

    in_addr literal{};
    if (::inet_pton(AF_INET, host.c_str(), &literal) == 1) {
        startConnect(literal.s_addr);
        return;
    }

    state_ = State::Resolving;
    arm(kResolveTimeout);
    const int id = dns_.resolve(host, [this](bool ok, uint32_t ip) {
        dnsId_ = -1;
        onResolved(ok, ip);
    });

    if (id >= 0) {
        dnsId_ = id;
    } else if (state_ == State::Resolving) {
        replyAndClose(kRepHostUnreachable);
    }
}

void Connection::onResolved(bool ok, uint32_t ip) {
    if (closed_ || state_ != State::Resolving) return;
    if (ok) startConnect(ip);
    else replyAndClose(kRepHostUnreachable);
}

void Connection::startConnect(uint32_t ipNetworkOrder) {
    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0 || !setNonBlock(fd)) {
        if (fd >= 0) ::close(fd);
        replyAndClose(kRepGeneralFailure);
        return;
    }
    remote_.reset(fd);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = ipNetworkOrder;
    a.sin_port = portBe_;
    arm(kConnectTimeout);

    if (::connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0) {
        onConnected();
        return;
    }
    if (errno == EINPROGRESS || errno == EINTR || errno == EALREADY) {
        state_ = State::Connecting;
        return;
    }
    replyAndClose(replyFromErrno(errno));
}

void Connection::onConnectDone() {
    int err = 0;
    socklen_t len = sizeof err;
    if (::getsockopt(remote_.get(), SOL_SOCKET, SO_ERROR, &err, &len) < 0) err = errno;
    if (err == 0) onConnected();
    else replyAndClose(replyFromErrno(err));
}

void Connection::onConnected() {
    sockaddr_in a{};
    socklen_t len = sizeof a;
    ::getsockname(remote_.get(), reinterpret_cast<sockaddr*>(&a), &len);
    putReply(kRepSucceeded, &a);
    state_ = State::Relay;
    deadline_ = Clock::time_point::max();
    afterEvent();
}

void Connection::putReply(uint8_t rep, const sockaddr_in* bound) {
    uint8_t m[kReplySize] = {kVersion, rep, 0, kAtypIPv4, 0, 0, 0, 0, 0, 0};
    if (bound) {
        std::memcpy(m + kReplyAddrOffset, &bound->sin_addr, kIPv4Size);
        std::memcpy(m + kReplyPortOffset, &bound->sin_port, kPortSize);
    }
    toClient_.append(m, kReplySize);
}

void Connection::replyAndClose(uint8_t rep) {
    putReply(rep, nullptr);
    remote_.reset();
    if (dnsId_ >= 0) {
        dns_.cancel(dnsId_);
        dnsId_ = -1;
    }
    state_ = State::Closing;
    arm(kReplyTimeout);
}

void Connection::readClient() {
    if (state_ == State::Closing || toRemote_.space() == 0) return;
    ssize_t n = ::recv(client_.get(), toRemote_.writePtr(), toRemote_.space(), 0);
    if (n > 0) {
        toRemote_.commit(static_cast<size_t>(n));
        if (state_ == State::Greeting || state_ == State::Request) parseHandshake();
    } else if (n == 0) {
        clientEof_ = true;
        clientHangup_ = false;
        if (state_ == State::Greeting || state_ == State::Request) {
            if (toClient_.empty()) {
                terminate();
            } else {
                state_ = State::Closing;
                arm(kReplyTimeout);
            }
        }
    } else if (!retry(errno)) {
        terminate();
    }
}

void Connection::writeClient() {
    if (toClient_.empty()) return;
    ssize_t n = ::send(client_.get(), toClient_.data(), toClient_.size(), MSG_NOSIGNAL);
    if (n > 0) {
        toClient_.consume(static_cast<size_t>(n));
    } else if (!retry(errno)) {
        terminate();
    }
}

void Connection::readRemote() {
    if (toClient_.space() == 0) return;
    ssize_t n = ::recv(remote_.get(), toClient_.writePtr(), toClient_.space(), 0);
    if (n > 0) {
        toClient_.commit(static_cast<size_t>(n));
    } else if (n == 0) {
        remoteEof_ = true;
        remoteHangup_ = false;
    } else if (!retry(errno)) {
        terminate();
    }
}

void Connection::writeRemote() {
    if (toRemote_.empty()) return;
    ssize_t n = ::send(remote_.get(), toRemote_.data(), toRemote_.size(), MSG_NOSIGNAL);
    if (n > 0) {
        toRemote_.consume(static_cast<size_t>(n));
    } else if (!retry(errno)) {
        terminate();
    }
}

void Connection::afterEvent() {
    if (closed_) return;
    if (state_ == State::Closing) {
        if (toClient_.empty()) terminate();
        return;
    }
    if (state_ != State::Relay) return;
    if (clientEof_ && toRemote_.empty() && !remoteWrShut_) {
        if (::shutdown(remote_.get(), SHUT_WR) < 0 && errno != ENOTCONN) {
            terminate();
            return;
        }
        remoteWrShut_ = true;
    }
    if (remoteEof_ && toClient_.empty() && !clientWrShut_) {
        if (::shutdown(client_.get(), SHUT_WR) < 0 && errno != ENOTCONN) {
            terminate();
            return;
        }
        clientWrShut_ = true;
    }
    if (remoteWrShut_ && clientWrShut_) terminate();
}