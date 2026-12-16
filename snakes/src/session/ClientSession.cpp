#include "session/ClientSession.hpp"
#include <algorithm>
#include <limits>
#include "snakes.pb.h"
#include "common/Constants.hpp"
#include "session/MasterSession.hpp"

namespace {
constexpr Millis kConfigDiscoverIntervalMs = 500;

std::optional<int> findSelfIdByEndpoint(const sn::GamePlayers& players, const Endpoint& source, const Endpoint& selfEndpoint) {
    if (!selfEndpoint.valid()) return std::nullopt;
    for (const sn::GamePlayer& g : players.players()) {
        if (g.id() <= 0) continue;
        Endpoint ep = source;
        if (g.has_ip_address() || g.has_port()) {
            auto ip = Endpoint::parseIp(g.ip_address());
            if (!g.has_ip_address() || !ip || !g.has_port() ||
                g.port() < Protocol::kMinPort || g.port() > Protocol::kMaxPort) {
                continue;
            }
            ep = Endpoint(*ip, static_cast<uint16_t>(g.port()));
        }
        if (ep == selfEndpoint || (selfEndpoint.ip() == 0 && ep.port() == selfEndpoint.port())) return g.id();
    }
    return std::nullopt;
}
}

ClientSession::ClientSession(std::unique_ptr<Messenger> net, const GameEntry& game, const std::string& playerName,
                             PlayerStatus requested, const GameCatalog& catalog)
    : Session(std::move(net), GameModel(game.config), game.name, 0),
      catalog_(catalog),
      master_(game.master),
      masterId_(game.masterId()),
      joinStarted_(Clock::now()),
      configKnown_(true) {
    sendJoin(playerName, requested);
}

ClientSession::ClientSession(std::unique_ptr<Messenger> net, const Endpoint& server, const std::string& playerName,
                             const std::string& gameName, PlayerStatus requested, const GameCatalog& catalog)
    : Session(std::move(net), GameModel(GameConfig{}), gameName, 0),
      catalog_(catalog),
      master_(server),
      joinStarted_(Clock::now()),
      configKnown_(false) {
    sendJoin(playerName, requested);
}

ClientSession::~ClientSession() = default;

void ClientSession::sendJoin(const std::string& playerName, PlayerStatus requested) {
    net_->setGameName(gameName_);
    joinSeq_ = net_->send(master_, MessageFactory::join(playerName, gameName_, requested), masterId_);
}

std::string ClientSession::statusText() const {
    if (leaving_) return "Leaving...";
    if (!joined_) return "Joining game...";
    std::string base = iAmDeputy() ? "Role: DEPUTY" : "Role: NORMAL";
    if (pathViz_) base += " [PATH]";
    return base;
}

const Player* ClientSession::deputy() const {
    for (const Player& p : model_.players())
        if (p.role == NodeRole::Deputy) return &p;
    return nullptr;
}

bool ClientSession::iAmDeputy() const {
    const Player* me = model_.findPlayer(myId_);
    return me && me->role == NodeRole::Deputy;
}

bool ClientSession::fromExpectedPeer(const Messenger::Incoming& in) const {
    const sn::GameMessage& m = in.msg;
    if (in.from == master_) return !(m.has_sender_id() && masterId_ != 0 && m.sender_id() != masterId_);
    const Player* dep = deputy();
    return dep && dep->endpoint == in.from && m.has_node_role_change() &&
           (!m.has_sender_id() || m.sender_id() == dep->id);
}

void ClientSession::onMessage(const Messenger::Incoming& in) {
    if (in.acked) {
        onAckedRequest(in);
        return;
    }
    const sn::GameMessage& m = in.msg;
    if (m.has_announcement()) {
        onAnnouncement(in);
        return;
    }
    if (m.has_discover() || leaving_) return;
    if (!fromExpectedPeer(in)) return;
    if (m.has_error()) {
        const bool isJoinRejection = !acked_ && m.error().request_seq() == joinSeq_;
        if (!isJoinRejection && myId_ != 0 && (!m.has_receiver_id() || m.receiver_id() != myId_)) return;
        onError(in);
        return;
    }
    if (myId_ != 0 && (!m.has_receiver_id() || m.receiver_id() != myId_)) return;
    if (m.has_ping()) net_->accept(in);
    else if (m.has_state()) onState(in);
    else if (m.has_node_role_change()) onRoleChange(in);
}

void ClientSession::onAnnouncement(const Messenger::Incoming& in) {
    if (configKnown_) return;
    for (GameEntry& e : ProtoMapper::entries(in.msg.announcement(), in.from)) {
        if (e.name != gameName_) continue;
        if (e.master != master_ && in.from != master_) continue;
        if (in.from == master_ && e.master != master_) {
            net_->retarget(master_, e.master, e.masterId());
            master_ = e.master;
            if (!acked_) {
                net_->setSelfId(0);
                expectedJoinId_.reset();
                buffered_.reset();
                bufferedReceiver_ = 0;
                rawBuffered_.reset();
                rawBufferedOrder_ = 0;
            }
        }
        masterId_ = e.masterId();
        if (acked_) net_->watch(master_, masterId_);
        adoptConfig(e.config);
        return;
    }
}

