#include "cogitor/motor/dc_motor.hpp"

#include <limits>

#include "util.hpp"

namespace cogitor::motor {

using detail::abs_i64;
using detail::clamp_i32;

DcMotor::DcMotor(hal::Pwm& pwm, hal::Gpio& in1, hal::Gpio& in2,
                 hal::Encoder* encoder, hal::Gpio* enable,
                 const DcMotorConfig& cfg) noexcept
    : pwm_(pwm), in1_(in1), in2_(in2), encoder_(encoder), enable_pin_(enable),
      cfg_(cfg)
{
}

Status DcMotor::begin()
{
    begun_ = false;
    enabled_ = false;
    has_poll_ = false;
    hold_ = false;
    mode_ = MotorMode::Idle;
    faults_ = MotorFault::None;
    position_ = 0;
    last_encoder_position_ = 0;
    velocity_ = 0;
    target_velocity_ = 0;
    target_position_ = 0;
    output_duty_ = 0;
    last_poll_ms_ = 0;

    if (cfg_.pwm.frequency_hz == 0u || cfg_.max_duty_bp == 0u ||
        cfg_.max_duty_bp > hal::kPwmDutyMax || cfg_.max_velocity_cps <= 0 ||
        cfg_.max_accel_cps2 < 0 || cfg_.position_tolerance < 0 ||
        cfg_.velocity_tolerance_cps < 0) {
        return Status::InvalidArg;
    }
    if (velocity_pid_.configure(cfg_.velocity_pid) != Status::Ok ||
        position_pid_.configure(cfg_.position_pid) != Status::Ok ||
        ramp_.configure(cfg_.max_accel_cps2) != Status::Ok) {
        return Status::InvalidArg;
    }

    if (encoder_ != nullptr) {
        const Status est = encoder_->begin(cfg_.encoder);
        if (est != Status::Ok) {
            return est;
        }
        const Result<int32_t> pos = encoder_->position();
        if (!pos) {
            return pos.status();
        }
        position_ = pos.value();
        last_encoder_position_ = position_;
    }

    hal::PwmConfig pc = cfg_.pwm;
    pc.duty_bp = 0;
    const Status st = pwm_.begin(pc);
    if (st != Status::Ok) {
        return st;
    }
    in1_.write(false);
    in2_.write(false);
    write_enable_pin(false);
    begun_ = true;
    return Status::Ok;
}

MotorCapability DcMotor::capabilities() const noexcept
{
    MotorCapability caps = MotorCapability::Velocity | MotorCapability::Brake;
    if (encoder_ != nullptr) {
        caps |= MotorCapability::Position | MotorCapability::Homing |
                MotorCapability::Feedback;
    }
    return caps;
}

void DcMotor::write_enable_pin(bool active) noexcept
{
    if (enable_pin_ != nullptr) {
        enable_pin_->write(active != cfg_.enable_inverted);
    }
}

void DcMotor::latch_fault(MotorFault fault) noexcept
{
    faults_ |= fault;
    enabled_ = false;
    has_poll_ = false;
    hold_ = false;
    mode_ = MotorMode::Idle;
    target_velocity_ = 0;
    target_position_ = 0;
    output_duty_ = 0;
    velocity_ = 0;
    ramp_.snap(0);
    velocity_pid_.reset();
    position_pid_.reset();
    in1_.write(false);
    in2_.write(false);
    write_enable_pin(false);
    (void)pwm_.set_duty(0);
    (void)pwm_.set_enabled(false);
}

Status DcMotor::output_off() noexcept
{
    in1_.write(false);
    in2_.write(false);
    const Status d = pwm_.set_duty(0);
    const Status e = pwm_.set_enabled(false);
    output_duty_ = 0;
    if (d != Status::Ok) {
        latch_fault(MotorFault::Driver);
        return d;
    }
    if (e != Status::Ok) {
        latch_fault(MotorFault::Driver);
        return e;
    }
    return Status::Ok;
}

Status DcMotor::power_off() noexcept
{
    const Status st = output_off();
    write_enable_pin(false);
    enabled_ = false;
    hold_ = false;
    mode_ = MotorMode::Idle;
    target_velocity_ = 0;
    target_position_ = 0;
    velocity_ = 0;
    ramp_.snap(0);
    velocity_pid_.reset();
    position_pid_.reset();
    return st;
}

Status DcMotor::apply_duty(int32_t signed_duty) noexcept
{
    const int64_t max_duty = cfg_.max_duty_bp;
    const int64_t clamped = detail::clamp_i64(signed_duty, -max_duty, max_duty);
    if (clamped == 0) {
        const Status st = output_off();
        return st;
    }
    const bool forward = clamped > 0;
    const uint16_t magnitude = static_cast<uint16_t>(forward ? clamped : -clamped);
    in1_.write(forward);
    in2_.write(!forward);
    Status st = pwm_.set_duty(magnitude);
    if (st == Status::Ok) {
        st = pwm_.set_enabled(true);
    }
    if (st != Status::Ok) {
        latch_fault(MotorFault::Driver);
        return st;
    }
    output_duty_ = forward ? magnitude : -static_cast<int32_t>(magnitude);
    return Status::Ok;
}

Status DcMotor::apply_brake() noexcept
{
    in1_.write(true);
    in2_.write(true);
    Status st = pwm_.set_duty(cfg_.max_duty_bp);
    if (st == Status::Ok) {
        st = pwm_.set_enabled(true);
    }
    if (st != Status::Ok) {
        latch_fault(MotorFault::Driver);
        return st;
    }
    output_duty_ = static_cast<int32_t>(cfg_.max_duty_bp);
    return Status::Ok;
}

int32_t DcMotor::open_loop_duty(int32_t velocity_cps) const noexcept
{
    if (velocity_cps == 0) {
        return 0;
    }
    const int64_t magnitude = abs_i64(velocity_cps);
    const int64_t duty =
        (magnitude * cfg_.max_duty_bp + cfg_.max_velocity_cps / 2) /
        cfg_.max_velocity_cps;
    const int64_t rounded = duty < 1 ? 1 : duty;
    return velocity_cps > 0 ? static_cast<int32_t>(rounded)
                            : -static_cast<int32_t>(rounded);
}

Status DcMotor::enable()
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
    Status st = pwm_.set_duty(0);
    if (st == Status::Ok) {
        st = pwm_.set_enabled(false);
    }
    if (st != Status::Ok) {
        latch_fault(MotorFault::Driver);
        return st;
    }
    in1_.write(false);
    in2_.write(false);
    write_enable_pin(true);
    enabled_ = true;
    has_poll_ = false;
    hold_ = false;
    mode_ = MotorMode::Idle;
    output_duty_ = 0;
    velocity_ = 0;
    ramp_.snap(0);
    velocity_pid_.reset();
    position_pid_.reset();
    return Status::Ok;
}

