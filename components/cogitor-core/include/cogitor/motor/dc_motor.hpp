#pragma once

#include <cstdint>

#include "cogitor/hal/encoder.hpp"
#include "cogitor/hal/gpio.hpp"
#include "cogitor/hal/pwm.hpp"
#include "cogitor/motor/motor.hpp"
#include "cogitor/motor/pid.hpp"
#include "cogitor/motor/velocity_ramp.hpp"

namespace cogitor::motor {

struct DcMotorConfig {
    hal::PwmConfig pwm{1000, 0, false};
    hal::EncoderConfig encoder{};
    uint16_t max_duty_bp = hal::kPwmDutyMax;
    int32_t max_velocity_cps = 1000;
    int32_t max_accel_cps2 = 0;
    int32_t position_tolerance = 0;
    int32_t velocity_tolerance_cps = 0;
    bool enable_inverted = false;
    PidConfig velocity_pid{};
    PidConfig position_pid{};
};

/// Brushed DC motor over an H-bridge: PWM drives EN, IN1/IN2 set direction.
/// An optional encoder enables closed-loop velocity and position control.
class DcMotor final : public Motor {
public:
    DcMotor(hal::Pwm& pwm, hal::Gpio& in1, hal::Gpio& in2,
            hal::Encoder* encoder = nullptr, hal::Gpio* enable = nullptr,
            const DcMotorConfig& cfg = {}) noexcept;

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
    Status apply_duty(int32_t signed_duty) noexcept;
    Status apply_brake() noexcept;
    Status power_off() noexcept;
    void write_enable_pin(bool active) noexcept;
    void latch_fault(MotorFault fault) noexcept;
    int32_t open_loop_duty(int32_t velocity_cps) const noexcept;
    Status update_velocity_loop(uint32_t dt_ms) noexcept;
    Status update_position_loop(uint32_t dt_ms) noexcept;

    hal::Pwm& pwm_;
    hal::Gpio& in1_;
    hal::Gpio& in2_;
    hal::Encoder* encoder_ = nullptr;
    hal::Gpio* enable_pin_ = nullptr;
    DcMotorConfig cfg_{};

    Pid velocity_pid_{};
    Pid position_pid_{};
    VelocityRamp ramp_{};

    bool begun_ = false;
    bool enabled_ = false;
    bool has_poll_ = false;
    bool hold_ = false;
    MotorMode mode_ = MotorMode::Idle;
    MotorFault faults_ = MotorFault::None;
    int32_t position_ = 0;
    int32_t last_encoder_position_ = 0;
    int32_t velocity_ = 0;
    int32_t target_velocity_ = 0;
    int32_t target_position_ = 0;
    int32_t output_duty_ = 0;
    uint32_t last_poll_ms_ = 0;
};

} // namespace cogitor::motor
