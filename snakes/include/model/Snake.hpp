#pragma once
#include <deque>
#include <optional>
#include "model/Field.hpp"
#include "model/Types.hpp"

class Snake {
public:
    Snake(int playerId, std::deque<Coord> cells, Direction direction);

    int playerId() const { return playerId_; }
    const std::deque<Coord>& cells() const { return cells_; }
    const Coord& head() const { return cells_.front(); }
    Direction direction() const { return direction_; }
    int length() const { return static_cast<int>(cells_.size()); }
    bool occupies(const Coord& c) const;

    bool steer(Direction d, const Field& field);
    Coord nextHead(const Field& field) const;
    void advance(const Field& field, bool grow);

private:
    Direction effectiveDirection(const Field& field) const;

    int playerId_;
    std::deque<Coord> cells_;
    Direction direction_;
    std::optional<Direction> pending_;
};
