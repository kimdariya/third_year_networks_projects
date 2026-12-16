#include "model/Snake.hpp"
#include <algorithm>
#include <stdexcept>
#include "common/Constants.hpp"

Snake::Snake(int playerId, std::deque<Coord> cells, Direction direction)
    : playerId_(playerId), cells_(std::move(cells)), direction_(direction) {
    const int n = static_cast<int>(cells_.size());
    if (n < Limits::kMinSnakeLength || n > Limits::kMaxSnakeLength)
        throw std::invalid_argument("Invalid snake length");
}

bool Snake::occupies(const Coord& c) const {
    return std::find(cells_.begin(), cells_.end(), c) != cells_.end();
}

bool Snake::steer(Direction d, const Field& field) {
    if (field.step(head(), d) == cells_[1]) return false;
    pending_ = d;
    return true;
}

Direction Snake::effectiveDirection(const Field& field) const {
    if (pending_ && field.step(head(), *pending_) != cells_[1]) return *pending_;
    return direction_;
}

Coord Snake::nextHead(const Field& field) const {
    return field.step(head(), effectiveDirection(field));
}

void Snake::advance(const Field& field, bool grow) {
    direction_ = effectiveDirection(field);
    pending_.reset();
    cells_.push_front(field.step(head(), direction_));
    if (!grow) cells_.pop_back();
}
