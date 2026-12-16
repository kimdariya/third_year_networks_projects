#pragma once
#include <optional>
#include <string>
#include <vector>
#include "discovery/GameCatalog.hpp"
#include "model/GameModel.hpp"
#include "snakes.pb.h"

namespace sn = snakes::v2;

struct StateSnapshot {
    std::vector<Player> players;
    std::vector<Snake> snakes;
    std::vector<Coord> foods;
    int stateOrder = 0;
    int nextPlayerId = 1;
};

class ProtoMapper {
public:
    static Direction direction(sn::Direction d);
    static sn::Direction toProto(Direction d);
    static NodeRole role(sn::NodeRole r);
    static sn::NodeRole toProto(NodeRole r);
    static PlayerStatus status(sn::PlayerStatus s);
    static sn::PlayerStatus toProto(PlayerStatus s);
    static std::optional<Direction> parseDirection(sn::Direction d);
    static std::optional<NodeRole> parseRole(sn::NodeRole r);
    static std::optional<PlayerStatus> parseStatus(sn::PlayerStatus s);

    static void fill(sn::GameConfig* out, const GameConfig& config);
    static void fill(sn::GamePlayers* out, const std::vector<Player>& players, int senderId);
    static void fill(sn::GameState* out, const GameModel& model, int senderId);

    static std::optional<std::vector<Player>> players(const sn::GamePlayers& in, const Endpoint& source);
    static bool validTopology(const std::vector<Player>& players);
    static std::optional<StateSnapshot> snapshot(const sn::GameState& in, const GameConfig& config,
                                                 const Endpoint& source);
    static std::vector<GameEntry> entries(const sn::GameMessage::AnnouncementMsg& in, const Endpoint& source);

    static bool validName(const std::string& s, int maxBytes) { return !s.empty() && (int)s.size() <= maxBytes; }

private:
    static void fill(sn::GameState::Snake* out, const Snake& snake, const Field& field);
    static std::optional<Snake> snake(const sn::GameState::Snake& in, const Field& field);
};

class MessageFactory {
public:
    static sn::GameMessage ping();
    static sn::GameMessage steer(Direction d);
    static sn::GameMessage state(const GameModel& model, int senderId);
    static sn::GameMessage announcement(const GameModel& model, const std::string& gameName, int senderId);
    static sn::GameMessage discover();
    static sn::GameMessage join(const std::string& playerName, const std::string& gameName, PlayerStatus status);
    static sn::GameMessage statusChange(PlayerStatus status);
    static sn::GameMessage leave();
    static sn::GameMessage roleChange(std::optional<NodeRole> sender, std::optional<NodeRole> receiver, int stateOrder);
};