void DcMotor::disable()
{
    if (!begun_) {
        return;
    }
    (void)power_off();
}

Status DcMotor::set_velocity(int32_t velocity)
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
    if (static_cast<int64_t>(velocity) > cfg_.max_velocity_cps ||
        static_cast<int64_t>(velocity) < -static_cast<int64_t>(cfg_.max_velocity_cps)) {
        return Status::InvalidArg;
    }
    if (velocity == 0) {
        return stop(StopMode::Coast);
    }

    if (encoder_ == nullptr) {
        const int32_t duty = open_loop_duty(velocity);
        const Status st = apply_duty(duty);
        if (st != Status::Ok) {
            return st;
        }
        mode_ = MotorMode::Velocity;
        target_velocity_ = velocity;
        target_position_ = 0;
        velocity_ = velocity;
        hold_ = false;
        ramp_.snap(velocity);
        return Status::Ok;
    }

    hold_ = false;
    if (mode_ != MotorMode::Velocity) {
        velocity_pid_.reset();
        position_pid_.reset();
        ramp_.snap(0);
    }
    mode_ = MotorMode::Velocity;
    target_velocity_ = velocity;
    target_position_ = 0;
    ramp_.set_target(velocity);
    if (cfg_.max_accel_cps2 == 0) {
        ramp_.update(0);
        ramp_.snap(velocity);
        const Status st = apply_duty(open_loop_duty(velocity));
        if (st != Status::Ok) {
            return st;
        }
    }
    return Status::Ok;
}

