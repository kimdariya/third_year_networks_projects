#pragma once
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include "common/Constants.hpp"
#include "common/Endpoint.hpp"
#include "model/GameConfig.hpp"
#include "model/Player.hpp"

struct GameEntry {
    std::string name;
    Endpoint master;
    std::vector<Player> players;
    GameConfig config;
    bool canJoin = true;
    Millis lastSeen = 0;

    int masterId() const {
        for (const Player& p : players)
            if (p.role == NodeRole::Master) return p.id;
        return 0;
    }
};

class GameCatalog {
public:
    void update(GameEntry entry, Millis now) {
        entry.lastSeen = now;
        games_[{entry.name, entry.master}] = std::move(entry);
    }

    void expire(Millis now) {
        for (auto it = games_.begin(); it != games_.end();) {
            if (now - it->second.lastSeen > Protocol::kAnnounceTtlMs) it = games_.erase(it);
            else ++it;
        }
    }

    std::vector<GameEntry> list() const {
        std::vector<GameEntry> result;
        for (const auto& kv : games_) result.push_back(kv.second);
        return result;
    }

    std::optional<GameEntry> findOtherMaster(const std::string& name, const Endpoint& exclude) const {
        for (const auto& kv : games_)
            if (kv.second.name == name && kv.second.master != exclude) return kv.second;
        return std::nullopt;
    }

private:
    std::map<std::pair<std::string, Endpoint>, GameEntry> games_;
};
