#pragma once

enum class Direction { Up = 1, Down = 2, Left = 3, Right = 4 };
enum class NodeRole { Normal = 0, Master = 1, Deputy = 2 };
enum class PlayerStatus { Playing = 0, Viewing = 1 };
enum class PlayerType { Human = 0, Robot = 1 };

struct Coord {
    int x = 0;
    int y = 0;
    bool operator==(const Coord& o) const { return x == o.x && y == o.y; }
    bool operator!=(const Coord& o) const { return !(*this == o); }
    bool operator<(const Coord& o) const { return x < o.x || (x == o.x && y < o.y); }
};

inline Direction opposite(Direction d) {
    switch (d) {
        case Direction::Up: return Direction::Down;
        case Direction::Down: return Direction::Up;
        case Direction::Left: return Direction::Right;
        default: return Direction::Left;
    }
}

inline Coord unitOf(Direction d) {
    switch (d) {
        case Direction::Up: return {0, -1};
        case Direction::Down: return {0, 1};
        case Direction::Left: return {-1, 0};
        default: return {1, 0};
    }
}
