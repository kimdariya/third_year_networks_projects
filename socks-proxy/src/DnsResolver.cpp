#include "DnsResolver.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstring>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace {

constexpr long kMaxResponse = 512;
constexpr long kMaxName = 253;
constexpr long kMaxLabel = 63;
constexpr int kMaxAttempts = 3;
constexpr int kAttemptTimeoutMs = 2000;
constexpr int kMaxCnameHops = 16;
constexpr int kIdSpace = 1 << 16;
constexpr int kNoPendingQuery = -1;

constexpr size_t kMaxCacheEntries = 4096;
constexpr long kMaxCacheTtlSec = 300;

constexpr uint16_t kDnsPort = 53;
constexpr uint16_t kTypeA = 1;
constexpr uint16_t kTypeCNAME = 5;
constexpr uint16_t kClassIn = 1;
constexpr uint16_t kQueryFlags = 0x0100;

constexpr size_t kHeaderSize = 12;
constexpr size_t kFlagsOffset = 2;
constexpr size_t kRcodeOffset = 3;
constexpr size_t kQdCountOffset = 4;
constexpr size_t kAnCountOffset = 6;
constexpr uint8_t kResponseFlag = 0x80;
constexpr uint8_t kTruncatedFlag = 0x02;
constexpr uint8_t kRcodeMask = 0x0F;

constexpr size_t kQuestionFixedSize = 4;
constexpr size_t kAnswerFixedSize = 10;
constexpr size_t kTtlOffset = 4;
constexpr size_t kRdLengthOffset = 8;
constexpr size_t kIPv4Size = 4;
constexpr uint8_t kPointerMask = 0xC0;

enum class AnswerStatus { Ok, Error, Ignore };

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
        if (colon == std::string::npos) {
            throw std::invalid_argument("DNS server must be in IPv4:port format");
        }
        std::string ipStr = dnsServer.substr(0, colon);
        in_addr addr{};
        if (inet_pton(AF_INET, ipStr.c_str(), &addr) != 1) {
            throw std::invalid_argument("invalid DNS server address");
        }
        a.sin_addr = addr;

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

