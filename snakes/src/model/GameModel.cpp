#include "model/GameModel.hpp"
#include <algorithm>
#include <array>
#include <stdexcept>
#include "common/Constants.hpp"

GameModel::GameModel(GameConfig config, unsigned seed) : config_(config), rng_(seed) {}

const Player* GameModel::findPlayer(int id) const {
    for (const Player& p : players_)
        if (p.id == id) return &p;
    return nullptr;
}

Player* GameModel::find(int id) {
    for (Player& p : players_)
        if (p.id == id) return &p;
    return nullptr;
}

const Player* GameModel::findByEndpoint(const Endpoint& endpoint) const {
    if (!endpoint.valid()) return nullptr;
    for (const Player& p : players_)
        if (p.endpoint == endpoint) return &p;
    return nullptr;
}

const Snake* GameModel::snakeOf(int playerId) const {
    for (const Snake& s : snakes_)
        if (s.playerId() == playerId) return &s;
    return nullptr;
}

bool GameModel::hasFood(const Coord& c) const {
    return std::find(foods_.begin(), foods_.end(), c) != foods_.end();
}

std::vector<char> GameModel::occupancy() const {
    std::vector<char> grid(static_cast<size_t>(config_.width) * config_.height, 0);
    for (const Snake& s : snakes_)
        for (const Coord& c : s.cells()) grid[static_cast<size_t>(c.y) * config_.width + c.x] = 1;
    return grid;
}

std::optional<Snake> GameModel::findSpawn(int playerId) const {
    const Field f = field();
    const std::vector<char> grid = occupancy();
    std::vector<Coord> centers;
    for (int y = 0; y < f.height(); ++y)
        for (int x = 0; x < f.width(); ++x) centers.push_back({x, y});
    std::shuffle(centers.begin(), centers.end(), rng_);

    for (const Coord& c : centers) {
        if (hasFood(c)) continue;
        bool free = true;
        for (int dy = -Limits::kSpawnClearRadius; dy <= Limits::kSpawnClearRadius && free; ++dy)
            for (int dx = -Limits::kSpawnClearRadius; dx <= Limits::kSpawnClearRadius && free; ++dx) {
                Coord p = f.wrap({c.x + dx, c.y + dy});
                if (grid[static_cast<size_t>(p.y) * f.width() + p.x]) free = false;
            }
        if (!free) continue;

        std::array<Direction, 4> dirs{Direction::Up, Direction::Down, Direction::Left, Direction::Right};
        std::shuffle(dirs.begin(), dirs.end(), rng_);
        for (Direction d : dirs) {
            Coord tail = f.step(c, d);
            if (hasFood(tail)) continue;
            return Snake(playerId, {c, tail}, opposite(d));
        }
    }
    return std::nullopt;
}

std::optional<Snake> GameModel::spawnFor(int playerId, std::string& error) const {
    if (static_cast<int>(snakes_.size()) >= Limits::kMaxSnakes) {
        error = "Already 4 snakes playing";
        return std::nullopt;
    }
    auto snake = findSpawn(playerId);
    if (!snake) error = "No free space on the field";
    return snake;
}

bool GameModel::canJoinAsPlayer() const {
    return static_cast<int>(players_.size()) < Limits::kMaxParticipants && nextPlayerId_ < INT_MAX &&
           static_cast<int>(snakes_.size()) < Limits::kMaxSnakes && findSpawn(0).has_value();
}

std::optional<int> GameModel::addPlayer(const std::string& name, const Endpoint& endpoint, NodeRole role,
                                        PlayerStatus status, std::string& error, PlayerType type) {
    if (static_cast<int>(players_.size()) >= Limits::kMaxParticipants) {
        error = "Game is full: max 6 participants";
        return std::nullopt;
    }
    if (nextPlayerId_ >= INT_MAX) {
        error = "Player IDs exhausted";
        return std::nullopt;
    }
    std::optional<Snake> snake;
    if (status == PlayerStatus::Playing) {
        snake = spawnFor(nextPlayerId_, error);
        if (!snake) return std::nullopt;
    }
    const int id = nextPlayerId_++;
    Player p{name, id, endpoint, role, status, 0, type};
    players_.push_back(std::move(p));
    if (snake) snakes_.push_back(std::move(*snake));
    replenishFood();
    return id;
}

void GameModel::removeSnake(int playerId) {
    snakes_.erase(std::remove_if(snakes_.begin(), snakes_.end(),
                                 [&](const Snake& s) { return s.playerId() == playerId; }),
                  snakes_.end());
}

void GameModel::removePlayer(int id) {
    removeSnake(id);
    players_.erase(std::remove_if(players_.begin(), players_.end(), [&](const Player& p) { return p.id == id; }),
                   players_.end());
    replenishFood();
}

void GameModel::setRole(int id, NodeRole role) {
    if (Player* p = find(id)) p->role = role;
}

GameModel::StatusChange GameModel::setStatus(int id, PlayerStatus status, std::string& error) {
    Player* p = find(id);
    if (!p) {
        error = "Unknown player";
        return StatusChange::Rejected;
    }
    if (p->status == status) return StatusChange::Unchanged;
    if (status == PlayerStatus::Viewing) {
        removeSnake(id);
        p->status = PlayerStatus::Viewing;
        replenishFood();
        return StatusChange::Applied;
    }
    auto snake = spawnFor(id, error);
    if (!snake) return StatusChange::Rejected;
    snakes_.push_back(std::move(*snake));
    p->status = PlayerStatus::Playing;
    replenishFood();
    return StatusChange::Applied;
}

