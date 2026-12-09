#pragma once
#include "common/Endpoint.hpp"
#include "net/UdpSocket.hpp"
#include "snakes.pb.h"

class MulticastListener {
public:
    MulticastListener();
    int fd() const { return socket_.fd(); }
    bool receive(Endpoint& from, snakes::v2::GameMessage& message);

private:
    UdpSocket socket_;
};
