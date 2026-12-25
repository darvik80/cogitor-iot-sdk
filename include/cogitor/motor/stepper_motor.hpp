#pragma once

#include <cstdint>

#include "cogitor/hal/gpio.hpp"
#include "cogitor/hal/pwm.hpp"
#include "cogitor/motor/motor.hpp"
#include "cogitor/motor/velocity_ramp.hpp"

namespace cogitor::motor {

struct StepperMotorConfig {
    hal::PwmConfig step_pwm{1000, 0, false};
    uint16_t step_duty_bp = 5000;
    int32_t max_velocity_sps = 1000;
    int32_t max_accel_sps2 = 0;
    bool invert_direction = false;
    bool enable_inverted = false;
};

/// Step/dir stepper driver. STEP is a PWM channel whose frequency is the
/// step rate, DIR is a GPIO; position is tracked from emitted step pulses.
class StepperMotor final : public Motor {
public:
    StepperMotor(hal::Pwm& step_pwm, hal::Gpio& dir, hal::Gpio* enable = nullptr,
                 const StepperMotorConfig& cfg = {}) noexcept;

    Status begin() override;
    MotorCapability capabilities() const noexcept override;
    Status enable() override;
    void disable() override;
    Status set_velocity(int32_t velocity) override;
    Status set_position(int32_t position) override;
    Status stop(StopMode mode = StopMode::Coast) override;
    Status home() override;
    Status clear_faults() override;
    void poll(uint32_t now_ms) override;
    MotorStatus status() const noexcept override;

private:
    Status output_off() noexcept;
    Status power_off() noexcept;
    void write_enable_pin(bool active) noexcept;
    void write_direction(int8_t sign) noexcept;
    void latch_fault(MotorFault fault) noexcept;
    Status start_step_output(int8_t sign, uint32_t frequency_hz) noexcept;
    int32_t position_target_velocity(int64_t remaining) const noexcept;

    hal::Pwm& step_pwm_;
    hal::Gpio& dir_;
    hal::Gpio* enable_pin_ = nullptr;
    StepperMotorConfig cfg_{};

    VelocityRamp ramp_{};
    bool begun_ = false;
    bool enabled_ = false;
    bool has_poll_ = false;
    MotorMode mode_ = MotorMode::Idle;
    MotorFault faults_ = MotorFault::None;
    int32_t position_ = 0;
    int32_t target_velocity_ = 0;
    int32_t target_position_ = 0;
    int32_t current_velocity_ = 0;
    int32_t frequency_hz_ = 0;
    int8_t direction_ = 0;
    int64_t step_accum_milli_ = 0;
    uint32_t last_poll_ms_ = 0;
    uint16_t duty_bp_ = 0;
};

} // namespace cogitor::motor