Status DcMotor::set_position(int32_t position)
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
    if (encoder_ == nullptr) {
        return Status::Unsupported;
    }
    hold_ = false;
    if (position == position_) {
        const Status st = output_off();
        if (st != Status::Ok) {
            return st;
        }
        mode_ = MotorMode::Idle;
        target_velocity_ = 0;
        target_position_ = position;
        ramp_.snap(0);
        velocity_pid_.reset();
        position_pid_.reset();
        return Status::Ok;
    }
    if (mode_ != MotorMode::Position) {
        position_pid_.reset();
        velocity_pid_.reset();
        ramp_.snap(velocity_);
    }
    mode_ = MotorMode::Position;
    target_position_ = position;
    target_velocity_ = 0;
    ramp_.set_target(0);
    return Status::Ok;
}

Status DcMotor::stop(StopMode mode)
{
    if (!begun_) {
        return Status::Closed;
    }
    switch (mode) {
    case StopMode::Coast:
        return power_off();
    case StopMode::Brake: {
        if (faults_ != MotorFault::None) {
            return Status::Busy;
        }
        if (!enabled_) {
            return Status::Closed;
        }
        mode_ = MotorMode::Idle;
        target_velocity_ = 0;
        target_position_ = 0;
        velocity_ = 0;
        hold_ = false;
        ramp_.snap(0);
        velocity_pid_.reset();
        position_pid_.reset();
        return apply_brake();
    }
    case StopMode::Hold: {
        if (faults_ != MotorFault::None) {
            return Status::Busy;
        }
        if (!enabled_) {
            return Status::Closed;
        }
        if (encoder_ == nullptr) {
            return Status::Unsupported;
        }
        const Status off = output_off();
        if (off != Status::Ok) {
            return off;
        }
        mode_ = MotorMode::Position;
        target_position_ = position_;
        target_velocity_ = 0;
        hold_ = true;
        ramp_.snap(0);
        velocity_pid_.reset();
        position_pid_.reset();
        return Status::Ok;
    }
    }
    return Status::InvalidArg;
}

Status DcMotor::home()
{
    if (!begun_) {
        return Status::Closed;
    }
    if (faults_ != MotorFault::None) {
        return Status::Busy;
    }
    if (encoder_ == nullptr) {
        return Status::Unsupported;
    }
    const Status off = output_off();
    if (off != Status::Ok) {
        return off;
    }
    const Status rst = encoder_->reset();
    if (rst != Status::Ok) {
        latch_fault(MotorFault::Encoder);
        return rst;
    }
    position_ = 0;
    last_encoder_position_ = 0;
    velocity_ = 0;
    target_velocity_ = 0;
    target_position_ = 0;
    hold_ = false;
    mode_ = MotorMode::Idle;
    output_duty_ = 0;
    ramp_.snap(0);
    velocity_pid_.reset();
    position_pid_.reset();
    has_poll_ = false;
    return Status::Ok;
}

Status DcMotor::clear_faults()
{
    if (!begun_) {
        return Status::Closed;
    }
    faults_ = MotorFault::None;
    enabled_ = false;
    has_poll_ = false;
    hold_ = false;
    mode_ = MotorMode::Idle;
    target_velocity_ = 0;
    target_position_ = 0;
    velocity_ = 0;
    output_duty_ = 0;
    ramp_.snap(0);
    velocity_pid_.reset();
    position_pid_.reset();
    write_enable_pin(false);
    const Status st = output_off();
    if (st != Status::Ok) {
        return st;
    }
    if (encoder_ != nullptr) {
        const Result<int32_t> pos = encoder_->position();
        if (!pos) {
            latch_fault(MotorFault::Encoder);
            return pos.status();
        }
        position_ = pos.value();
        last_encoder_position_ = position_;
    }
    return Status::Ok;
}

Status DcMotor::update_velocity_loop(uint32_t dt_ms) noexcept
{
    const int32_t setpoint = ramp_.update(dt_ms);
    const int64_t error = static_cast<int64_t>(setpoint) - velocity_;
    const int32_t duty = velocity_pid_.update(clamp_i32(error), dt_ms);
    const Status st = apply_duty(duty);
    if (st != Status::Ok) {
        return st;
    }
    if (setpoint == 0 && target_velocity_ == 0 && velocity_ == 0) {
        (void)output_off();
        mode_ = MotorMode::Idle;
        ramp_.snap(0);
    }
    return Status::Ok;
}