void ClientSession::onAckedRequest(const Messenger::Incoming& in) {
    if (in.acked->has_join()) {
        if (!in.msg.has_receiver_id() || in.msg.receiver_id() <= 0) {
            finish("Invalid Join ACK response");
            return;
        }
        const int grantedId = in.msg.receiver_id();
        if (expectedJoinId_ && *expectedJoinId_ != grantedId) {
            finish("Join ACK ID does not match State ID");
            return;
        }
        myId_ = grantedId;
        net_->setSelfId(myId_);
        acked_ = true;
        reannounceStarted_.reset();
        net_->watch(master_, masterId_);
        if (buffered_) {
            auto snap = std::move(*buffered_);
            buffered_.reset();
            if (bufferedReceiver_ == 0 || bufferedReceiver_ == myId_) applySnapshot(std::move(snap));
        }
    } else if (in.acked->has_leave()) {
        finish();
    }
}

bool ClientSession::bufferEarlyState(const sn::GameState& st, StateSnapshot snap, int receiverId,
                                     const Endpoint& source) {
    auto selfByEp = findSelfIdByEndpoint(st.players(), source, net_->localEndpoint());
    if (!selfByEp || receiverId <= 0 || receiverId != *selfByEp) return false;
    if (myId_ > 0 && receiverId != myId_) return false;
    if (expectedJoinId_ && *expectedJoinId_ != receiverId) return false;
    expectedJoinId_ = receiverId;
    net_->setSelfId(receiverId);
    if (!buffered_ || snap.stateOrder > buffered_->stateOrder) {
        buffered_ = std::move(snap);
        bufferedReceiver_ = receiverId;
    }
    return true;
}

void ClientSession::adoptConfig(const GameConfig& config) {
    if (!config.valid()) {
        finish("Received invalid game config");
        return;
    }
    configKnown_ = true;
    model_.adoptConfig(config);
    if (rawBuffered_) {
        Messenger::Incoming raw = std::move(*rawBuffered_);
        rawBuffered_.reset();
        rawBufferedOrder_ = 0;
        const sn::GameState& st = raw.msg.state().state();
        const int receiverId = raw.msg.has_receiver_id() ? raw.msg.receiver_id() : 0;
        auto snap = ProtoMapper::snapshot(st, model_.config(), raw.from);
        if (!snap || !bufferEarlyState(st, std::move(*snap), receiverId, raw.from)) return;

        net_->accept(raw);
        if (acked_ && buffered_) {
            auto validSnapshot = std::move(*buffered_);
            buffered_.reset();
            if (bufferedReceiver_ == myId_ && validSnapshot.stateOrder > lastOrder_)
                applySnapshot(std::move(validSnapshot));
            bufferedReceiver_ = 0;
        }
    }
}

void ClientSession::onState(const Messenger::Incoming& in) {
    const sn::GameState& st = in.msg.state().state();
    if (!configKnown_) {
        if (st.state_order() < 0) return;
        if (!rawBuffered_ || st.state_order() > rawBufferedOrder_) {
            rawBufferedOrder_ = st.state_order();
            rawBuffered_ = in;
        }
        return;
    }
    auto snap = ProtoMapper::snapshot(st, model_.config(), in.from);
    if (!snap) return;
    if (!acked_) {
        const int recId = in.msg.has_receiver_id() ? in.msg.receiver_id() : 0;
        if (!bufferEarlyState(st, std::move(*snap), recId, in.from)) return;
        net_->accept(in);
        return;
    }
    net_->accept(in);
    if (st.state_order() <= lastOrder_) return;
    applySnapshot(std::move(*snap));
}

void ClientSession::applySnapshot(StateSnapshot snap) {
    lastOrder_ = snap.stateOrder;
    model_.restore(std::move(snap.players), std::move(snap.snakes), std::move(snap.foods), snap.stateOrder,
                   snap.nextPlayerId);
    if (!model_.findPlayer(myId_)) {
        finish("Removed from game");
        return;
    }
    for (const Player& p : model_.players()) {
        if (p.role == NodeRole::Master) {
            if (masterId_ != p.id || (p.endpoint.valid() && p.endpoint != master_)) {
                if (p.endpoint.valid()) net_->retarget(master_, p.endpoint, p.id);
                master_ = p.endpoint;
                masterId_ = p.id;
            }
        }
    }
    joined_ = true;
}