void GameModel::steer(int id, Direction direction) {
    const Field f = field();
    for (Snake& s : snakes_)
        if (s.playerId() == id) s.steer(direction, f);
}

bool GameModel::stepSnake(int playerId, Direction direction) {
    const Field f = field();
    size_t idx = snakes_.size();
    for (size_t i = 0; i < snakes_.size(); ++i) {
        if (snakes_[i].playerId() == playerId) {
            idx = i;
            break;
        }
    }
    if (idx >= snakes_.size()) return false;

    Snake& s = snakes_[idx];
    s.steer(direction, f);
    const Coord target = s.nextHead(f);
    const bool food = hasFood(target);
    s.advance(f, food && s.length() < Limits::kMaxSnakeLength);
    if (food) {
        addScore(playerId, 1);
        foods_.erase(std::remove(foods_.begin(), foods_.end(), target), foods_.end());
    }

    const Coord head = s.head();
    bool died = false;
    int sameHeadCount = 0;
    for (size_t j = 0; j < snakes_.size(); ++j) {
        if (j != idx && snakes_[j].head() == head) {
            died = true;
            ++sameHeadCount;
        }
        const auto& cells = snakes_[j].cells();
        for (size_t k = 1; k < cells.size(); ++k) {
            if (cells[k] == head) {
                died = true;
                if (j != idx) addScore(snakes_[j].playerId(), 1);
            }
        }
    }
    if (sameHeadCount > 0) addScore(playerId, sameHeadCount);

    if (died) {
        if (Player* p = find(playerId)) p->status = PlayerStatus::Viewing;
        snakes_.erase(snakes_.begin() + static_cast<std::ptrdiff_t>(idx));
    }
    replenishFood();
    return true;
}

void GameModel::addScore(int playerId, int points) {
    if (points <= 0) return;
    if (Player* p = find(playerId)) {
        long long sum = static_cast<long long>(p->score) + points;
        p->score = static_cast<int>(std::min<long long>(sum, INT_MAX));
    }
}

void GameModel::step() {
    const Field f = field();

    std::vector<Coord> eaten;
    for (Snake& s : snakes_) {
        const Coord target = s.nextHead(f);
        const bool food = hasFood(target);
        s.advance(f, food && s.length() < Limits::kMaxSnakeLength);
        if (food) {
            addScore(s.playerId(), 1);
            eaten.push_back(target);
        }
    }
    foods_.erase(std::remove_if(foods_.begin(), foods_.end(),
                                [&](const Coord& c) {
                                    return std::find(eaten.begin(), eaten.end(), c) != eaten.end();
                                }),
                 foods_.end());

    std::vector<char> dead(snakes_.size(), 0);
    for (size_t i = 0; i < snakes_.size(); ++i) {
        const Coord head = snakes_[i].head();
        int sameHeadCount = 0;
        for (size_t j = 0; j < snakes_.size(); ++j) {
            if (i != j && snakes_[j].head() == head) {
                dead[i] = 1;
                ++sameHeadCount;
            }
            const auto& cells = snakes_[j].cells();
            for (size_t k = 1; k < cells.size(); ++k) {
                if (cells[k] == head) {
                    dead[i] = 1;
                    if (i != j) addScore(snakes_[j].playerId(), 1);
                }
            }
        }
        if (sameHeadCount > 0) addScore(snakes_[i].playerId(), sameHeadCount);
    }

    for (size_t i = snakes_.size(); i-- > 0;) {
        if (!dead[i]) continue;
        if (Player* p = find(snakes_[i].playerId())) p->status = PlayerStatus::Viewing;
        snakes_.erase(snakes_.begin() + static_cast<std::ptrdiff_t>(i));
    }
    replenishFood();
}

int GameModel::nextStateOrder() {
    if (stateOrder_ == INT_MAX) throw std::runtime_error("state_order range exhausted");
    return ++stateOrder_;
}

int GameModel::nextOrderHint() const {
    if (stateOrder_ == INT_MAX) throw std::runtime_error("state_order range exhausted");
    return stateOrder_ + 1;
}

void GameModel::replenishFood() {
    const int target = foodTarget();
    if (static_cast<int>(foods_.size()) >= target) return;
    std::vector<char> grid = occupancy();
    for (const Coord& c : foods_) grid[static_cast<size_t>(c.y) * config_.width + c.x] = 1;
    std::vector<Coord> freeCells;
    for (int y = 0; y < config_.height; ++y)
        for (int x = 0; x < config_.width; ++x)
            if (!grid[static_cast<size_t>(y) * config_.width + x]) freeCells.push_back({x, y});
    while (static_cast<int>(foods_.size()) < target && !freeCells.empty()) {
        std::uniform_int_distribution<size_t> pick(0, freeCells.size() - 1);
        size_t idx = pick(rng_);
        foods_.push_back(freeCells[idx]);
        freeCells[idx] = freeCells.back();
        freeCells.pop_back();
    }
}

void GameModel::restore(std::vector<Player> players, std::vector<Snake> snakes, std::vector<Coord> foods,
                        int stateOrder, int nextPlayerId) {
    players_ = std::move(players);
    snakes_ = std::move(snakes);
    foods_ = std::move(foods);
    stateOrder_ = stateOrder;
    nextPlayerId_ = nextPlayerId;
}