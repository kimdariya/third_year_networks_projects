#pragma once
#include <optional>
#include <vector>
#include "model/GameModel.hpp"

namespace PathFinder {
    std::optional<Coord> findNearestFood(const GameModel& m, const Coord& origin);
    std::vector<Coord> computeShortestPathToFood(const GameModel& m, int myId, Coord& outTargetFood, bool& hasTarget);
}
