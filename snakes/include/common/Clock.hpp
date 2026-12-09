#pragma once
#include <chrono>
#include <cstdint>

using Millis = int64_t;

class Clock {
public:
    static Millis now() {
        using namespace std::chrono;
        return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
    }
};
