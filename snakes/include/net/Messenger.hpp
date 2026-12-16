#pragma once
#include <map>
#include <optional>
#include <string>
#include <vector>
#include "common/Clock.hpp"
#include "common/Constants.hpp"
#include "common/Endpoint.hpp"
#include "net/UdpSocket.hpp"
#include "snakes.pb.h"

class Messenger {
public:
    struct Incoming {
        Endpoint from;
        snakes::v2::GameMessage msg;
        std::optional<snakes::v2::GameMessage> acked;
    };

    Messenger();

    int fd() const { return socket_.fd(); }
    Endpoint localEndpoint() const { return socket_.localEndpoint(); }
    void setGameName(const std::string& name) { gameName_ = name; }
    void setSelfId(int id) { selfId_ = id; }

    int64_t send(const Endpoint& to, snakes::v2::GameMessage msg, int receiverId = 0);
    void announce(snakes::v2::GameMessage msg);

    std::optional<Incoming> receive();
    void accept(const Incoming& in, int receiverId = 0);
    void reject(const Incoming& in, const std::string& text);

    void watch(const Endpoint& peer, int peerId);
    void unwatch(const Endpoint& peer);
    void retarget(const Endpoint& from, const Endpoint& to, int newPeerId);
    std::vector<Endpoint> tick(Millis now);

    bool isPending(int64_t seq) const { return pending_.count(seq) > 0 || deferred_.count(seq) > 0; }
    void cancel(int64_t seq);
    bool canRemember(const Endpoint& from) const {
        return windows_.count(from) > 0 || windows_.size() < Protocol::kMaxKnownEndpoints;
    }

private:
    struct Pending {
        Endpoint to;
        snakes::v2::GameMessage msg;
        Millis firstSent;
        Millis lastSent;
    };
    struct Link {
        int peerId;
        Millis lastRecv;
        Millis lastSent;
    };
    struct Window {
        int64_t high = 0;
        Millis lastUsed = 0;
        std::map<int64_t, std::string> replies;
        int64_t low() const { return high >= Protocol::kDedupWindow ? high - Protocol::kDedupWindow + 1 : 0; }
        void advance(int64_t seq);
    };

    static bool needsAck(const snakes::v2::GameMessage& m);
    static bool hasPayload(const snakes::v2::GameMessage& m);
    static bool replaceable(const snakes::v2::GameMessage& m);
    static bool sameKind(const snakes::v2::GameMessage& a, const snakes::v2::GameMessage& b);
    void finalize(snakes::v2::GameMessage& msg, int receiverId) const;
    int peerIdFor(const Endpoint& peer) const;
    void transmit(const Endpoint& to, const snakes::v2::GameMessage& msg);
    bool track(const Endpoint& to, const snakes::v2::GameMessage& msg);
    void sendDeferred(const Endpoint& to);
    void remember(const Incoming& in, const snakes::v2::GameMessage& reply);
    Window* windowFor(const Endpoint& from, bool create);

    UdpSocket socket_;
    std::string gameName_;
    int selfId_ = 0;
    int64_t nextSeq_ = 0;
    std::map<int64_t, Pending> pending_;
    std::map<int64_t, Pending> deferred_;
    std::map<Endpoint, Link> links_;
    std::map<Endpoint, Window> windows_;
    std::map<Endpoint, int64_t> lastSentSeq_;
};
