#include "cogitor/motor/stepper_motor.hpp"

#include <limits>

#include "util.hpp"

namespace cogitor::motor {

using detail::abs_i64;
using detail::clamp_i32;

namespace {

uint32_t isqrt_u64(uint64_t value) noexcept
{
    uint64_t result = 0;
    uint64_t bit = 1ull << 62;
    while (bit > value) {
        bit >>= 2;
    }
    while (bit != 0u) {
        if (value >= result + bit) {
            value -= result + bit;
            result = (result >> 1) + bit;
        } else {
            result >>= 1;
        }
        bit >>= 2;
    }
    return result > std::numeric_limits<uint32_t>::max()
               ? std::numeric_limits<uint32_t>::max()
               : static_cast<uint32_t>(result);
}

} // namespace

StepperMotor::StepperMotor(hal::Pwm& step_pwm, hal::Gpio& dir, hal::Gpio* enable,
                           const StepperMotorConfig& cfg) noexcept
    : step_pwm_(step_pwm), dir_(dir), enable_pin_(enable), cfg_(cfg)
{
}

Status StepperMotor::begin()
{
    begun_ = false;
    enabled_ = false;
    has_poll_ = false;
    mode_ = MotorMode::Idle;
    faults_ = MotorFault::None;
    position_ = 0;
    target_velocity_ = 0;
    target_position_ = 0;
    current_velocity_ = 0;
    frequency_hz_ = 0;
    direction_ = 0;
    step_accum_milli_ = 0;
    last_poll_ms_ = 0;
    duty_bp_ = 0;

    if (cfg_.max_velocity_sps <= 0 || cfg_.max_accel_sps2 < 0 ||
        cfg_.step_duty_bp == 0 || cfg_.step_duty_bp > hal::kPwmDutyMax ||
        cfg_.step_pwm.frequency_hz == 0u) {
        return Status::InvalidArg;
    }
    if (ramp_.configure(cfg_.max_accel_sps2) != Status::Ok) {
        return Status::InvalidArg;
    }

    hal::PwmConfig pc = cfg_.step_pwm;
    pc.duty_bp = 0;
    Status st = step_pwm_.begin(pc);
    if (st != Status::Ok) {
        return st;
    }
    st = step_pwm_.set_duty(cfg_.step_duty_bp);
    if (st != Status::Ok) {
        latch_fault(MotorFault::Driver);
        return st;
    }
    st = step_pwm_.set_enabled(false);
    if (st != Status::Ok) {
        return st;
    }
    write_direction(1);
    write_enable_pin(false);
    begun_ = true;
    return Status::Ok;
}

MotorCapability StepperMotor::capabilities() const noexcept
{
    return MotorCapability::Velocity | MotorCapability::Position |
           MotorCapability::Homing;
}

void StepperMotor::write_enable_pin(bool active) noexcept
{
    if (enable_pin_ != nullptr) {
        enable_pin_->write(active != cfg_.enable_inverted);
    }
}

void StepperMotor::write_direction(int8_t sign) noexcept
{
    const bool forward = sign >= 0;
    dir_.write(forward != cfg_.invert_direction);
}

void StepperMotor::latch_fault(MotorFault fault) noexcept
{
    faults_ |= fault;
    enabled_ = false;
    mode_ = MotorMode::Idle;
    target_velocity_ = 0;
    target_position_ = 0;
    current_velocity_ = 0;
    frequency_hz_ = 0;
    direction_ = 0;
    step_accum_milli_ = 0;
    duty_bp_ = 0;
    ramp_.snap(0);
    write_enable_pin(false);
    (void)step_pwm_.set_enabled(false);
}

Status StepperMotor::output_off() noexcept
{
    const Status duty = step_pwm_.set_duty(0);
    const Status off = step_pwm_.set_enabled(false);
    duty_bp_ = 0;
    frequency_hz_ = 0;
    current_velocity_ = 0;
    direction_ = 0;
    step_accum_milli_ = 0;
    if (duty != Status::Ok) {
        latch_fault(MotorFault::Driver);
        return duty;
    }
    if (off != Status::Ok) {
        latch_fault(MotorFault::Driver);
        return off;
    }
    return Status::Ok;
}

Status StepperMotor::power_off() noexcept
{
    const Status st = output_off();
    write_enable_pin(false);
    enabled_ = false;
    mode_ = MotorMode::Idle;
    target_velocity_ = 0;
    target_position_ = 0;
    ramp_.snap(0);
    return st;
}

Status StepperMotor::enable()
{
    if (!begun_) {
        return Status::Closed;
    }
    if (faults_ != MotorFault::None) {
        return Status::Busy;
    }
    if (enabled_) {
        return Status::Ok;
    }
    Status st = step_pwm_.set_duty(cfg_.step_duty_bp);
    if (st == Status::Ok) {
        st = step_pwm_.set_enabled(false);
    }
    if (st != Status::Ok) {
        latch_fault(MotorFault::Driver);
        return st;
    }
    write_enable_pin(true);
    enabled_ = true;
    mode_ = MotorMode::Idle;
    current_velocity_ = 0;
    frequency_hz_ = 0;
    direction_ = 0;
    step_accum_milli_ = 0;
    duty_bp_ = 0;
    ramp_.snap(0);
    return Status::Ok;
}

void StepperMotor::disable()
{
    if (!begun_) {
        return;
    }
    (void)power_off();
}

Status StepperMotor::set_velocity(int32_t velocity)
{
    if (!begun_) {
        return Status::Closed;
    }
    if (faults_ != MotorFault::None) {
        return Status::Busy;
    }
    if (!enabled_) {
        return Status::Closed;
    }
    if (velocity == 0) {
        return stop(StopMode::Coast);
    }
    if (static_cast<int64_t>(velocity) > cfg_.max_velocity_sps ||
        static_cast<int64_t>(velocity) < -static_cast<int64_t>(cfg_.max_velocity_sps)) {
        return Status::InvalidArg;
    }

    if (mode_ != MotorMode::Velocity) {
        if (mode_ == MotorMode::Idle) {
            ramp_.snap(current_velocity_);
        }
        ramp_.set_target(velocity);
    } else {
        ramp_.set_target(velocity);
    }
    mode_ = MotorMode::Velocity;
    target_velocity_ = velocity;
    target_position_ = 0;
    return Status::Ok;
}

Status StepperMotor::set_position(int32_t position)
{
    if (!begun_) {
        return Status::Closed;
    }
    if (faults_ != MotorFault::None) {
        return Status::Busy;
    }
    if (!enabled_) {
        return Status::Closed;
    }
    if (position == position_) {
        (void)output_off();
        mode_ = MotorMode::Idle;
        target_velocity_ = 0;
        target_position_ = position;
        ramp_.snap(0);
        return Status::Ok;
    }

    if (mode_ != MotorMode::Position) {
        mode_ = MotorMode::Position;
    }
    ramp_.set_target(0);
    target_velocity_ = 0;
    target_position_ = position;
    return Status::Ok;
}

Status StepperMotor::stop(StopMode mode)
{
    if (!begun_) {
        return Status::Closed;
    }
    switch (mode) {
    case StopMode::Coast: {
        const Status st = power_off();
        return st;
    }
    case StopMode::Brake:
        return Status::Unsupported;
    case StopMode::Hold:
        if (faults_ != MotorFault::None) {
            return Status::Busy;
        }
        if (!enabled_) {
            return Status::Closed;
        }
        mode_ = MotorMode::Idle;
        target_velocity_ = 0;
        target_position_ = 0;
        ramp_.snap(0);
        current_velocity_ = 0;
        frequency_hz_ = 0;
        direction_ = 0;
        step_accum_milli_ = 0;
        duty_bp_ = 0;
        const Status st = step_pwm_.set_enabled(false);
        if (st != Status::Ok) {
            latch_fault(MotorFault::Driver);
        }
        return st;
    }
    return Status::InvalidArg;}

Status StepperMotor::home()
{
    if (!begun_) {
        return Status::Closed;
    }
    if (faults_ != MotorFault::None) {
        return Status::Busy;
    }
    const Status st = output_off();
    if (st != Status::Ok) {
        return st;
    }
    position_ = 0;
    target_position_ = 0;
    target_velocity_ = 0;
    mode_ = MotorMode::Idle;
    ramp_.snap(0);
    has_poll_ = false;
    return Status::Ok;
}

Status StepperMotor::clear_faults()
{
    if (!begun_) {
        return Status::Closed;
    }
    faults_ = MotorFault::None;
    enabled_ = false;
    mode_ = MotorMode::Idle;
    target_velocity_ = 0;
    target_position_ = 0;
    current_velocity_ = 0;
    frequency_hz_ = 0;
    direction_ = 0;
    step_accum_milli_ = 0;
    duty_bp_ = 0;
    ramp_.snap(0);
    write_enable_pin(false);
    return output_off();
}

int32_t StepperMotor::position_target_velocity(int64_t remaining) const noexcept
{
    if (remaining == 0) {
        return 0;
    }
    const int8_t sign = remaining > 0 ? 1 : -1;
    const uint64_t dist = static_cast<uint64_t>(abs_i64(remaining));
    int64_t limit = cfg_.max_velocity_sps;
    if (cfg_.max_accel_sps2 > 0) {
        const uint64_t brake =
            isqrt_u64(2ull * static_cast<uint64_t>(cfg_.max_accel_sps2) * dist);
        if (brake < static_cast<uint64_t>(limit)) {
            limit = static_cast<int64_t>(brake);
        }
        if (limit == 0) {
            limit = 1;
        }
    }
    return sign > 0 ? static_cast<int32_t>(limit) : -static_cast<int32_t>(limit);
}

Status StepperMotor::start_step_output(int8_t sign, uint32_t frequency_hz) noexcept
{
    if (frequency_hz == 0u) {
        return output_off();
    }
    Status st = step_pwm_.set_enabled(false);
    if (st != Status::Ok) {
        latch_fault(MotorFault::Driver);
        return st;
    }
    write_direction(sign);
    st = step_pwm_.set_frequency(frequency_hz);
    if (st != Status::Ok) {
        latch_fault(MotorFault::Driver);
        return st;
    }
    st = step_pwm_.set_duty(cfg_.step_duty_bp);
    if (st != Status::Ok) {
        latch_fault(MotorFault::Driver);
        return st;
    }
    st = step_pwm_.set_enabled(true);
    if (st != Status::Ok) {
        latch_fault(MotorFault::Driver);
        return st;
    }
    direction_ = sign;
    frequency_hz_ = static_cast<int32_t>(frequency_hz);
    duty_bp_ = cfg_.step_duty_bp;
    return Status::Ok;
}

void StepperMotor::poll(uint32_t now_ms)
{
    if (!begun_ || faults_ != MotorFault::None) {
        return;
    }
    if (!has_poll_) {
        last_poll_ms_ = now_ms;
        has_poll_ = true;
        return;
    }
    const uint32_t dt_ms = now_ms - last_poll_ms_;
    if (dt_ms == 0u) {
        return;
    }
    last_poll_ms_ = now_ms;
    if (!enabled_) {
        return;
    }

    bool reached_target = false;
    if (current_velocity_ != 0 && frequency_hz_ > 0) {
        step_accum_milli_ +=
            static_cast<int64_t>(dt_ms) * static_cast<int64_t>(frequency_hz_);
        int64_t steps = step_accum_milli_ / 1000;
        step_accum_milli_ %= 1000;
        if (steps > 0) {
            if (mode_ == MotorMode::Position) {
                const int64_t remaining =
                    static_cast<int64_t>(target_position_) - position_;
                const bool toward = (remaining > 0 && direction_ > 0) ||
                                    (remaining < 0 && direction_ < 0);
                if (toward && steps >= abs_i64(remaining)) {
                    const int64_t applied = remaining;
                    position_ = target_position_;
                    reached_target = true;
                    step_accum_milli_ = 0;
                    (void)applied;
                } else {
                    position_ = clamp_i32(
                        static_cast<int64_t>(position_) + direction_ * steps);
                    if (!toward) {
                        reached_target = false;
                    }
                }
            } else {
                position_ = clamp_i32(static_cast<int64_t>(position_) +
                                      direction_ * steps);
            }
        }
    }

    if (reached_target) {
        (void)output_off();
        ramp_.snap(0);
        target_velocity_ = 0;
        target_position_ = position_;
        mode_ = MotorMode::Idle;
        return;
    }

    if (mode_ == MotorMode::Idle) {
        if (current_velocity_ != 0) {
            (void)output_off();
            ramp_.snap(0);
        }
        return;
    }

    int32_t desired = 0;
    if (mode_ == MotorMode::Velocity) {
        desired = target_velocity_;
    } else {
        const int64_t remaining =
            static_cast<int64_t>(target_position_) - position_;
        if (remaining == 0) {
            (void)output_off();
            ramp_.snap(0);
            target_velocity_ = 0;
            target_position_ = position_;
            mode_ = MotorMode::Idle;
            return;
        }
        desired = position_target_velocity(remaining);
    }

    if (mode_ == MotorMode::Velocity) {
        ramp_.set_target(desired);
    } else {
        ramp_.set_target(desired);
    }

    const int32_t next_velocity = ramp_.update(dt_ms);
    if (next_velocity == 0) {
        if (current_velocity_ != 0 || frequency_hz_ != 0) {
            const Status st = output_off();
            if (st != Status::Ok) {
                return;
            }
        }
        current_velocity_ = 0;
        if (mode_ == MotorMode::Velocity && target_velocity_ == 0) {
            mode_ = MotorMode::Idle;
        }
        return;
    }

    const int8_t sign = next_velocity > 0 ? 1 : -1;
    const uint32_t magnitude = static_cast<uint32_t>(
        next_velocity > 0 ? static_cast<int64_t>(next_velocity)
                          : -static_cast<int64_t>(next_velocity));
    if (sign != direction_ || frequency_hz_ == 0) {
        step_accum_milli_ = 0;
    } else if (static_cast<uint32_t>(frequency_hz_) == magnitude) {
        current_velocity_ = next_velocity;
        return;
    }
    const Status st = start_step_output(sign, magnitude);
    if (st == Status::Ok) {
        current_velocity_ = next_velocity;
    }
}

MotorStatus StepperMotor::status() const noexcept
{
    MotorStatus st{};
    st.faults = faults_;
    st.position = position_;
    st.velocity = current_velocity_;
    st.mode = mode_;
    st.target = mode_ == MotorMode::Velocity
                    ? target_velocity_
                    : (mode_ == MotorMode::Position ? target_position_ : 0);
    st.duty_bp = duty_bp_;
    st.enabled = enabled_;
    if (faults_ != MotorFault::None) {
        st.state = MotorState::Fault;
    } else if (!enabled_) {
        st.state = MotorState::Disabled;
    } else if (mode_ == MotorMode::Velocity &&
               (target_velocity_ != 0 || current_velocity_ != 0)) {
        st.state = MotorState::Running;
    } else if (mode_ == MotorMode::Position) {
        st.state = MotorState::Running;
    } else {
        st.state = MotorState::Idle;
    }
    return st;
}

} // namespace cogitor::motor
