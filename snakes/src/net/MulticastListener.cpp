#include "net/MulticastListener.hpp"
#include "common/Constants.hpp"

MulticastListener::MulticastListener() {
    socket_.bindAny(Protocol::kMulticastPort, true);
    socket_.joinGroup(Protocol::kMulticastGroup);
}

bool MulticastListener::receive(Endpoint& from, snakes::v2::GameMessage& message) {
    std::string data;
    while (socket_.receive(from, data)) {
        if (data.size() > Protocol::kMaxDatagramBytes || !message.ParseFromString(data)) continue;
        if (message.protocol_version() != Protocol::kVersion || !message.has_announcement()) continue;
        return true;
    }
    return false;
}
