#pragma once
#include <cstddef>
#include <cstdint>
#include "common/Clock.hpp"

namespace Limits {
constexpr int kMaxParticipants = 6;
constexpr int kMaxSnakes = 4;
constexpr int kMinSnakeLength = 2;
constexpr int kMaxSnakeLength = 32;
constexpr int kMaxPlayerNameBytes = 24;
constexpr int kMaxGameNameBytes = 32;
constexpr int kMaxErrorBytes = 128;
constexpr int kMinFieldSize = 10;
constexpr int kMaxFieldSize = 100;
constexpr int kDefaultWidth = 40;
constexpr int kDefaultHeight = 30;
constexpr int kMinFoodStatic = 0;
constexpr int kMaxFoodStatic = 10;
constexpr int kDefaultFoodStatic = 1;
constexpr int kMinStateDelayMs = 100;
constexpr int kMaxStateDelayMs = 3000;
constexpr int kDefaultStateDelayMs = 1000;
constexpr int kSpawnClearRadius = 2;
constexpr size_t kMaxLobbyEntries = 9;
}

namespace Protocol {
constexpr uint32_t kVersion = 2;
constexpr size_t kMaxDatagramBytes = 1200;
constexpr int kMinPort = 1;
constexpr int kMaxPort = 65535;
constexpr uint32_t kMulticastGroup = (239u << 24) | (192u << 16) | (0u << 8) | 4u;
constexpr uint16_t kMulticastPort = 9193;
constexpr Millis kRetryMs = 100;
constexpr Millis kLinkTimeoutMs = 1000;
constexpr Millis kAnnounceMs = 1000;
constexpr Millis kAnnounceTtlMs = 3000;
constexpr Millis kDiscoverMs = 1000;
constexpr Millis kJoinTimeoutMs = 5000;
constexpr Millis kJoinReannounceMs = 3000;
constexpr int64_t kDedupWindow = 1024;
constexpr size_t kMaxPendingPerPeer = 64;
constexpr size_t kMaxKnownEndpoints = 32;
}

namespace CourseServer {
constexpr const char* kHost = "snakes.ippolitov.me";
constexpr uint16_t kPort = 9193;
}
