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
    if (it != links_.end()) {
        it->second.lastSent = Clock::now();
    }
}

bool Messenger::track(const Endpoint& to, const snakes::v2::GameMessage& msg) {
    if (!needsAck(msg)) return true;

    auto deferredForPeer = std::find_if(deferred_.begin(), deferred_.end(), [&](const auto& entry) {
        return entry.second.to == to;
    });
    if (deferredForPeer != deferred_.end()) {
        if (msg.has_ping()) return false;
        if (replaceable(msg)) {
            auto sameDeferred = std::find_if(deferred_.begin(), deferred_.end(), [&](const auto& entry) {
                return entry.second.to == to && sameKind(entry.second.msg, msg);
            });
            if (sameDeferred != deferred_.end()) {
                deferred_.erase(sameDeferred);
            }
        }
    } else if (replaceable(msg)) {
        auto samePending = std::find_if(pending_.begin(), pending_.end(), [&](const auto& entry) {
            return entry.second.to == to && sameKind(entry.second.msg, msg);
        });
        if (samePending != pending_.end()) {
            const Millis firstSent = samePending->second.firstSent;
            pending_.erase(samePending);
            const Millis now = Clock::now();
            pending_[msg.msg_seq()] = Pending{to, msg, firstSent, now};
            auto seqIt = lastSentSeq_.find(to);
            if (seqIt == lastSentSeq_.end() || msg.msg_seq() > seqIt->second) {
                lastSentSeq_[to] = msg.msg_seq();
            }
            return true;
        }
    }

    size_t pendingToPeer = 0;
    size_t deferredToPeer = 0;
    for (const auto& entry : pending_)
        if (entry.second.to == to) ++pendingToPeer;
    for (const auto& entry : deferred_)
        if (entry.second.to == to) ++deferredToPeer;

    if (pendingToPeer + deferredToPeer >= Protocol::kMaxPendingPerPeer) {
        if (msg.has_ping()) {
            Logger::instance().warn("Pending queue full for peer " + to.toString());
            return false;
        }
        auto expendable = std::find_if(pending_.begin(), pending_.end(), [&](const auto& entry) {
            return entry.second.to == to &&
                   (entry.second.msg.has_ping() || replaceable(entry.second.msg));
        });
        if (expendable != pending_.end()) {
            pending_.erase(expendable);
            --pendingToPeer;
        } else {
            auto deferredExpendable = std::find_if(deferred_.begin(), deferred_.end(), [&](const auto& entry) {
                return entry.second.to == to &&
                       (entry.second.msg.has_ping() || replaceable(entry.second.msg));
            });
            if (deferredExpendable == deferred_.end()) {
                Logger::instance().warn("Pending queue full for peer " + to.toString());
                return false;
            }
            deferred_.erase(deferredExpendable);
            --deferredToPeer;
        }
    }

    const Millis now = Clock::now();
    if (pendingToPeer < Protocol::kMaxPendingPerPeer && deferredToPeer == 0) {
        pending_[msg.msg_seq()] = Pending{to, msg, now, now};
        auto seqIt = lastSentSeq_.find(to);
        if (seqIt == lastSentSeq_.end() || msg.msg_seq() > seqIt->second) {
            lastSentSeq_[to] = msg.msg_seq();
        }
    } else {
        deferred_[msg.msg_seq()] = Pending{to, msg, now, now};
    }
    return true;
}

void Messenger::sendDeferred(const Endpoint& to) {
    while (true) {
        size_t pendingToPeer = 0;
        for (const auto& entry : pending_)
            if (entry.second.to == to) ++pendingToPeer;
        if (pendingToPeer >= Protocol::kMaxPendingPerPeer) return;

        auto next = std::find_if(deferred_.begin(), deferred_.end(), [&](const auto& entry) {
            return entry.second.to == to;
        });
        if (next == deferred_.end()) return;

        Pending pending = std::move(next->second);
        const int64_t seq = next->first;
        deferred_.erase(next);
        pending.lastSent = pending.firstSent = Clock::now();
        pending_[seq] = pending;
        auto seqIt = lastSentSeq_.find(to);
        if (seqIt == lastSentSeq_.end() || seq > seqIt->second) lastSentSeq_[to] = seq;
        transmit(to, pending.msg);
    }
}

