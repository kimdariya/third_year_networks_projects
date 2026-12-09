#pragma once
#include <string>
#include "common/Constants.hpp"

struct AppSettings {
    std::string serverHost = CourseServer::kHost;
    uint16_t serverPort = CourseServer::kPort;
    std::string playerName = "Player";

    static AppSettings fromArgs(int argc, char** argv) {
        AppSettings s;
        for (int i = 1; i + 1 < argc; ++i) {
            std::string arg = argv[i];
            if (arg == "--name") {
                if (!std::string(argv[i + 1]).empty() && std::string(argv[i + 1]).size() <= Limits::kMaxPlayerNameBytes) {
                    s.playerName = argv[i + 1];
                }
                continue;
            }
            if (arg != "--server") continue;
            std::string v = argv[i + 1];
            auto colon = v.rfind(':');
            if (colon == std::string::npos) continue;
            try {
                s.serverHost = v.substr(0, colon);
                int port = std::stoi(v.substr(colon + 1));
                if (port >= Protocol::kMinPort && port <= Protocol::kMaxPort) {
                    s.serverPort = static_cast<uint16_t>(port);
                }
            } catch (...) {
            }
        }
        return s;
    }
};
