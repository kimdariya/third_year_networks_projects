#include "net/Messenger.hpp"
#include <algorithm>
#include <stdexcept>
#include "common/Constants.hpp"
#include "common/Logger.hpp"

void Messenger::Window::advance(int64_t seq) {
    if (seq > high) high = seq;
    const int64_t minKeep = low();
    for (auto it = replies.begin(); it != replies.end();) {
        if (it->first < minKeep) it = replies.erase(it);
        else ++it;
    }
}

Messenger::Messenger() {
    socket_.bindAny(0, false);
}

bool Messenger::needsAck(const snakes::v2::GameMessage& m) {
    return !m.has_ack() && !m.has_announcement() && !m.has_discover();
}

bool Messenger::hasPayload(const snakes::v2::GameMessage& m) {
    return m.has_ping() || m.has_steer() || m.has_ack() || m.has_state() ||
           m.has_announcement() || m.has_join() || m.has_error() ||
           m.has_node_role_change() || m.has_discover() ||
           m.has_player_status_change() || m.has_leave();
}

bool Messenger::replaceable(const snakes::v2::GameMessage& m) {
    return m.has_steer() || m.has_state();
}

bool Messenger::sameKind(const snakes::v2::GameMessage& a, const snakes::v2::GameMessage& b) {
    return (a.has_steer() && b.has_steer()) || (a.has_state() && b.has_state());
}

void Messenger::finalize(snakes::v2::GameMessage& msg, int receiverId) const {
    msg.set_protocol_version(Protocol::kVersion);
    if (!gameName_.empty() && !msg.has_discover() && !msg.has_announcement() && !msg.has_game_name()) {
        msg.set_game_name(gameName_);
    }
    if (selfId_ > 0 && !msg.has_join() && !msg.has_sender_id()) {
        msg.set_sender_id(selfId_);
    }
    if (receiverId > 0 && !msg.has_receiver_id()) {
        msg.set_receiver_id(receiverId);
    }
}

int Messenger::peerIdFor(const Endpoint& peer) const {
    auto it = links_.find(peer);
    return it != links_.end() ? it->second.peerId : 0;
}

void Messenger::transmit(const Endpoint& to, const snakes::v2::GameMessage& msg) {
    std::string bytes;
    if (!msg.SerializeToString(&bytes)) {
        Logger::instance().error("Failed to serialize GameMessage");
        return;
    }
    if (bytes.size() > Protocol::kMaxDatagramBytes) {
        const std::string limitStr = std::to_string(Protocol::kMaxDatagramBytes);
        Logger::instance().error("Outgoing datagram exceeds " + limitStr + " bytes (" +
                                 std::to_string(bytes.size()) + ")");
        throw std::runtime_error("Outgoing message exceeds " + limitStr + " bytes limit");
    }
    if (!socket_.sendTo(to, bytes)) {
        Logger::instance().warn("Failed to send UDP datagram to " + to.toString());
        return;
    }
    auto it = links_.find(to);
    if (it != links_.end() && !msg.has_ack()) {
        it->second.lastSent = Clock::now();
    }
}

void Messenger::track(const Endpoint& to, const snakes::v2::GameMessage& msg) {
    if (!needsAck(msg)) return;
    auto seqIt = lastSentSeq_.find(to);
    if (seqIt == lastSentSeq_.end() || msg.msg_seq() > seqIt->second) {
        lastSentSeq_[to] = msg.msg_seq();
    }

    size_t pendingToPeer = 0;
    for (auto it = pending_.begin(); it != pending_.end(); ++it) {
        if (it->second.to == to) {
            ++pendingToPeer;
            if (replaceable(msg) && sameKind(it->second.msg, msg)) {
                const Millis now = Clock::now();
                const Millis firstSent = it->second.firstSent;
                pending_.erase(it);
                pending_[msg.msg_seq()] = Pending{to, msg, firstSent, now};
                return;
            }
        }
    }
    if (pendingToPeer >= Protocol::kMaxPendingPerPeer && msg.has_ping()) {
        Logger::instance().warn("Pending queue full for peer " + to.toString());
        return;
    }

    const Millis now = Clock::now();
    pending_[msg.msg_seq()] = Pending{to, msg, now, now};
}

