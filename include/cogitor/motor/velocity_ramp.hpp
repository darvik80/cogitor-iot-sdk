#pragma once

#include <cstdint>

#include "cogitor/core/result.hpp"

namespace cogitor::motor {

/// Linear acceleration limiter in units/s and units/s^2. max_accel == 0 means
/// the current value snaps to the target on every update.
class VelocityRamp {
public:
    VelocityRamp() noexcept = default;
    explicit VelocityRamp(int32_t max_accel) noexcept : max_accel_(max_accel) {}

    Status configure(int32_t max_accel) noexcept;
    void set_target(int32_t target) noexcept { target_ = target; }
    void snap(int32_t value) noexcept;
    int32_t update(uint32_t dt_ms) noexcept;

    int32_t current() const noexcept { return current_; }
    int32_t target() const noexcept { return target_; }
    int32_t max_accel() const noexcept { return max_accel_; }

private:
    int32_t current_ = 0;
    int32_t target_ = 0;
    int32_t max_accel_ = 0;
};

} // namespace cogitor::motor
