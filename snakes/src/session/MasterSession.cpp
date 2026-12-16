#include "session/Session.hpp"
#include "session/MasterSession.hpp"
#include <algorithm>
#include <sstream>
#include <stdexcept>
#include "common/Constants.hpp"
#include "common/Logger.hpp"
#include "net/Protocol.hpp"

namespace {
constexpr int kInitialMasterId = 1;
constexpr int64_t kInvalidSendSeq = -1;
constexpr int kInitialLeaveStage = 0;
constexpr int kWaitingLeaveStage = 1;

int stepIntervalMs(const GameConfig& cfg) {
    return cfg.stateDelayMs;
}
}

GameModel MasterSession::createModel(const GameConfig& config, const std::string& playerName) {
    if (!config.valid()) throw std::invalid_argument("Invalid game config");
    GameModel model(config);
    std::string err;
    auto id = model.addPlayer(playerName, Endpoint(), NodeRole::Master, PlayerStatus::Playing, err);
    if (!id) throw std::runtime_error(err.empty() ? "Cannot create master player" : err);
    return model;
}

MasterSession::MasterSession(std::unique_ptr<Messenger> net, const std::string& gameName, const GameConfig& config,
                             const std::string& playerName)
    : Session(std::move(net), createModel(config, playerName), gameName, kInitialMasterId) {
    start(false);
}

MasterSession::MasterSession(std::unique_ptr<Messenger> net, GameModel model, const std::string& gameName, int myId)
    : Session(std::move(net), std::move(model), gameName, myId) {
    start(true);
}

void MasterSession::start(bool takeover) {
    net_->setGameName(gameName_);
    net_->setSelfId(myId_);
    for (const Player& p : model_.players()) {
        if (p.id != myId_ && p.endpoint.valid()) net_->watch(p.endpoint, p.id);
    }
    const Millis now = Clock::now();
    nextStepAt_ = now + stepIntervalMs(model_.config());
    nextAnnounceAt_ = now;
    if (takeover) {
        model_.nextStateOrder();
        ensureDeputy(false);
        for (const Player& p : model_.players()) {
            if (p.id != myId_ && p.endpoint.valid()) {
                net_->send(p.endpoint,
                           MessageFactory::roleChange(NodeRole::Master, p.role, model_.stateOrder()),
                           p.id);
            }
        }
        publish();
        notify("Took over as MASTER");
        Logger::instance().info("Took over as MASTER for game '" + gameName_ + "'");
    } else {
        ensureDeputy();
        publish();
    }
}

const Player* MasterSession::deputy() const {
    for (const Player& p : model_.players()) {
        if (p.role == NodeRole::Deputy) return &p;
    }
    return nullptr;
}

void MasterSession::ensureDeputy(bool sendNotification) {
    if (deputy()) return;
    for (const Player& p : model_.players()) {
        if (p.id == myId_ || !p.endpoint.valid()) continue;
        const int targetId = p.id;
        const Endpoint targetEp = p.endpoint;
        model_.setRole(targetId, NodeRole::Deputy);
        if (sendNotification) {
            net_->send(targetEp, MessageFactory::roleChange(NodeRole::Master, NodeRole::Deputy, model_.stateOrder()),
                       targetId);
        }
        return;
    }
}

int64_t MasterSession::sendState(const Player& to) {
    if (!to.endpoint.valid()) return kInvalidSendSeq;
    const int64_t seq = net_->send(to.endpoint, MessageFactory::state(model_, myId_), to.id);
    if (leaving_ && leaveStage_ == kInitialLeaveStage && to.role == NodeRole::Deputy) {
        leaveSeq_ = seq;
        leaveStateAcked_ = false;
    }
    return seq;
}

void MasterSession::publish() {
    net_->announce(MessageFactory::announcement(model_, gameName_, myId_));
    nextAnnounceAt_ = Clock::now() + Protocol::kAnnounceMs;
    for (const Player& p : model_.players()) {
        if (p.id != myId_ && p.endpoint.valid()) sendState(p);
    }
}

