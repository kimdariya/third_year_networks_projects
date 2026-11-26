#include "DnsResolver.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace {

constexpr long kMaxResponse = 512;
constexpr long kMaxName = 253;
constexpr long kMaxLabel = 63;
constexpr int kMaxAttempts = 3;
constexpr int kRetransmitMs = 2000;
constexpr int kTimeoutMs = 6500;
constexpr int kIdSpace = 1 << 16;
constexpr int kNoPendingQuery = -1;

constexpr size_t kMaxCacheEntries = 4096;
constexpr long kMaxCacheTtlSec = 300;

constexpr uint16_t kDnsPort = 53;
constexpr uint16_t kTypeA = 1;
constexpr uint16_t kClassIn = 1;
constexpr uint16_t kQueryFlags = 0x0100;

constexpr size_t kHeaderSize = 12;
constexpr size_t kFlagsOffset = 2;
constexpr size_t kRcodeOffset = 3;
constexpr size_t kQdCountOffset = 4;
constexpr size_t kAnCountOffset = 6;
constexpr uint8_t kResponseFlag = 0x80;
constexpr uint8_t kRcodeMask = 0x0F;

constexpr size_t kQuestionFixedSize = 4;
constexpr size_t kAnswerFixedSize = 10;
constexpr size_t kTtlOffset = 4;
constexpr size_t kRdLengthOffset = 8;
constexpr size_t kIPv4Size = 4;
constexpr uint8_t kPointerMask = 0xC0;

std::string canonical(const std::string& host) {
    std::string out;
    out.reserve(host.size());
    size_t end = host.size();
    if (end > 0 && host[end - 1] == '.') --end;
    for (size_t i = 0; i < end; i++) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(host[i]))));
    }
    return out;
}

void put16(std::vector<uint8_t>& v, uint16_t x) {
    v.push_back(static_cast<uint8_t>(x >> 8));
    v.push_back(static_cast<uint8_t>(x & 0xFF));
}

uint16_t get16(const uint8_t* r, size_t off) {
    return static_cast<uint16_t>((r[off] << 8) | r[off + 1]);
}

uint32_t get32(const uint8_t* r, size_t off) {
    return (static_cast<uint32_t>(get16(r, off)) << 16) | get16(r, off + 2);
}

bool setNonBlock(int fd) {
    int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags < 0) return false;
    return ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

sockaddr_in loadNameserver(const std::string& dnsServer) {
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(kDnsPort);

    if (!dnsServer.empty()) {
        size_t colon = dnsServer.find(':');
        std::string ipStr = (colon == std::string::npos) ? dnsServer : dnsServer.substr(0, colon);
        in_addr addr{};
        if (inet_pton(AF_INET, ipStr.c_str(), &addr) != 1) {
            throw std::invalid_argument("invalid DNS server address");
        }
        a.sin_addr = addr;
        if (colon != std::string::npos) {
            std::string portStr = dnsServer.substr(colon + 1);
            if (portStr.empty()) {
                throw std::invalid_argument("invalid DNS server port");
            }
            for (unsigned char ch : portStr) {
                if (!std::isdigit(ch)) {
                    throw std::invalid_argument("invalid DNS server port");
                }
            }
            try {
                int port = std::stoi(portStr);
                if (port <= 0 || port > 65535) {
                    throw std::invalid_argument("invalid DNS server port");
                }
                a.sin_port = htons(static_cast<uint16_t>(port));
            } catch (const std::exception&) {
                throw std::invalid_argument("invalid DNS server port");
            }
        }
        return a;
    }

    std::ifstream f("/etc/resolv.conf");
    std::string line;
    while (std::getline(f, line)) {
        std::istringstream s(line);
        std::string key, val;
        s >> key >> val;
        in_addr addr{};
        if (key == "nameserver" && inet_pton(AF_INET, val.c_str(), &addr) == 1) {
            a.sin_addr = addr;
            return a;
        }
    }
    throw std::runtime_error("no IPv4 nameserver found in /etc/resolv.conf");
}