void Messenger::cancel(int64_t seq) {
    auto pendingIt = pending_.find(seq);
    if (pendingIt != pending_.end()) {
        const Endpoint to = pendingIt->second.to;
        pending_.erase(pendingIt);
        sendDeferred(to);
        return;
    }
    deferred_.erase(seq);
}

int64_t Messenger::send(const Endpoint& to, snakes::v2::GameMessage msg, int receiverId) {
    if (!to.valid()) return -1;
    if (nextSeq_ == INT64_MAX) {
        throw std::runtime_error("Message sequence number exhausted");
    }
    const int64_t seq = nextSeq_++;
    msg.set_msg_seq(seq);
    finalize(msg, receiverId);
    if (!track(to, msg)) return -1;
    if (!deferred_.count(seq)) transmit(to, msg);
    else sendDeferred(to);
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
            const auto linkIt = links_.find(from);
            const int expectedPeerId = pIt->second.msg.has_receiver_id() &&
                                               pIt->second.msg.receiver_id() > 0
                                           ? pIt->second.msg.receiver_id()
                                           : (linkIt == links_.end() ? 0 : linkIt->second.peerId);
            if (expectedPeerId > 0 &&
                (!msg.has_sender_id() || msg.sender_id() != expectedPeerId)) {
                continue;
            }
            const int expectedSelfId = pIt->second.msg.has_sender_id()
                                           ? pIt->second.msg.sender_id()
                                           : selfId_;
            if (expectedSelfId > 0 &&
                (!msg.has_receiver_id() || msg.receiver_id() != expectedSelfId)) continue;
            if (pIt->second.msg.has_join() &&
                (!msg.has_receiver_id() || msg.receiver_id() <= 0)) continue;
            refreshLink(from, msg);
            snakes::v2::GameMessage original = std::move(pIt->second.msg);
            pending_.erase(pIt);
            sendDeferred(from);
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
                        if (!cachedReply.has_error() || !deferred_.count(cachedReply.msg_seq())) {
                            transmit(from, cachedReply);
                        }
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
    if (!track(in.from, err)) return;
    if (!deferred_.count(err.msg_seq())) transmit(in.from, err);
    else sendDeferred(in.from);
    remember(in, err);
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
    for (auto it = deferred_.begin(); it != deferred_.end();) {
        if (it->second.to == peer) it = deferred_.erase(it);
        else ++it;
    }
}

