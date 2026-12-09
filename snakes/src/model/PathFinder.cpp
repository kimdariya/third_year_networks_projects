#include "model/PathFinder.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <queue>

namespace PathFinder {

std::optional<Coord> findNearestFood(const GameModel& m, const Coord& origin) {
    const Field f = m.field();
    if (f.width() <= 0 || f.height() <= 0) return std::nullopt;
    const Coord wOrigin = f.wrap(origin);
    std::optional<Coord> best;
    int bestDist = std::numeric_limits<int>::max();
    for (const Coord& food : m.foods()) {
        const Coord wf = f.wrap(food);
        int dx = std::abs(wf.x - wOrigin.x);
        int dy = std::abs(wf.y - wOrigin.y);
        dx = std::min(dx, f.width() - dx);
        dy = std::min(dy, f.height() - dy);
        const int d = dx + dy;
        if (d < bestDist) {
            bestDist = d;
            best = wf;
        }
    }
    return best;
}

std::vector<Coord> computeShortestPathToFood(const GameModel& m, int myId,
                                             Coord& outTargetFood, bool& hasTarget) {
    hasTarget = false;
    std::vector<Coord> path;
    const Snake* meSnake = m.snakeOf(myId);
    if (!meSnake || meSnake->cells().empty() || m.foods().empty()) return path;

    const Field f = m.field();
    const int w = f.width();
    const int h = f.height();
    if (w <= 0 || h <= 0) return path;
    const int total = w * h;
    const Coord start = f.wrap(meSnake->head());

    std::vector<uint8_t> isFood(static_cast<size_t>(total), 0);
    for (const Coord& food : m.foods()) {
        const Coord wf = f.wrap(food);
        isFood[static_cast<size_t>(wf.y * w + wf.x)] = 1;
    }

    std::vector<uint8_t> blocked(static_cast<size_t>(total), 0);
    for (const Snake& s : m.snakes()) {
        const auto& cells = s.cells();
        const size_t limit = cells.size() > 2 ? cells.size() - 1 : cells.size();
        for (size_t i = 0; i < limit; ++i) {
            const Coord c = f.wrap(cells[i]);
            blocked[static_cast<size_t>(c.y * w + c.x)] = 1;
        }
    }
    blocked[static_cast<size_t>(start.y * w + start.x)] = 0;

    std::vector<int> parent(static_cast<size_t>(total), -1);
    std::vector<uint8_t> visited(static_cast<size_t>(total), 0);
    std::queue<Coord> q;

    const int startIdx = start.y * w + start.x;
    visited[static_cast<size_t>(startIdx)] = 1;
    q.push(start);

    const std::array<Direction, 4> dirs{Direction::Up, Direction::Down, Direction::Left, Direction::Right};
    const std::optional<Coord> forbiddenSecond =
        (meSnake->cells().size() >= 2) ? std::optional<Coord>(f.wrap(meSnake->cells()[1])) : std::nullopt;
    int targetIdx = -1;

    while (!q.empty()) {
        const Coord cur = q.front();
        q.pop();
        const int curIdx = cur.y * w + cur.x;
        if (curIdx != startIdx && isFood[static_cast<size_t>(curIdx)]) {
            targetIdx = curIdx;
            outTargetFood = cur;
            hasTarget = true;
            break;
        }
        for (Direction d : dirs) {
            const Coord nxt = f.step(cur, d);
            if (cur == start && forbiddenSecond && nxt == *forbiddenSecond) continue;
            const int nxtIdx = nxt.y * w + nxt.x;
            if (visited[static_cast<size_t>(nxtIdx)] || blocked[static_cast<size_t>(nxtIdx)]) continue;
            visited[static_cast<size_t>(nxtIdx)] = 1;
            parent[static_cast<size_t>(nxtIdx)] = curIdx;
            q.push(nxt);
        }
    }

    if (targetIdx < 0) return path;

    int curIdx = targetIdx;
    while (curIdx != -1 && curIdx != startIdx) {
        path.push_back(Coord{curIdx % w, curIdx / w});
        curIdx = parent[static_cast<size_t>(curIdx)];
    }
    std::reverse(path.begin(), path.end());
    return path;
}

} 
