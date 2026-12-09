#pragma once
#include <memory>
#include <string>
#include "common/Clock.hpp"
#include "model/GameModel.hpp"
#include "net/Messenger.hpp"

struct GameView {
    const GameModel* model = nullptr;
    std::string gameName;
    std::string status;
    std::string notice;
    int myId = 0;
};

class Session {
public:
    Session(std::unique_ptr<Messenger> net, GameModel model, std::string gameName, int myId)
        : net_(std::move(net)), model_(std::move(model)), gameName_(std::move(gameName)), myId_(myId) {}
    virtual ~Session() = default;

    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    virtual void onMessage(const Messenger::Incoming& in) = 0;
    virtual void tick(Millis now) = 0;
    virtual void steer(Direction d) = 0;
    virtual void togglePlaying() = 0;
    virtual void leave() = 0;
    virtual void inviteRobot(const Endpoint&) {}

    virtual bool shouldPromote() const { return false; }
    virtual std::unique_ptr<Session> successor() { return nullptr; }

    bool finished() const { return finished_; }
    const std::string& exitReason() const { return exitReason_; }
    GameView view() const { return {&model_, gameName_, statusText(), notice_, myId_}; }

protected:
    void finish(const std::string& reason = {}) {
        finished_ = true;
        exitReason_ = reason;
    }
    void notify(const std::string& msg) { notice_ = msg; }
    virtual std::string statusText() const = 0;

    std::unique_ptr<Messenger> net_;
    GameModel model_;
    std::string gameName_;
    int myId_ = 0;

private:
    bool finished_ = false;
    std::string exitReason_;
    std::string notice_;
};