bool readName(const uint8_t* r, long n, long& p, std::string& out,
              bool* incomplete = nullptr) {
    if (incomplete) *incomplete = false;
    out.clear();
    long cur = p;
    bool jumped = false;
    int jumps = 0;

    while (true) {
        if (cur < 0 || cur >= n) {
            if (incomplete && cur >= n) *incomplete = true;
            return false;
        }
        const uint8_t len = r[cur];
        if (len == 0) {
            if (!jumped) p = cur + 1;
            return true;
        }
        if ((len & kPointerMask) == kPointerMask) {
            if (cur + 1 >= n) {
                if (incomplete) *incomplete = true;
                return false;
            }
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
        if (label > kMaxLabel) return false;
        if (cur + 1 + label > n) {
            if (incomplete) *incomplete = true;
            return false;
        }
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

AnswerStatus parseAnswer(const uint8_t* r, long n, const std::string& host,
                         uint32_t& ip, long& ttl) {
    const long header = static_cast<long>(kHeaderSize);
    if (n < header) return AnswerStatus::Ignore;
    if (!(r[kFlagsOffset] & kResponseFlag)) return AnswerStatus::Ignore;

    long afterQ = header;
    if (!matchesQuestion(r, n, host, afterQ)) return AnswerStatus::Ignore;

    const uint8_t rcode = r[kRcodeOffset] & kRcodeMask;
    if (rcode != 0) return AnswerStatus::Error;

    const int anCount = get16(r, kAnCountOffset);
    const bool isTruncated = (r[kFlagsOffset] & kTruncatedFlag) != 0;
    struct ResourceRecord {
        std::string owner;
        uint16_t type;
        long ttl;
        uint32_t ip;
        std::string cname;
    };
    std::vector<ResourceRecord> records;

    long p = afterQ;
    for (int i = 0; i < anCount; i++) {
        std::string rrName;
        bool incomplete = false;
        if (!readName(r, n, p, rrName, &incomplete)) {
            if (isTruncated && incomplete) break;
            return AnswerStatus::Error;
        }
        if (p + static_cast<long>(kAnswerFixedSize) > n) {
            if (isTruncated) break;
            return AnswerStatus::Error;
        }
        const uint16_t type = get16(r, static_cast<size_t>(p));
        const uint16_t rrClass = get16(r, static_cast<size_t>(p + 2));
        const long rdLen = get16(r, static_cast<size_t>(p + static_cast<long>(kRdLengthOffset)));
        const long rdata = p + static_cast<long>(kAnswerFixedSize);
        if (rdata + rdLen > n) {
            if (isTruncated) break;
            return AnswerStatus::Error;
        }

        const long rrTtl =
            static_cast<long>(get32(r, static_cast<size_t>(p + static_cast<long>(kTtlOffset))));
        if (rrClass == kClassIn && type == kTypeA && rdLen == static_cast<long>(kIPv4Size)) {
            uint32_t rrIp = 0;
            std::memcpy(&rrIp, r + rdata, kIPv4Size);
            records.push_back({std::move(rrName), type, rrTtl, rrIp, {}});
        } else if (rrClass == kClassIn && type == kTypeCNAME) {
            long cnameOff = rdata;
            std::string cname;
            if (!readName(r, rdata + rdLen, cnameOff, cname) ||
                cnameOff != rdata + rdLen || cname.empty()) {
                return AnswerStatus::Error;
            }
            for (const ResourceRecord& existing : records) {
                if (existing.type == kTypeCNAME && existing.owner == rrName &&
                    existing.cname != cname) {
                    return AnswerStatus::Error;
                }
            }
            records.push_back({std::move(rrName), type, rrTtl, 0, std::move(cname)});
        }
        p = rdata + rdLen;
    }

    std::string target = host;
    long minTtl = -1;
    for (int hop = 0; hop <= kMaxCnameHops; hop++) {
        bool hasIp = false;
        uint32_t foundIp = 0;
        bool hasCname = false;
        std::string nextTarget;
        long cnameTtl = -1;
        for (const ResourceRecord& record : records) {
            if (record.owner != target) continue;
            if (record.type == kTypeA && !hasIp) {
                foundIp = record.ip;
                hasIp = true;
                minTtl = (minTtl < 0) ? record.ttl : std::min(minTtl, record.ttl);
            } else if (record.type == kTypeCNAME) {
                hasCname = true;
                nextTarget = record.cname;
                cnameTtl = (cnameTtl < 0) ? record.ttl : std::min(cnameTtl, record.ttl);
            }
        }
        if (hasIp) {
            ip = foundIp;
            ttl = minTtl;
            return AnswerStatus::Ok;
        }
        if (!hasCname) break;
        minTtl = (minTtl < 0) ? cnameTtl : std::min(minTtl, cnameTtl);
        target = std::move(nextTarget);
    }
    return AnswerStatus::Error;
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

bool DnsResolver::sendQuery(Pending& p) {
    ssize_t sent = -1;
    do {
        sent = ::sendto(sock_.get(), p.query.data(), p.query.size(), 0,
                        reinterpret_cast<const sockaddr*>(&server_), sizeof server_);
    } while (sent < 0 && errno == EINTR);
    p.sentAt = Clock::now();
    return sent == static_cast<ssize_t>(p.query.size());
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
    p.attempts = 1;

    if (!sendQuery(p)) {
        p.cb(false, 0);
        return kNoPendingQuery;
    }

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
    const AnswerStatus st = parseAnswer(r, n, host, ip, ttl);
    if (st == AnswerStatus::Ignore) return;

    Callback cb = std::move(it->second.cb);
    pending_.erase(it);
    if (st == AnswerStatus::Ok) {
        remember(host, ip, ttl);
        cb(true, ip);
    } else {
        cb(false, 0);
    }
}

void DnsResolver::expireOld() {
    if (pending_.empty()) return;
    const auto now = Clock::now();
    const auto attemptTimeout = std::chrono::milliseconds(kAttemptTimeoutMs);
    std::vector<Callback> failed;

    for (auto it = pending_.begin(); it != pending_.end();) {
        Pending& p = it->second;
        if (now - p.sentAt >= attemptTimeout) {
            if (p.attempts < kMaxAttempts) {
                p.attempts++;
                if (!sendQuery(p)) {
                    failed.push_back(std::move(p.cb));
                    it = pending_.erase(it);
                    continue;
                }
                ++it;
            } else {
                failed.push_back(std::move(p.cb));
                it = pending_.erase(it);
            }
        } else {
            ++it;
        }
    }
    for (auto& cb : failed) cb(false, 0);
}

int DnsResolver::timeoutMs() const {
    if (pending_.empty()) return -1;
    const auto now = Clock::now();
    const auto attemptTimeout = std::chrono::milliseconds(kAttemptTimeoutMs);
    auto nearest = Clock::time_point::max();
    for (const auto& kv : pending_) {
        nearest = std::min(nearest, kv.second.sentAt + attemptTimeout);
    }
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(nearest - now).count();
    return ms < 0 ? 0 : static_cast<int>(ms) + 1;
}