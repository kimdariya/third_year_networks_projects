#pragma once
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include "common/Clock.hpp"
#include "common/Endpoint.hpp"
#include "discovery/GameCatalog.hpp"
#include "model/GameModel.hpp"
#include "model/Player.hpp"
#include "model/Snake.hpp"
#include "net/Messenger.hpp"
#include "net/Protocol.hpp"
#include "session/Session.hpp"

class ClientSession : public Session {
public:
    ClientSession(std::unique_ptr<Messenger> net, const GameEntry& game, const std::string& playerName,
                  PlayerStatus requested, const GameCatalog& catalog);
    ClientSession(std::unique_ptr<Messenger> net, const Endpoint& server, const std::string& playerName,
                  const std::string& gameName, PlayerStatus requested, const GameCatalog& catalog);
    ~ClientSession() override;

    void onMessage(const Messenger::Incoming& in) override;
    void tick(Millis now) override;
    void steer(Direction d) override;
    void togglePlaying() override;
    void leave() override;
    bool shouldPromote() const override { return promote_; }
    std::unique_ptr<Session> successor() override;

    void setPathViz(bool enabled) { pathViz_ = enabled; }
    bool pathViz() const { return pathViz_; }

protected:
    std::string statusText() const override;

private:
    void sendJoin(const std::string& playerName, PlayerStatus requested);
    const Player* deputy() const;
    bool iAmDeputy() const;
    bool fromExpectedPeer(const Messenger::Incoming& in) const;
    void onAnnouncement(const Messenger::Incoming& in);
    void onAckedRequest(const Messenger::Incoming& in);
    void adoptConfig(const GameConfig& config);
    void onState(const Messenger::Incoming& in);
    void bufferEarlyState(const sn::GameState& st, StateSnapshot snap, int receiverId, const Endpoint& source);
    void applySnapshot(StateSnapshot snap);
    void onRoleChange(const Messenger::Incoming& in);
    void onError(const Messenger::Incoming& in);
    void tickJoining(Millis now);
    void onMasterLost();
    void switchMaster(const Endpoint& endpoint, int id);

    const GameCatalog& catalog_;
    Endpoint master_;
    int masterId_ = 0;
    int64_t joinSeq_ = 0;
    Millis joinStarted_ = 0;
    std::optional<Millis> reannounceStarted_;
    Millis nextConfigDiscover_ = 0;
    bool configKnown_ = false;
    bool acked_ = false;
    bool joined_ = false;
    bool leaving_ = false;
    Millis leaveDeadline_ = 0;
    bool promote_ = false;
    bool pathViz_ = false;
    std::optional<int> expectedJoinId_;
    std::optional<StateSnapshot> buffered_;
    int bufferedReceiver_ = 0;
    std::unique_ptr<sn::GameMessage> rawBuffered_;
    int rawBufferedReceiver_ = 0;
    int rawBufferedOrder_ = 0;
    int lastOrder_ = 0;
};