void Messenger::retarget(const Endpoint& from, const Endpoint& to, int newPeerId) {
    if (!to.valid()) return;
    if (from == to) {
        watch(to, newPeerId);
        return;
    }
    const Millis now = Clock::now();
    auto it = links_.find(from);
    if (it != links_.end()) {
        links_.erase(it);
    }
    lastSentSeq_.erase(from);
    links_[to] = Link{newPeerId, now, now};

    for (auto pIt = pending_.begin(); pIt != pending_.end();) {
        if (pIt->second.to != from) {
            ++pIt;
            continue;
        }
        const int64_t seq = pIt->first;
        Pending pending = std::move(pIt->second);
        pIt = pending_.erase(pIt);
        pending.to = to;
        pending.lastSent = now;
        if (newPeerId > 0) pending.msg.set_receiver_id(newPeerId);

        size_t pendingToPeer = 0;
        for (const auto& entry : pending_)
            if (entry.second.to == to) ++pendingToPeer;
        const bool hasDeferred = std::any_of(deferred_.begin(), deferred_.end(), [&](const auto& entry) {
            return entry.second.to == to;
        });
        size_t deferredToPeer = 0;
        for (const auto& entry : deferred_)
            if (entry.second.to == to) ++deferredToPeer;
        if (pendingToPeer + deferredToPeer >= Protocol::kMaxPendingPerPeer) {
            auto expendable = std::find_if(pending_.begin(), pending_.end(), [&](const auto& entry) {
                return entry.second.to == to &&
                       (entry.second.msg.has_ping() || replaceable(entry.second.msg));
            });
            if (expendable != pending_.end()) {
                pending_.erase(expendable);
                --pendingToPeer;
            } else {
                auto deferredExpendable = std::find_if(deferred_.begin(), deferred_.end(), [&](const auto& entry) {
                    return entry.second.to == to &&
                           (entry.second.msg.has_ping() || replaceable(entry.second.msg));
                });
                if (deferredExpendable == deferred_.end()) continue;
                deferred_.erase(deferredExpendable);
                --deferredToPeer;
            }
        }
        if (pendingToPeer >= Protocol::kMaxPendingPerPeer || hasDeferred) {
            deferred_[seq] = std::move(pending);
            continue;
        }

        pending_[seq] = pending;
        auto seqIt = lastSentSeq_.find(to);
        if (seqIt == lastSentSeq_.end() || seq > seqIt->second) lastSentSeq_[to] = seq;
        transmit(to, pending.msg);
    }
    for (auto dIt = deferred_.begin(); dIt != deferred_.end();) {
        if (dIt->second.to != from) {
            ++dIt;
            continue;
        }
        size_t pendingToPeer = 0;
        size_t deferredToPeer = 0;
        for (const auto& entry : pending_)
            if (entry.second.to == to) ++pendingToPeer;
        for (const auto& entry : deferred_)
            if (entry.second.to == to) ++deferredToPeer;
        if (pendingToPeer + deferredToPeer >= Protocol::kMaxPendingPerPeer) {
            auto expendable = std::find_if(pending_.begin(), pending_.end(), [&](const auto& entry) {
                return entry.second.to == to &&
                       (entry.second.msg.has_ping() || replaceable(entry.second.msg));
            });
            if (expendable != pending_.end()) {
                pending_.erase(expendable);
            } else {
                auto deferredExpendable = std::find_if(deferred_.begin(), deferred_.end(), [&](const auto& entry) {
                    return entry.second.to == to &&
                           (entry.second.msg.has_ping() || replaceable(entry.second.msg));
                });
                if (deferredExpendable == deferred_.end()) {
                    Logger::instance().warn("Pending queue full while retargeting to " + to.toString());
                    dIt = deferred_.erase(dIt);
                    continue;
                }
                deferred_.erase(deferredExpendable);
            }
        }
        dIt->second.to = to;
        if (newPeerId > 0) dIt->second.msg.set_receiver_id(newPeerId);
        ++dIt;
    }
    sendDeferred(to);
}

std::vector<Endpoint> Messenger::tick(Millis now) {
    std::vector<Endpoint> freedSlots;
    for (auto it = pending_.begin(); it != pending_.end();) {
        Pending& p = it->second;
        auto seqIt = lastSentSeq_.find(p.to);
        if (seqIt != lastSentSeq_.end() && seqIt->second - p.msg.msg_seq() >= Protocol::kDedupWindow) {
            freedSlots.push_back(p.to);
            it = pending_.erase(it);
            continue;
        }
        if (now - p.lastSent >= Protocol::kRetryMs) {
            p.lastSent = now;
            transmit(p.to, p.msg);
        }
        ++it;
    }
    std::sort(freedSlots.begin(), freedSlots.end());
    freedSlots.erase(std::unique(freedSlots.begin(), freedSlots.end()), freedSlots.end());
    for (const Endpoint& ep : freedSlots) sendDeferred(ep);

    std::vector<Endpoint> lost;
    for (auto it = links_.begin(); it != links_.end();) {
        Link& l = it->second;
        if (now - l.lastRecv >= Protocol::kLinkTimeoutMs) {
            lost.push_back(it->first);
            const Endpoint ep = it->first;
            it = links_.erase(it);
            lastSentSeq_.erase(ep);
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
            if (track(it->first, pingMsg) && !deferred_.count(pingMsg.msg_seq())) {
                transmit(it->first, pingMsg);
            }
        }
        ++it;
    }
    return lost;
}