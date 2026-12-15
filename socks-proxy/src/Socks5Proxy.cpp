#include "Socks5Proxy.h"

#include <fcntl.h>
#include <netinet/in.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <stdexcept>

namespace {

constexpr rlim_t kFdCap = 1u << 16;
constexpr rlim_t kFdReserve = 32;
constexpr int kBacklog = 128;
constexpr rlim_t kFdsPerConnection = 2;
constexpr int kDrainMs = 5000;
constexpr int kAcceptRetryMs = 200;
constexpr long long kPollMsCap = 1LL << 30;
constexpr size_t kMaxAcceptPerIter = 64;

volatile std::sig_atomic_t g_stop = 0;

void onStopSignal(int) { g_stop = 1; }

void installStopHandlers() {
    struct sigaction sa{};
    sa.sa_handler = onStopSignal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    ::sigaction(SIGINT, &sa, nullptr);
    ::sigaction(SIGTERM, &sa, nullptr);
}

bool setNonBlock(int fd) {
    int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags < 0) return false;
    return ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

size_t connectionLimit() {
    rlimit rl{};
    if (::getrlimit(RLIMIT_NOFILE, &rl) == 0) {
        rl.rlim_cur = rl.rlim_max;
        ::setrlimit(RLIMIT_NOFILE, &rl);
        ::getrlimit(RLIMIT_NOFILE, &rl);
    }
    rlim_t fds = rl.rlim_cur == RLIM_INFINITY || rl.rlim_cur > kFdCap ? kFdCap : rl.rlim_cur;
    return fds > kFdReserve * kFdsPerConnection
               ? static_cast<size_t>((fds - kFdReserve) / kFdsPerConnection)
               : 1;
}

long long remainingMs(Socks5Proxy::Clock::time_point deadline, Socks5Proxy::Clock::time_point now) {
    if (deadline == Socks5Proxy::Clock::time_point::max()) return -1;
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
    return ms < 0 ? 0 : ms + 1;
}

} 

Socks5Proxy::Socks5Proxy(uint16_t port, const std::string& dnsServer)
    : dns_(dnsServer), maxConns_(connectionLimit()) {
    ::signal(SIGPIPE, SIG_IGN);
    installStopHandlers();

    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0 || !setNonBlock(fd)) {
        if (fd >= 0) ::close(fd);
        throw std::runtime_error("cannot create listen socket");
    }
    listen_.reset(fd);
    int reuse = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof reuse);

    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    a.sin_port = htons(port);
    if (::bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) < 0 ||
        ::listen(fd, kBacklog) < 0) {
        throw std::runtime_error("cannot bind/listen on given port");
    }
    std::fprintf(stderr, "listening on port %u, max connections %zu\n",
                 static_cast<unsigned>(port), maxConns_);
}

void Socks5Proxy::run() {
    bool stopping = false;
    while (true) {
        const auto now = Clock::now();
        if (!stopping && g_stop != 0) {
            stopping = true;
            stopDeadline_ = now + std::chrono::milliseconds(kDrainMs);
            std::fprintf(stderr, "draining %zu connection(s)\n", conns_.size());
        }
        if (stopping && (conns_.empty() || now >= stopDeadline_)) break;

        buildPollSet(!stopping, now);
        const int rc = ::poll(pfds_.data(), pfds_.size(), pollTimeoutMs(Clock::now()));
        if (rc < 0) {
            if (errno == EINTR) continue;
            throw std::runtime_error("poll failed");
        }
        dispatch();
        dns_.expireOld();
        maintainConnections(Clock::now());
    }
    std::fprintf(stderr, "stopped\n");
}

void Socks5Proxy::buildPollSet(bool acceptNew, Clock::time_point now) {
    pfds_.clear();
    entries_.clear();
    nextConnDeadline_ = Clock::time_point::max();
    if (acceptPaused_ && now >= acceptRetryAt_) {
        acceptPaused_ = false;
        acceptRetryAt_ = Clock::time_point::max();
    }

    auto add = [&](int fd, short ev, Kind kind, Connection* c) {
        pfds_.push_back({ev ? fd : -1, ev, 0});
        entries_.push_back({kind, c});
    };

    const bool canAccept = acceptNew && !acceptPaused_ && conns_.size() < maxConns_;
    add(listen_.get(), canAccept ? POLLIN : 0, Kind::Listen, nullptr);
    add(dns_.fd(), POLLIN, Kind::Dns, nullptr);
    for (auto& c : conns_) {
        if (c->deadline() < nextConnDeadline_) nextConnDeadline_ = c->deadline();
        add(c->clientFd(), c->clientEvents(), Kind::Client, c.get());
        if (c->remoteFd() >= 0) add(c->remoteFd(), c->remoteEvents(), Kind::Remote, c.get());
    }
}

int Socks5Proxy::pollTimeoutMs(Clock::time_point now) const {
    long long ms = remainingMs(stopDeadline_, now);
    const long long retryLeft = remainingMs(acceptRetryAt_, now);
    if (retryLeft >= 0) ms = ms < 0 ? retryLeft : std::min(ms, retryLeft);
    const int dnsMs = dns_.timeoutMs();
    if (dnsMs >= 0) ms = ms < 0 ? dnsMs : std::min(ms, static_cast<long long>(dnsMs));
    const long long connLeft = remainingMs(nextConnDeadline_, now);
    if (connLeft >= 0) ms = ms < 0 ? connLeft : std::min(ms, connLeft);
    return ms < 0 ? -1 : static_cast<int>(std::min(ms, kPollMsCap));
}

void Socks5Proxy::dispatch() {
    for (size_t i = 0; i < pfds_.size(); i++) {
        short re = pfds_[i].revents;
        if (!re) continue;
        Connection* c = entries_[i].conn;
        switch (entries_[i].kind) {
            case Kind::Listen: if (re & POLLIN) acceptClient(); break;
            case Kind::Dns: if (re & POLLIN) dns_.onReadable(); break;
            case Kind::Client: c->onClientEvent(re); break;
            case Kind::Remote: c->onRemoteEvent(pfds_[i].fd, re); break;
        }
    }
}

void Socks5Proxy::acceptClient() {
    size_t attempts = 0;
    while (attempts < kMaxAcceptPerIter && conns_.size() < maxConns_) {
        ++attempts;
        int fd = ::accept(listen_.get(), nullptr, nullptr);
        if (fd < 0) {
            if (errno == EINTR) continue;
            if (errno == EMFILE || errno == ENFILE) {
                acceptPaused_ = true;
                acceptRetryAt_ = Clock::now() + std::chrono::milliseconds(kAcceptRetryMs);
            }
            return;
        }
        if (!setNonBlock(fd)) {
            ::close(fd);
            continue;
        }
        conns_.push_back(std::make_unique<Connection>(UniqueFd(fd), dns_));
    }
}

void Socks5Proxy::maintainConnections(Clock::time_point now) {
    const size_t before = conns_.size();
    for (size_t i = 0; i < conns_.size();) {
        if (conns_[i]->expired(now)) conns_[i]->expire();
        if (conns_[i]->closed()) {
            conns_[i] = std::move(conns_.back());
            conns_.pop_back();
        } else {
            ++i;
        }
    }
    if (conns_.size() != before) {
        acceptPaused_ = false;
        acceptRetryAt_ = Clock::time_point::max();
    }
}