#include "cogitor/motor/servo_motor.hpp"

namespace cogitor::motor {

namespace {

constexpr int64_t kMicrosPerSecond = 1000000;

uint16_t pulse_to_duty_bp(int32_t pulse_us, uint32_t frequency_hz) noexcept
{
    return static_cast<uint16_t>(
        (static_cast<int64_t>(pulse_us) * static_cast<int64_t>(frequency_hz) + 50) / 100);
}

} // namespace

ServoMotor::ServoMotor(hal::Pwm& pwm, const ServoMotorConfig& cfg) noexcept
    : pwm_(pwm), cfg_(cfg)
{
}

Status ServoMotor::begin()
{
    begun_ = false;
    enabled_ = false;
    mode_ = MotorMode::Idle;
    faults_ = MotorFault::None;
    position_ = 0;
    target_ = 0;
    duty_bp_ = 0;

    if (cfg_.pwm.frequency_hz == 0u || cfg_.min_pulse_us <= 0 ||
        cfg_.max_pulse_us <= cfg_.min_pulse_us) {
        return Status::InvalidArg;
    }
    const int64_t period_product = static_cast<int64_t>(cfg_.max_pulse_us) *
                                   static_cast<int64_t>(cfg_.pwm.frequency_hz);
    if (period_product >= kMicrosPerSecond) {
        return Status::InvalidArg;
    }

    hal::PwmConfig pc = cfg_.pwm;
    pc.duty_bp = 0;
    const Status st = pwm_.begin(pc);
    if (st != Status::Ok) {
        return st;
    }
    begun_ = true;
    return Status::Ok;
}

MotorCapability ServoMotor::capabilities() const noexcept
{
    return MotorCapability::Position;
}

Status ServoMotor::output_off() noexcept
{
    const Status duty = pwm_.set_duty(0);
    const Status enabled = pwm_.set_enabled(false);
    duty_bp_ = 0;
    if (duty != Status::Ok) {
        latch_fault(MotorFault::Driver);
        return duty;
    }
    if (enabled != Status::Ok) {
        latch_fault(MotorFault::Driver);
        return enabled;
    }
    return Status::Ok;
}

void ServoMotor::latch_fault(MotorFault fault) noexcept
{
    faults_ |= fault;
    enabled_ = false;
    mode_ = MotorMode::Idle;
    target_ = 0;
    duty_bp_ = 0;
    (void)pwm_.set_duty(0);
    (void)pwm_.set_enabled(false);
}

Status ServoMotor::enable()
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
    const Status off = output_off();
    if (off != Status::Ok) {
        return off;
    }
    enabled_ = true;
    mode_ = MotorMode::Idle;
    return Status::Ok;
}

void ServoMotor::disable()
{
    if (!begun_) {
        return;
    }
    (void)output_off();
    enabled_ = false;
    mode_ = MotorMode::Idle;
    target_ = 0;
}

Status ServoMotor::set_velocity(int32_t)
{
    return Status::Unsupported;
}

Status ServoMotor::apply_pulse(int32_t pulse_us) noexcept
{
    if (faults_ != MotorFault::None) {
        return Status::Busy;
    }
    if (!enabled_) {
        return Status::Closed;
    }
    if (pulse_us < cfg_.min_pulse_us || pulse_us > cfg_.max_pulse_us) {
        return Status::InvalidArg;
    }

    const uint16_t duty = pulse_to_duty_bp(pulse_us, cfg_.pwm.frequency_hz);
    if (duty > hal::kPwmDutyMax) {
        return Status::InvalidArg;
    }
    Status st = pwm_.set_duty(duty);
    if (st != Status::Ok) {
        latch_fault(MotorFault::Driver);
        return st;
    }
    st = pwm_.set_enabled(true);
    if (st != Status::Ok) {
        latch_fault(MotorFault::Driver);
        return st;
    }
    duty_bp_ = duty;
    position_ = pulse_us;
    target_ = pulse_us;
    mode_ = MotorMode::Position;
    return Status::Ok;
}

Status ServoMotor::set_position(int32_t position)
{
    if (!begun_) {
        return Status::Closed;
    }
    return apply_pulse(position);
}

Status ServoMotor::stop(StopMode mode)
{
    if (!begun_) {
        return Status::Closed;
    }
    switch (mode) {
    case StopMode::Coast: {
        const Status st = output_off();
        enabled_ = false;
        mode_ = MotorMode::Idle;
        target_ = 0;
        return st;
    }
    case StopMode::Hold:
        if (faults_ != MotorFault::None) {
            return Status::Busy;
        }
        if (!enabled_) {
            return Status::Closed;
        }
        mode_ = MotorMode::Idle;
        target_ = position_;
        return Status::Ok;
    case StopMode::Brake:
        return Status::Unsupported;
    }
    return Status::InvalidArg;
}

Status ServoMotor::clear_faults()
{
    if (!begun_) {
        return Status::Closed;
    }
    faults_ = MotorFault::None;
    enabled_ = false;
    mode_ = MotorMode::Idle;
    target_ = 0;
    return output_off();
}

void ServoMotor::poll(uint32_t)
{
}

MotorStatus ServoMotor::status() const noexcept
{
    MotorStatus st{};
    st.faults = faults_;
    st.position = position_;
    st.target = mode_ == MotorMode::Position ? target_ : 0;
    st.mode = mode_;
    st.duty_bp = duty_bp_;
    st.enabled = enabled_;
    if (faults_ != MotorFault::None) {
        st.state = MotorState::Fault;
    } else if (!enabled_) {
        st.state = MotorState::Disabled;
    } else if (mode_ == MotorMode::Position) {
        st.state = MotorState::Running;
    } else {
        st.state = MotorState::Idle;
    }
    return st;
}

} // namespace cogitor::motor
