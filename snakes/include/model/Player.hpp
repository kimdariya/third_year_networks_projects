#pragma once
#include <string>
#include "common/Endpoint.hpp"
#include "model/Types.hpp"

struct Player {
    std::string name;
    int id = 0;
    Endpoint endpoint;
    NodeRole role = NodeRole::Normal;
    PlayerStatus status = PlayerStatus::Playing;
    int score = 0;
    PlayerType type = PlayerType::Human;
};
