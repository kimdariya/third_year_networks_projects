#pragma once
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include "common/Clock.hpp"
#include "common/Endpoint.hpp"
#include "model/GameConfig.hpp"
#include "model/GameModel.hpp"
#include "net/Messenger.hpp"
#include "session/Session.hpp"

class MasterSession : public Session {
public:
    MasterSession(std::unique_ptr<Messenger> net, const std::string& gameName, const GameConfig& config,
                  const std::string& playerName);
    MasterSession(std::unique_ptr<Messenger> net, GameModel model, const std::string& gameName, int myId);

    void onMessage(const Messenger::Incoming& in) override;
    void tick(Millis now) override;
    void steer(Direction d) override;
    void togglePlaying() override;
    void leave() override;
    void inviteRobot(const Endpoint& server) override;

    void setPathViz(bool enabled) { pathViz_ = enabled; }
    bool pathViz() const { return pathViz_; }

protected:
    std::string statusText() const override {
        std::string s = leaving_ ? "Role: MASTER (leaving)" : "Role: MASTER";
        if (pathViz_) s += " [PATH]";
        return s;
    }

private:
    static GameModel createModel(const GameConfig& config, const std::string& playerName);
    void start(bool takeover);
    const Player* deputy() const;
    void ensureDeputy(bool sendNotification = true);
    int64_t sendState(const Player& to);
    void publish();
    void onJoin(const Messenger::Incoming& in);
    void onSteer(const Messenger::Incoming& in, int playerId);
    void onStatusChange(const Messenger::Incoming& in, int playerId);
    void dropPlayer(int playerId);
    void tickLeaving(Millis now);

    Millis nextStepAt_ = 0;
    Millis nextAnnounceAt_ = 0;
    bool leaving_ = false;
    int leaveStage_ = 0;
    int64_t leaveSeq_ = -1;
    Millis leaveDeadline_ = 0;
    bool leaveStateAcked_ = false;
    bool leaveRoleAcked_ = false;
    bool pathViz_ = false;
    std::map<Endpoint, int64_t> lastSteer_;
    std::map<Endpoint, int64_t> lastStatus_;
};