void ClientSession::onRoleChange(const Messenger::Incoming& in) {
    const sn::GameMessage::NodeRoleChangeMsg& n = in.msg.node_role_change();
    net_->accept(in);
    if (n.state_order() <= lastOrder_) return;
    if (!n.has_sender_role() && !n.has_receiver_role()) return;

    if (in.from != master_) {
        const Player* dep = deputy();
        if (dep && dep->endpoint == in.from && n.has_sender_role() && n.sender_role() == sn::MASTER) {
            switchMaster(in.from, dep->id);
            if (n.has_receiver_role() && n.receiver_role() == sn::DEPUTY) {
                model_.setRole(myId_, NodeRole::Deputy);
            }
        }
        return;
    }

    if (n.has_receiver_role() && n.receiver_role() == sn::DEPUTY) {
        model_.setRole(myId_, NodeRole::Deputy);
    } else if (n.has_sender_role() && n.sender_role() == sn::NORMAL && n.has_receiver_role() &&
               n.receiver_role() == sn::MASTER && iAmDeputy()) {
        promote_ = true;
    }
}

void ClientSession::onError(const Messenger::Incoming& in) {
    const sn::GameMessage::ErrorMsg& e = in.msg.error();
    net_->accept(in);
    net_->cancel(e.request_seq());
    notify(e.error_message());
    if (e.request_seq() == joinSeq_ && !acked_) finish(e.error_message());
}

void ClientSession::tick(Millis now) {
    while (auto in = net_->receive()) {
        onMessage(*in);
        if (finished() || promote_) return;
    }
    for (const Endpoint& ep : net_->tick(now))
        if (ep == master_) onMasterLost();
    if (finished() || promote_) return;
    if (leaving_) {
        if (now >= leaveDeadline_) finish();
        return;
    }
    if (!joined_) tickJoining(now);
}

void ClientSession::tickJoining(Millis now) {
    if (!configKnown_ && acked_ && now >= nextConfigDiscover_) {
        net_->send(master_, MessageFactory::discover());
        nextConfigDiscover_ = now + kConfigDiscoverIntervalMs;
    }
    if (!acked_ && now - joinStarted_ >= Protocol::kLinkTimeoutMs) {
        if (!reannounceStarted_) reannounceStarted_ = now;
        if (now - *reannounceStarted_ > Protocol::kJoinReannounceMs) {
            finish("Timed out waiting for new game announcement");
            return;
        }
        if (auto other = catalog_.findOtherMaster(gameName_, master_)) {
            net_->retarget(master_, other->master, other->masterId());
            net_->setSelfId(0);
            master_ = other->master;
            masterId_ = other->masterId();
            joinStarted_ = now;
            reannounceStarted_.reset();
            expectedJoinId_.reset();
            buffered_.reset();
            bufferedReceiver_ = 0;
            rawBuffered_.reset();
            rawBufferedOrder_ = 0;
        }
    }
    if (now - joinStarted_ >= Protocol::kJoinTimeoutMs) {
        if (acked_) net_->send(master_, MessageFactory::leave(), masterId_);
        finish("Failed to join game");
    }
}

void ClientSession::onMasterLost() {
    if (leaving_) {
        finish();
        return;
    }
    if (joined_ && iAmDeputy()) {
        promote_ = true;
        return;
    }
    const Player* dep = deputy();
    if (!joined_ || !dep || !dep->endpoint.valid() || dep->endpoint == master_) {
        finish("Lost connection to MASTER");
        return;
    }
    switchMaster(dep->endpoint, dep->id);
}

void ClientSession::switchMaster(const Endpoint& endpoint, int id) {
    net_->retarget(master_, endpoint, id);
    master_ = endpoint;
    masterId_ = id;
    model_.setRole(id, NodeRole::Master);
    notify("MASTER lost, switching to DEPUTY");
}

std::unique_ptr<Session> ClientSession::successor() {
    if (!promote_ || finished()) return nullptr;
    net_->retarget(master_, net_->localEndpoint(), myId_);
    model_.removePlayer(masterId_);
    model_.setRole(myId_, NodeRole::Master);
    auto next = std::make_unique<MasterSession>(std::move(net_), std::move(model_), gameName_, myId_);
    next->setPathViz(pathViz_);
    return next;
}

void ClientSession::steer(Direction d) {
    if (!joined_ || leaving_) return;
    const Player* me = model_.findPlayer(myId_);
    if (me && me->status == PlayerStatus::Playing) net_->send(master_, MessageFactory::steer(d), masterId_);
}

void ClientSession::togglePlaying() {
    if (!joined_ || leaving_) return;
    const Player* me = model_.findPlayer(myId_);
    if (!me) return;
    const PlayerStatus target = me->status == PlayerStatus::Playing ? PlayerStatus::Viewing : PlayerStatus::Playing;
    net_->send(master_, MessageFactory::statusChange(target), masterId_);
    notify("Status change request sent");
}

void ClientSession::leave() {
    if (leaving_ || finished()) return;
    if (!acked_) {
        finish();
        return;
    }
    net_->send(master_, MessageFactory::leave(), masterId_);
    leaving_ = true;
    leaveDeadline_ = Clock::now() + Protocol::kLinkTimeoutMs;
}
