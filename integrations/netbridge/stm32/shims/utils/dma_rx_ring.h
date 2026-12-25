#pragma once

#include <cstdint>

class DmaRxRing {
public:
    static constexpr uint16_t kCapacity = 16384;

    explicit DmaRxRing(volatile uint8_t* storage) noexcept : buf_(storage) {}

    volatile uint8_t* buffer() { return buf_; }
    constexpr uint16_t capacity() const { return kCapacity; }

    void reset()
    {
        head_ = 0;
        tail_ = 0;
        pos_ = 0;
        dropped_ = 0;
    }

    void sync(uint16_t remaining, bool full_lap)
    {
        const uint16_t pos = static_cast<uint16_t>((kCapacity - remaining) & kMask);
        uint32_t delta = (static_cast<uint32_t>(pos) + kCapacity - pos_) & kMask;
        if (delta == 0 && full_lap) {
            delta = kCapacity;
        }
        head_ = head_ + delta;
        pos_ = pos;
    }

    bool pop(char& out)
    {
        const uint32_t head = head_;
        if (head - tail_ > kCapacity) {
            dropped_ += (head - tail_) - kCapacity;
            tail_ = head - kCapacity;
        }
        if (head == tail_) {
            return false;
        }
        out = static_cast<char>(buf_[tail_ & kMask]);
        tail_ = tail_ + 1u;
        return true;
    }

    uint16_t used() const
    {
        const uint32_t n = head_ - tail_;
        return static_cast<uint16_t>(n > kCapacity ? kCapacity : n);
    }

    bool empty() const { return head_ == tail_; }
    uint32_t dropped() const { return dropped_; }

private:
    static constexpr uint16_t kMask = kCapacity - 1u;

    volatile uint8_t* const buf_;
    volatile uint32_t head_ = 0;
    volatile uint32_t tail_ = 0;
    uint16_t pos_ = 0;
    uint32_t dropped_ = 0;
};