Status DcMotor::update_position_loop(uint32_t dt_ms) noexcept
{
    const int64_t pos_error = static_cast<int64_t>(target_position_) - position_;
    if (abs_i64(pos_error) <= cfg_.position_tolerance &&
        abs_i64(velocity_) <= cfg_.velocity_tolerance_cps) {
        if (hold_) {
            const Status off = output_off();
            if (off != Status::Ok) {
                return off;
            }
            ramp_.snap(0);
            velocity_pid_.reset();
            position_pid_.reset();
            return Status::Ok;
        }
        const Status off = output_off();
        if (off != Status::Ok) {
            return off;
        }
        mode_ = MotorMode::Idle;
        target_velocity_ = 0;
        ramp_.snap(0);
        velocity_pid_.reset();
        position_pid_.reset();
        return Status::Ok;
    }

    int32_t velocity_setpoint = position_pid_.update(clamp_i32(pos_error), dt_ms);
    velocity_setpoint = clamp_i32(detail::clamp_i64(
        velocity_setpoint, -static_cast<int64_t>(cfg_.max_velocity_cps),
        static_cast<int64_t>(cfg_.max_velocity_cps)));
    ramp_.set_target(velocity_setpoint);
    const int32_t ramped = ramp_.update(dt_ms);
    const int64_t vel_error = static_cast<int64_t>(ramped) - velocity_;
    const int32_t duty = velocity_pid_.update(clamp_i32(vel_error), dt_ms);
    return apply_duty(duty);
}

void DcMotor::poll(uint32_t now_ms)
{
    if (!begun_ || faults_ != MotorFault::None) {
        return;
    }

    if (encoder_ != nullptr) {
        const Result<int32_t> pos = encoder_->position();
        if (!pos) {
            latch_fault(MotorFault::Encoder);
            return;
        }
        if (!has_poll_) {
            position_ = pos.value();
            last_encoder_position_ = position_;
            last_poll_ms_ = now_ms;
            has_poll_ = true;
            return;
        }
        const uint32_t dt_ms = now_ms - last_poll_ms_;
        if (dt_ms == 0u) {
            position_ = pos.value();
            return;
        }
        last_poll_ms_ = now_ms;

        int64_t delta = static_cast<int64_t>(pos.value()) -
                        static_cast<int64_t>(last_encoder_position_);
        if (delta > std::numeric_limits<int32_t>::max()) {
            delta -= (int64_t{1} << 32);
        } else if (delta < std::numeric_limits<int32_t>::min()) {
            delta += (int64_t{1} << 32);
        }
        last_encoder_position_ = pos.value();
        position_ = pos.value();
        velocity_ = clamp_i32(delta * 1000 / static_cast<int64_t>(dt_ms));

        if (!enabled_) {
            return;
        }
        if (mode_ == MotorMode::Velocity) {
            (void)update_velocity_loop(dt_ms);
        } else if (mode_ == MotorMode::Position) {
            (void)update_position_loop(dt_ms);
        }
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
    // Open-loop drives have no velocity feedback to correct against; the PWM
    // duty was already applied from the commanded velocity in set_velocity().
}

MotorStatus DcMotor::status() const noexcept
{
    MotorStatus st{};
    st.faults = faults_;
    st.position = position_;
    st.velocity = velocity_;
    st.mode = mode_;
    st.target = mode_ == MotorMode::Velocity
                    ? target_velocity_
                    : (mode_ == MotorMode::Position ? target_position_ : 0);
    st.duty_bp = static_cast<uint16_t>(
        output_duty_ < 0 ? -static_cast<int64_t>(output_duty_)
                         : static_cast<int64_t>(output_duty_));
    st.enabled = enabled_;
    if (faults_ != MotorFault::None) {
        st.state = MotorState::Fault;
    } else if (!enabled_) {
        st.state = MotorState::Disabled;
    } else if (mode_ == MotorMode::Position) {
        st.state = MotorState::Running;
    } else if (mode_ == MotorMode::Velocity &&
               (target_velocity_ != 0 || velocity_ != 0)) {
        st.state = MotorState::Running;
    } else {
        st.state = MotorState::Idle;
    }
    return st;
}

} // namespace cogitor::motor
