#pragma once

#include <cstddef>
#include <type_traits>

namespace cogitor {

template <class T, std::size_t N>
class RingBuffer {
    static_assert(N > 0, "RingBuffer capacity");

public:
    constexpr std::size_t size() const noexcept { return count_; }
    constexpr std::size_t capacity() const noexcept { return N; }
    constexpr bool empty() const noexcept { return count_ == 0; }
    constexpr bool full() const noexcept { return count_ == N; }

    bool push(const T& value) noexcept(std::is_nothrow_copy_assignable_v<T>)
    {
        if (count_ == N) {
            return false;
        }
        data_[tail_] = value;
        tail_ = (tail_ + 1) % N;
        ++count_;
        return true;
    }

    bool pop(T& out) noexcept(std::is_nothrow_copy_assignable_v<T>)
    {
        if (count_ == 0) {
            return false;
        }
        out = data_[head_];
        head_ = (head_ + 1) % N;
        --count_;
        return true;
    }

    void clear() noexcept
    {
        head_ = 0;
        tail_ = 0;
        count_ = 0;
    }

private:
    T data_[N] = {};
    std::size_t head_ = 0;
    std::size_t tail_ = 0;
    std::size_t count_ = 0;
};

} // namespace cogitor