int64_t Messenger::send(const Endpoint& to, snakes::v2::GameMessage msg, int receiverId) {
    if (!to.valid()) return -1;
    if (nextSeq_ == INT64_MAX) {
        throw std::runtime_error("Message sequence number exhausted");
    }
    const int64_t seq = nextSeq_++;
    msg.set_msg_seq(seq);
    finalize(msg, receiverId);
    transmit(to, msg);
    track(to, msg);
    return seq;
}

void Messenger::announce(snakes::v2::GameMessage msg) {
    if (nextSeq_ == INT64_MAX) {
        throw std::runtime_error("Message sequence number exhausted");
    }
    msg.set_msg_seq(nextSeq_++);
    finalize(msg, 0);
    std::string bytes;
    if (!msg.SerializeToString(&bytes)) {
        Logger::instance().error("Failed to serialize announcement");
        return;
    }
    if (bytes.size() > Protocol::kMaxDatagramBytes) {
        const std::string limitStr = std::to_string(Protocol::kMaxDatagramBytes);
        Logger::instance().error("Announcement exceeds " + limitStr + " bytes (" +
                                 std::to_string(bytes.size()) + ")");
        throw std::runtime_error("Announcement exceeds " + limitStr + " bytes limit");
    }
    socket_.sendToGroup(Protocol::kMulticastGroup, Protocol::kMulticastPort, bytes);
}

Messenger::Window* Messenger::windowFor(const Endpoint& from, bool create) {
    auto it = windows_.find(from);
    if (it != windows_.end()) return &it->second;
    if (!create) return nullptr;
    if (windows_.size() >= Protocol::kMaxKnownEndpoints) {
        return nullptr;
    }
    auto [inserted, _] = windows_.emplace(from, Window{0, Clock::now(), {}});
    return &inserted->second;
}

void Messenger::remember(const Incoming& in, const snakes::v2::GameMessage& reply) {
    if (!needsAck(in.msg)) return;
    Window* w = windowFor(in.from, true);
    if (!w) return;
    w->lastUsed = Clock::now();
    const int64_t seq = in.msg.msg_seq();
    if (seq < w->low()) return;
    w->advance(seq);
    std::string serialized;
    if (reply.SerializeToString(&serialized)) {
        w->replies[seq] = std::move(serialized);
    }
}

std::optional<Messenger::Incoming> Messenger::receive() {
    Endpoint from;
    std::string data;
    while (socket_.receive(from, data)) {
        if (data.size() > Protocol::kMaxDatagramBytes) continue;
        snakes::v2::GameMessage msg;
        if (!msg.ParseFromString(data)) continue;
        if (msg.protocol_version() != Protocol::kVersion || !hasPayload(msg)) continue;
        if (msg.msg_seq() < 0) continue;

        if (!gameName_.empty() && !msg.has_discover() && !msg.has_announcement()) {
            if (!msg.has_game_name() || msg.game_name() != gameName_) continue;
        }

        auto refreshLink = [&](const Endpoint& ep, const snakes::v2::GameMessage& m) {
            auto linkIt = links_.find(ep);
            if (linkIt != links_.end() &&
                (linkIt->second.peerId == 0 || !m.has_sender_id() || m.sender_id() == linkIt->second.peerId)) {
                linkIt->second.lastRecv = Clock::now();
            }
        };

        if (msg.has_ack()) {
            auto pIt = pending_.find(msg.msg_seq());
            if (pIt == pending_.end() || pIt->second.to != from) continue;
            if (msg.has_sender_id() && pIt->second.msg.has_receiver_id() &&
                pIt->second.msg.receiver_id() != 0 && msg.sender_id() != pIt->second.msg.receiver_id()) {
                continue;
            }
            refreshLink(from, msg);
            snakes::v2::GameMessage original = std::move(pIt->second.msg);
            pending_.erase(pIt);
            return Incoming{from, std::move(msg), std::move(original)};
        }

        if (needsAck(msg)) {
            if (Window* w = windowFor(from, false)) {
                const int64_t seq = msg.msg_seq();
                if (seq < w->low()) continue;
                auto rIt = w->replies.find(seq);
                if (rIt != w->replies.end()) {
                    refreshLink(from, msg);
                    snakes::v2::GameMessage cachedReply;
                    if (cachedReply.ParseFromString(rIt->second)) {
                        transmit(from, cachedReply);
                    }
                    continue;
                }
            }
        }

        refreshLink(from, msg);
        return Incoming{from, std::move(msg), std::nullopt};
    }
    return std::nullopt;
}

