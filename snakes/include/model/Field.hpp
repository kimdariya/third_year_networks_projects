#pragma once
#include "model/Types.hpp"

class Field {
public:
    Field(int width, int height) : w_(width), h_(height) {}
    int width() const { return w_; }
    int height() const { return h_; }

    Coord wrap(Coord c) const { return {((c.x % w_) + w_) % w_, ((c.y % h_) + h_) % h_}; }
    Coord step(Coord c, Direction d) const {
        Coord u = unitOf(d);
        return wrap({c.x + u.x, c.y + u.y});
    }
    bool contains(Coord c) const { return c.x >= 0 && c.y >= 0 && c.x < w_ && c.y < h_; }

    Coord unitBetween(Coord a, Coord b) const {
        return {axis(b.x - a.x, w_), axis(b.y - a.y, h_)};
    }

private:
    static int axis(int d, int n) {
        if (d == 0) return 0;
        if (d == 1 || d == -(n - 1)) return 1;
        if (d == -1 || d == n - 1) return -1;
        return 0;
    }
    int w_, h_;
};
