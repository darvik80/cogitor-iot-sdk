#pragma once

#include <cstdint>
#include <limits>

namespace cogitor::motor::detail {

inline constexpr int64_t kI64Min = std::numeric_limits<int64_t>::min();
inline constexpr int64_t kI64Max = std::numeric_limits<int64_t>::max();

constexpr int64_t clamp_i64(int64_t value, int64_t lo, int64_t hi) noexcept
{
    return value < lo ? lo : (value > hi ? hi : value);
}

constexpr int32_t clamp_i32(int64_t value) noexcept
{
    if (value > std::numeric_limits<int32_t>::max()) {
        return std::numeric_limits<int32_t>::max();
    }
    if (value < std::numeric_limits<int32_t>::min()) {
        return std::numeric_limits<int32_t>::min();
    }
    return static_cast<int32_t>(value);
}

constexpr int64_t sat_add(int64_t a, int64_t b) noexcept
{
    if (b > 0 && a > kI64Max - b) {
        return kI64Max;
    }
    if (b < 0 && a < kI64Min - b) {
        return kI64Min;
    }
    return a + b;
}

constexpr int64_t sat_mul(int64_t a, int64_t b) noexcept
{
    if (a == 0 || b == 0) {
        return 0;
    }
    if (a > 0) {
        if (b > 0) {
            if (a > kI64Max / b) {
                return kI64Max;
            }
        } else if (b < kI64Min / a) {
            return kI64Min;
        }
    } else {
        if (b > 0) {
            if (a < kI64Min / b) {
                return kI64Min;
            }
        } else if (a != 0 && b < kI64Max / a) {
            return kI64Max;
        }
    }
    return a * b;
}

constexpr int64_t abs_i64(int64_t value) noexcept
{
    if (value == kI64Min) {
        return kI64Max;
    }
    return value < 0 ? -value : value;
}

} // namespace cogitor::motor::detail