bool buildQuery(uint16_t id, const std::string& host, std::vector<uint8_t>& q) {
    if (host.empty() || host.size() > static_cast<size_t>(kMaxName)) return false;
    q.clear();
    put16(q, id);
    put16(q, kQueryFlags);
    put16(q, 1);
    put16(q, 0);
    put16(q, 0);
    put16(q, 0);
    size_t i = 0;
    while (i < host.size()) {
        size_t j = host.find('.', i);
        if (j == std::string::npos) j = host.size();
        const size_t len = j - i;
        if (len == 0 || len > static_cast<size_t>(kMaxLabel)) return false;
        q.push_back(static_cast<uint8_t>(len));
        q.insert(q.end(), host.begin() + static_cast<std::ptrdiff_t>(i),
                 host.begin() + static_cast<std::ptrdiff_t>(j));
        i = j + 1;
    }
    q.push_back(0);
    put16(q, kTypeA);
    put16(q, kClassIn);
    return q.size() <= static_cast<size_t>(kMaxResponse);
}

bool readName(const uint8_t* r, long n, long& p, std::string& out) {
    out.clear();
    long cur = p;
    bool jumped = false;
    int jumps = 0;

    while (true) {
        if (cur < 0 || cur >= n) return false;
        const uint8_t len = r[cur];
        if (len == 0) {
            if (!jumped) p = cur + 1;
            return true;
        }
        if ((len & kPointerMask) == kPointerMask) {
            if (cur + 1 >= n) return false;
            const long offset = ((static_cast<long>(len & ~kPointerMask) << 8) | r[cur + 1]);
            if (offset >= cur || ++jumps > 16) return false;
            if (!jumped) {
                p = cur + 2;
                jumped = true;
            }
            cur = offset;
            continue;
        }
        if ((len & kPointerMask) != 0) return false;
        const long label = static_cast<long>(len);
        if (label > kMaxLabel || cur + 1 + label > n) return false;
        if (!out.empty()) out.push_back('.');
        for (long i = 0; i < label; i++) {
            out.push_back(static_cast<char>(std::tolower(r[cur + 1 + i])));
        }
        cur += 1 + label;
    }
}

bool matchesQuestion(const uint8_t* r, long n, const std::string& host, long& p) {
    if (get16(r, kQdCountOffset) != 1) return false;
    p = static_cast<long>(kHeaderSize);
    std::string name;
    if (!readName(r, n, p, name)) return false;
    if (p + static_cast<long>(kQuestionFixedSize) > n) return false;
    if (name != host) return false;
    const uint16_t qtype = get16(r, static_cast<size_t>(p));
    const uint16_t qclass = get16(r, static_cast<size_t>(p) + 2);
    p += static_cast<long>(kQuestionFixedSize);
    return qtype == kTypeA && qclass == kClassIn;
}

bool parseAnswer(const uint8_t* r, long n, const std::string& host, uint32_t& ip, long& ttl) {
    const long header = static_cast<long>(kHeaderSize);
    if (n < header) return false;
    if (!(r[kFlagsOffset] & kResponseFlag) || (r[kRcodeOffset] & kRcodeMask) != 0) return false;

    long p = header;
    if (!matchesQuestion(r, n, host, p)) return false;

    const int anCount = get16(r, kAnCountOffset);
    for (int i = 0; i < anCount; i++) {
        std::string rrName;
        if (!readName(r, n, p, rrName)) return false;
        if (p + static_cast<long>(kAnswerFixedSize) > n) return false;
        const uint16_t type = get16(r, static_cast<size_t>(p));
        const uint16_t rrClass = get16(r, static_cast<size_t>(p + 2));
        const long rdLen = get16(r, static_cast<size_t>(p + static_cast<long>(kRdLengthOffset)));
        const long rdata = p + static_cast<long>(kAnswerFixedSize);
        if (rdata + rdLen > n) return false;

        if (rrName == host && type == kTypeA && rrClass == kClassIn &&
            rdLen == static_cast<long>(kIPv4Size)) {
            std::memcpy(&ip, r + rdata, kIPv4Size);
            ttl = static_cast<long>(get32(r, static_cast<size_t>(p + static_cast<long>(kTtlOffset))));
            return true;
        }
        p = rdata + rdLen;
    }
    return false;
}

}

