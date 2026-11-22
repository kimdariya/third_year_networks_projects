#pragma once
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>

class Buffer {
public:
    static constexpr size_t Capacity = 128 * 1024;

    size_t size() const { return end_ - begin_; } 
    size_t space() const { return Capacity - size(); }
    bool empty() const { return begin_ == end_; }
    const uint8_t* data() const { return buf_ + begin_; }

    void consume(size_t n) {
        begin_ += n;
        if (begin_ == end_) begin_ = end_ = 0;
    }

    void append(const void* p, size_t n) {
        compact();
        if (n > space()) return;
        std::memcpy(buf_ + end_, p, n);
        end_ += n;
    }

    uint8_t* writePtr() {
        compact();
        return buf_ + end_;
    }
    void commit(size_t n) {
        if (n > space()) return;
        end_ += n;
    }

private:
    void compact() {
        if (begin_ > 0) {
            std::memmove(buf_, buf_ + begin_, end_ - begin_);
            end_ -= begin_;
            begin_ = 0;
        }
    }

    uint8_t buf_[Capacity];
    size_t begin_ = 0, end_ = 0;
};