void MasterSession::onJoin(const Messenger::Incoming& in) {
    const sn::GameMessage::JoinMsg& j = in.msg.join();
    if (leaving_) {
        net_->reject(in, "Master is leaving");
        return;
    }
    if (!ProtoMapper::validName(j.player_name(), Limits::kMaxPlayerNameBytes)) {
        net_->reject(in, "Invalid player name");
        return;
    }
    if (!j.has_game_name() || j.game_name() != gameName_) {
        net_->reject(in, "Unknown game name");
        return;
    }
    auto reqStatus = ProtoMapper::parseStatus(j.requested_status());
    if (!reqStatus) {
        net_->reject(in, "Invalid player status");
        return;
    }
    PlayerType ptype = PlayerType::Human;
    if (j.has_player_type()) {
        if (!sn::PlayerType_IsValid(j.player_type())) {
            net_->reject(in, "Invalid player type");
            return;
        }
        ptype = (j.player_type() == sn::ROBOT) ? PlayerType::Robot : PlayerType::Human;
    }
    if (const Player* existing = model_.findByEndpoint(in.from)) {
        net_->accept(in, existing->id);
        return;
    }
    if (!net_->canRemember(in.from)) {
        net_->reject(in, "Endpoint cache full");
        return;
    }
    std::string err;
    auto newId = model_.addPlayer(j.player_name(), in.from, NodeRole::Normal, *reqStatus, err, ptype);
    if (!newId) {
        Logger::instance().warn("[ON_JOIN] rejected: " + err);
        net_->reject(in, err.empty() ? "Cannot join game" : err);
        return;
    }
    std::ostringstream oss;
    oss << "[ON_JOIN] added id=" << *newId
        << " name=" << j.player_name()
        << " ptype=" << static_cast<int>(ptype);
    Logger::instance().info(oss.str());
    if (in.from.valid()) net_->watch(in.from, *newId);
    net_->accept(in, *newId);
    model_.nextStateOrder();
    ensureDeputy();
    publish();
}

void MasterSession::onSteer(const Messenger::Incoming& in, int playerId) {
    if (!in.msg.has_steer()) return;
    auto dir = ProtoMapper::parseDirection(in.msg.steer().direction());
    if (!dir) return;
    auto it = lastSteer_.find(in.from);
    if (it != lastSteer_.end() && in.msg.msg_seq() <= it->second) {
        net_->accept(in, playerId);
        return;
    }
    if (!model_.steer(playerId, *dir)) {
        net_->accept(in, playerId);
        return;
    }
    lastSteer_[in.from] = in.msg.msg_seq();
    net_->accept(in, playerId);
}

void MasterSession::onStatusChange(const Messenger::Incoming& in, int playerId) {
    if (!in.msg.has_player_status_change()) return;
    auto st = ProtoMapper::parseStatus(in.msg.player_status_change().status());
    if (!st) return;
    auto it = lastStatus_.find(in.from);
    if (it != lastStatus_.end() && in.msg.msg_seq() <= it->second) {
        net_->accept(in, playerId);
        return;
    }
    lastStatus_[in.from] = in.msg.msg_seq();
    std::string err;
    auto res = model_.setStatus(playerId, *st, err);
    if (res == GameModel::StatusChange::Rejected) {
        net_->reject(in, err.empty() ? "Cannot change status" : err);
        return;
    }
    net_->accept(in, playerId);
    if (res == GameModel::StatusChange::Applied) {
        model_.nextStateOrder();
        publish();
    } else if (res == GameModel::StatusChange::Unchanged) {
        if (const Player* p = model_.findPlayer(playerId)) sendState(*p);
    }
}

void MasterSession::dropPlayer(int playerId) {
    const Player* p = model_.findPlayer(playerId);
    if (!p) return;
    const Endpoint ep = p->endpoint;
    const bool wasDeputy = (p->role == NodeRole::Deputy);
    if (ep.valid()) {
        net_->unwatch(ep);
        lastSteer_.erase(ep);
        lastStatus_.erase(ep);
    }
    model_.removePlayer(playerId);
    model_.nextStateOrder();
    if (wasDeputy) ensureDeputy();
    publish();
}

