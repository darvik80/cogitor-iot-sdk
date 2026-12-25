#pragma once

#include <cstdint>

#include "cogitor/hal/pwm.hpp"
#include "cogitor/motor/motor.hpp"

namespace cogitor::motor {

struct ServoMotorConfig {
    hal::PwmConfig pwm{50, 0, false};
    int32_t min_pulse_us = 500;
    int32_t max_pulse_us = 2500;
};

/// PWM servo driven by pulse width in microseconds.
class ServoMotor final : public Motor {
public:
    ServoMotor(hal::Pwm& pwm, const ServoMotorConfig& cfg = {}) noexcept;

    Status begin() override;
    MotorCapability capabilities() const noexcept override;
    Status enable() override;
    void disable() override;
    Status set_velocity(int32_t velocity) override;
    Status set_position(int32_t position) override;
    Status stop(StopMode mode = StopMode::Coast) override;
    Status clear_faults() override;
    void poll(uint32_t now_ms) override;
    MotorStatus status() const noexcept override;

private:
    Status output_off() noexcept;
    Status apply_pulse(int32_t pulse_us) noexcept;
    void latch_fault(MotorFault fault) noexcept;

    hal::Pwm& pwm_;
    ServoMotorConfig cfg_{};
    bool begun_ = false;
    bool enabled_ = false;
    MotorMode mode_ = MotorMode::Idle;
    MotorFault faults_ = MotorFault::None;
    int32_t position_ = 0;
    int32_t target_ = 0;
    uint16_t duty_bp_ = 0;
};

} // namespace cogitor::motor
