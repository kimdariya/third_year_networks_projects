#pragma once
#include <climits>
#include <optional>
#include <random>
#include <string>
#include <vector>
#include "model/Field.hpp"
#include "model/GameConfig.hpp"
#include "model/Player.hpp"
#include "model/Snake.hpp"

class GameModel {
public:
    enum class StatusChange { Applied, Unchanged, Rejected };

    explicit GameModel(GameConfig config, unsigned seed = std::random_device{}());

    const GameConfig& config() const { return config_; }
    Field field() const { return Field(config_.width, config_.height); }
    const std::vector<Player>& players() const { return players_; }
    const std::vector<Snake>& snakes() const { return snakes_; }
    const std::vector<Coord>& foods() const { return foods_; }
    int stateOrder() const { return stateOrder_; }
    int nextPlayerId() const { return nextPlayerId_; }
    int foodTarget() const { return config_.foodStatic + static_cast<int>(snakes_.size()); }
    const Player* findPlayer(int id) const;
    const Player* findByEndpoint(const Endpoint& endpoint) const;
    const Snake* snakeOf(int playerId) const;
    bool canJoinAsPlayer() const;
    void adoptConfig(const GameConfig& config) { config_ = config; }

    std::optional<int> addPlayer(const std::string& name, const Endpoint& endpoint, NodeRole role,
                                 PlayerStatus status, std::string& error, PlayerType type = PlayerType::Human);
    void removePlayer(int id);
    void setRole(int id, NodeRole role);
    StatusChange setStatus(int id, PlayerStatus status, std::string& error);
    bool steer(int id, Direction direction);
    bool stepSnake(int playerId, Direction direction);
    void step();
    int nextStateOrder();
    int nextOrderHint() const;

    void restore(std::vector<Player> players, std::vector<Snake> snakes, std::vector<Coord> foods,
                 int stateOrder, int nextPlayerId);

private:
    Player* find(int id);
    bool hasFood(const Coord& c) const;
    std::vector<char> occupancy() const;
    std::optional<Snake> findSpawn(int playerId) const;
    std::optional<Snake> spawnFor(int playerId, std::string& error) const;
    void removeSnake(int playerId);
    void addScore(int playerId, int points);
    void replenishFood();

    GameConfig config_;
    std::vector<Player> players_;
    std::vector<Snake> snakes_;
    std::vector<Coord> foods_;
    int stateOrder_ = 0;
    int nextPlayerId_ = 1;
    mutable std::mt19937 rng_;
};