DnsResolver::DnsResolver(const std::string& dnsServer) : server_(loadNameserver(dnsServer)) {
    int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0 || !setNonBlock(fd)) {
        if (fd >= 0) ::close(fd);
        throw std::runtime_error("cannot create DNS socket");
    }
    sock_.reset(fd);
}

void DnsResolver::sendQuery(Pending& p) {
    ::sendto(sock_.get(), p.query.data(), p.query.size(), 0,
             reinterpret_cast<const sockaddr*>(&server_), sizeof server_);
    p.sentAt = Clock::now();
}

int DnsResolver::resolve(const std::string& host, Callback cb) {
    const std::string name = canonical(host);
    const auto hit = cache_.find(name);
    if (hit != cache_.end()) {
        if (hit->second.expires > Clock::now()) {
            cb(true, hit->second.ip);
            return kNoPendingQuery;
        }
        cache_.erase(hit);
    }

    uint16_t id = 0;
    bool found = false;
    for (int i = 0; i < kIdSpace && !found; i++) {
        id = nextId_++;
        found = pending_.find(id) == pending_.end();
    }
    if (!found) return kNoPendingQuery;

    std::vector<uint8_t> q;
    if (!buildQuery(id, name, q)) return kNoPendingQuery;

    Pending p;
    p.cb = std::move(cb);
    p.query = std::move(q);
    p.host = name;
    p.deadline = Clock::now() + std::chrono::milliseconds(kTimeoutMs);
    p.attempts = 1;

    sendQuery(p);
    pending_[id] = std::move(p);
    return id;
}

void DnsResolver::remember(const std::string& host, uint32_t ip, long ttl) {
    if (ttl <= 0) return;
    if (cache_.size() >= kMaxCacheEntries) cache_.clear();
    const long secs = std::min(ttl, kMaxCacheTtlSec);
    cache_[host] = CacheEntry{ip, Clock::now() + std::chrono::seconds(secs)};
}

void DnsResolver::cancel(int id) {
    pending_.erase(static_cast<uint16_t>(id));
}

void DnsResolver::onReadable() {
    uint8_t r[kMaxResponse];
    sockaddr_in from{};
    socklen_t fromLen = sizeof from;
    ssize_t n = ::recvfrom(sock_.get(), r, sizeof r, 0, reinterpret_cast<sockaddr*>(&from), &fromLen);
    if (n < static_cast<ssize_t>(kHeaderSize)) return;
    if (from.sin_addr.s_addr != server_.sin_addr.s_addr ||
        from.sin_port != server_.sin_port) {
        return;
    }
    const uint16_t id = get16(r, 0);
    auto it = pending_.find(id);
    if (it == pending_.end()) return;
    const std::string host = it->second.host;
    uint32_t ip = 0;
    long ttl = 0;
    if (!parseAnswer(r, n, host, ip, ttl)) return;
    Callback cb = std::move(it->second.cb);
    pending_.erase(it);
    remember(host, ip, ttl);
    cb(true, ip);
}

void DnsResolver::expireOld() {
    if (pending_.empty()) return;
    const auto now = Clock::now();
    std::vector<Callback> expired;
    for (auto it = pending_.begin(); it != pending_.end();) {
        Pending& p = it->second;
        if (p.deadline <= now) {
            expired.push_back(std::move(p.cb));
            it = pending_.erase(it);
        } else if (p.attempts < kMaxAttempts &&
                   now - p.sentAt >= std::chrono::milliseconds(kRetransmitMs)) {
            p.attempts++;
            sendQuery(p);
            ++it;
        } else {
            ++it;
        }
    }
    for (auto& cb : expired) cb(false, 0);
}

int DnsResolver::timeoutMs() const {
    if (pending_.empty()) return -1;
    const auto now = Clock::now();
    auto nearest = Clock::time_point::max();
    for (const auto& kv : pending_) {
        const Pending& p = kv.second;
        nearest = std::min(nearest, p.deadline);
        if (p.attempts < kMaxAttempts) {
            const auto retrans = p.sentAt + std::chrono::milliseconds(kRetransmitMs);
            nearest = std::min(nearest, retrans);
        }
    }
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(nearest - now).count();
    return ms < 0 ? 0 : static_cast<int>(ms) + 1;
}