void Messenger::accept(const Incoming& in, int receiverId) {
    if (!needsAck(in.msg)) return;
    snakes::v2::GameMessage ack;
    ack.set_msg_seq(in.msg.msg_seq());
    ack.mutable_ack();
    const int targetId = receiverId > 0 ? receiverId : (in.msg.has_sender_id() ? in.msg.sender_id() : peerIdFor(in.from));
    finalize(ack, targetId);
    transmit(in.from, ack);
    remember(in, ack);
}

void Messenger::reject(const Incoming& in, const std::string& text) {
    if (!needsAck(in.msg)) return;
    if (nextSeq_ == INT64_MAX) return;
    snakes::v2::GameMessage err;
    err.set_msg_seq(nextSeq_++);
    snakes::v2::GameMessage::ErrorMsg* e = err.mutable_error();
    e->set_error_message(text.substr(0, Limits::kMaxErrorBytes));
    e->set_request_seq(in.msg.msg_seq());
    const int targetId = in.msg.has_sender_id() ? in.msg.sender_id() : peerIdFor(in.from);
    finalize(err, targetId);
    transmit(in.from, err);
    remember(in, err);
    track(in.from, err);
}

void Messenger::watch(const Endpoint& peer, int peerId) {
    if (!peer.valid()) return;
    const Millis now = Clock::now();
    auto it = links_.find(peer);
    if (it == links_.end()) {
        links_[peer] = Link{peerId, now, now};
    } else {
        it->second.peerId = peerId;
        it->second.lastRecv = now;
    }
}

void Messenger::unwatch(const Endpoint& peer) {
    links_.erase(peer);
    lastSentSeq_.erase(peer);
    for (auto it = pending_.begin(); it != pending_.end();) {
        if (it->second.to == peer) it = pending_.erase(it);
        else ++it;
    }
}

void Messenger::retarget(const Endpoint& from, const Endpoint& to, int newPeerId) {
    if (!to.valid()) return;
    const Millis now = Clock::now();
    auto it = links_.find(from);
    if (it != links_.end()) {
        links_.erase(it);
    }
    lastSentSeq_.erase(from);
    links_[to] = Link{newPeerId, now, now};

    for (auto& kv : pending_) {
        if (kv.second.to == from) {
            kv.second.to = to;
            kv.second.lastSent = now;
            if (newPeerId > 0 && !kv.second.msg.has_join()) {
                kv.second.msg.set_receiver_id(newPeerId);
            }
            transmit(to, kv.second.msg);
        }
    }
}

std::vector<Endpoint> Messenger::tick(Millis now) {
    for (auto it = pending_.begin(); it != pending_.end();) {
        Pending& p = it->second;
        auto seqIt = lastSentSeq_.find(p.to);
        if (seqIt != lastSentSeq_.end() && seqIt->second - p.msg.msg_seq() >= Protocol::kDedupWindow) {
            it = pending_.erase(it);
            continue;
        }
        if (now - p.lastSent >= Protocol::kRetryMs) {
            p.lastSent = now;
            transmit(p.to, p.msg);
        }
        ++it;
    }

    std::vector<Endpoint> lost;
    for (auto it = links_.begin(); it != links_.end();) {
        Link& l = it->second;
        if (now - l.lastRecv >= Protocol::kLinkTimeoutMs) {
            lost.push_back(it->first);
            const Endpoint ep = it->first;
            it = links_.erase(it);
            lastSentSeq_.erase(ep);
            for (auto pIt = pending_.begin(); pIt != pending_.end();) {
                if (pIt->second.to == ep) pIt = pending_.erase(pIt);
                else ++pIt;
            }
            continue;
        }
        if (now - l.lastSent >= Protocol::kRetryMs) {
            if (nextSeq_ == INT64_MAX) {
                throw std::runtime_error("Message sequence number exhausted");
            }
            snakes::v2::GameMessage pingMsg;
            pingMsg.set_msg_seq(nextSeq_++);
            pingMsg.mutable_ping();
            finalize(pingMsg, l.peerId);
            transmit(it->first, pingMsg);
            track(it->first, pingMsg);
            l.lastSent = now;
        }
        ++it;
    }
    return lost;
}