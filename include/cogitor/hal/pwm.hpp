#pragma once

#include <cstdint>

#include "cogitor/core/result.hpp"

namespace cogitor::hal {

inline constexpr uint16_t kPwmDutyMax = 10000;

/// Duty cycle in basis points: 0..10000 maps to 0..100%.
struct PwmConfig {
    uint32_t frequency_hz = 1000;
    uint16_t duty_bp = 0;
    bool inverted = false;
};

/// Single PWM output channel. begin() configures frequency/duty and leaves the
/// output disabled; callers enable it explicitly after setting direction/safe state.
class Pwm {
public:
    virtual ~Pwm() = default;

    virtual Status begin(const PwmConfig& cfg) = 0;
    virtual Status set_frequency(uint32_t frequency_hz) = 0;
    virtual Status set_duty(uint16_t duty_bp) = 0;
    virtual Status set_enabled(bool enabled) = 0;
};

} // namespace cogitor::hal
