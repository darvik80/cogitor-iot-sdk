#pragma once

#include <cstddef>
#include <type_traits>

namespace cogitor {

template <class T, std::size_t N>
class StaticVector {
public:
    constexpr std::size_t size() const noexcept { return size_; }
    constexpr bool empty() const noexcept { return size_ == 0; }
    constexpr std::size_t capacity() const noexcept { return N; }
    constexpr T* data() noexcept { return data_; }
    constexpr const T* data() const noexcept { return data_; }
    constexpr T* begin() noexcept { return data_; }
    constexpr T* end() noexcept { return data_ + size_; }
    constexpr const T* begin() const noexcept { return data_; }
    constexpr const T* end() const noexcept { return data_ + size_; }
    constexpr T& operator[](std::size_t i) noexcept { return data_[i]; }
    constexpr const T& operator[](std::size_t i) const noexcept { return data_[i]; }

    bool push_back(const T& value) noexcept(std::is_nothrow_copy_assignable_v<T>)
    {
        if (size_ == N) {
            return false;
        }
        data_[size_++] = value;
        return true;
    }

    void pop_back() noexcept
    {
        if (size_ > 0) {
            --size_;
        }
    }

    void clear() noexcept { size_ = 0; }

private:
    T data_[N] = {};
    std::size_t size_ = 0;
};

} // namespace cogitor
