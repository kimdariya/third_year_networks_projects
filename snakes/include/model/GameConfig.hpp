#pragma once
#include "common/Constants.hpp"

struct GameConfig {
    int width = Limits::kDefaultWidth;
    int height = Limits::kDefaultHeight;
    int foodStatic = Limits::kDefaultFoodStatic;
    int stateDelayMs = Limits::kDefaultStateDelayMs;

    bool valid() const {
        return width >= Limits::kMinFieldSize && width <= Limits::kMaxFieldSize &&
               height >= Limits::kMinFieldSize && height <= Limits::kMaxFieldSize &&
               foodStatic >= Limits::kMinFoodStatic && foodStatic <= Limits::kMaxFoodStatic &&
               stateDelayMs >= Limits::kMinStateDelayMs && stateDelayMs <= Limits::kMaxStateDelayMs;
    }
};