void MasterSession::onMessage(const Messenger::Incoming& in) {
    if (in.acked) {
        if (leaving_ && in.acked->msg_seq() == leaveSeq_) {
            if (leaveStage_ == kInitialLeaveStage && in.acked->has_state()) leaveStateAcked_ = true;
            if (leaveStage_ == kWaitingLeaveStage && in.acked->has_node_role_change()) leaveRoleAcked_ = true;
        }
        return;
    }
    const sn::GameMessage& m = in.msg;
    if (m.has_join()) {
        onJoin(in);
        return;
    }
    if (m.has_discover()) {
        net_->send(in.from, MessageFactory::announcement(model_, gameName_, myId_));
        return;
    }
    const Player* sender = model_.findByEndpoint(in.from);
    if (!sender) return;
    if (!m.has_sender_id() || m.sender_id() != sender->id) return;
    if (!m.has_receiver_id() || m.receiver_id() != myId_) return;

    if (m.has_ping()) {
        net_->accept(in, sender->id);
    } else if (m.has_steer()) {
        onSteer(in, sender->id);
    } else if (m.has_player_status_change()) {
        onStatusChange(in, sender->id);
    } else if (m.has_leave()) {
        net_->accept(in, sender->id);
        dropPlayer(sender->id);
    }
}

void MasterSession::tickLeaving(Millis now) {
    const Player* dep = deputy();
    if (!dep || !dep->endpoint.valid()) {
        finish();
        return;
    }
    if (now >= leaveDeadline_) {
        finish();
        return;
    }
    if (leaveStage_ == kInitialLeaveStage) {
        if (leaveStateAcked_) {
            leaveSeq_ = net_->send(
                dep->endpoint,
                MessageFactory::roleChange(NodeRole::Normal, NodeRole::Master, model_.nextOrderHint()),
                dep->id);
            leaveStage_ = kWaitingLeaveStage;
        }
        return;
    }
    if (leaveRoleAcked_) finish();
}

void MasterSession::tick(Millis now) {
    while (auto in = net_->receive()) {
        onMessage(*in);
        if (finished()) return;
    }
    for (const Endpoint& lost : net_->tick(now)) {
        if (const Player* p = model_.findByEndpoint(lost)) {
            dropPlayer(p->id);
        }
    }
    if (leaving_) {
        tickLeaving(now);
        return;
    }
    if (now >= nextAnnounceAt_) {
        net_->announce(MessageFactory::announcement(model_, gameName_, myId_));
        nextAnnounceAt_ = now + Protocol::kAnnounceMs;
    }
    if (now >= nextStepAt_) {
        model_.step();
        model_.nextStateOrder();
        publish();
        nextStepAt_ = now + stepIntervalMs(model_.config());
    }
}

void MasterSession::steer(Direction d) {
    if (leaving_) return;
    model_.steer(myId_, d);
}

void MasterSession::togglePlaying() {
    if (leaving_) return;
    const Player* me = model_.findPlayer(myId_);
    if (!me) return;
    const PlayerStatus target = (me->status == PlayerStatus::Playing) ? PlayerStatus::Viewing : PlayerStatus::Playing;
    std::string err;
    auto res = model_.setStatus(myId_, target, err);
    if (res == GameModel::StatusChange::Rejected) {
        notify(err.empty() ? "Cannot change status" : err);
        return;
    }
    if (res == GameModel::StatusChange::Applied) {
        model_.nextStateOrder();
        publish();
    }
}

void MasterSession::leave() {
    if (leaving_ || finished()) return;
    if (const Player* dep = deputy(); dep && dep->endpoint.valid()) {
        leaving_ = true;
        leaveStage_ = kInitialLeaveStage;
        leaveStateAcked_ = false;
        leaveRoleAcked_ = false;
        leaveSeq_ = sendState(*dep);
        leaveDeadline_ = Clock::now() + Protocol::kLinkTimeoutMs;
    } else {
        finish();
    }
}

void MasterSession::inviteRobot(const Endpoint& server) {
    if (leaving_) return;
    std::ostringstream oss;
    oss << "[INVITE_ROBOT] myId=" << myId_
        << " game=" << gameName_
        << " server=" << (server.valid() ? server.toString() : std::string("none"));
    Logger::instance().info(oss.str());

    auto ann = MessageFactory::announcement(model_, gameName_, myId_);
    net_->announce(ann);
    if (server.valid()) {
        net_->send(server, ann);
        notify("Robot invite sent to " + server.toString());
    } else {
        notify("Robot invite sent to multicast");
    }
}
