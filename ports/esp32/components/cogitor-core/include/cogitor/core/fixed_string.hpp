#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <type_traits>

namespace cogitor {

template <std::size_t N>
class FixedString {
    static_assert(N <= 65535, "FixedString capacity fits uint16_t");

public:
    static constexpr std::size_t capacity = N;

    constexpr FixedString() noexcept = default;

    bool assign(std::string_view s) noexcept
    {
        if (s.size() > N) {
            return false;
        }
        if (!s.empty()) {
            std::memcpy(data_, s.data(), s.size());
        }
        size_ = static_cast<uint16_t>(s.size());
        data_[size_] = '\0';
        return true;
    }

    bool append(std::string_view s) noexcept
    {
        if (size_ + s.size() > N) {
            return false;
        }
        if (!s.empty()) {
            std::memcpy(data_ + size_, s.data(), s.size());
        }
        size_ = static_cast<uint16_t>(size_ + s.size());
        data_[size_] = '\0';
        return true;
    }

    void clear() noexcept
    {
        size_ = 0;
        data_[0] = '\0';
    }

    constexpr std::string_view view() const noexcept { return {data_, size_}; }
    constexpr const char* c_str() const noexcept { return data_; }
    constexpr std::size_t size() const noexcept { return size_; }
    constexpr bool empty() const noexcept { return size_ == 0; }
    constexpr operator std::string_view() const noexcept { return view(); }

private:
    char data_[N + 1] = {};
    uint16_t size_ = 0;
};

static_assert(std::is_trivially_copyable_v<FixedString<16>>);

} // namespace cogitor
