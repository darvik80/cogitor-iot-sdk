#include <climits>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "cogitor/app/motor_service.hpp"
#include "cogitor/app/service_manager.hpp"
#include "cogitor/core/json.hpp"
#include "cogitor/hal/host.hpp"
#include "cogitor/iot/session.hpp"
#include "cogitor/motor/dc_motor.hpp"
#include "cogitor/motor/pid.hpp"
#include "cogitor/motor/servo_motor.hpp"
#include "cogitor/motor/stepper_motor.hpp"
#include "cogitor/motor/velocity_ramp.hpp"
#include "fake_stream.hpp"
#include "harness.hpp"

namespace tests {

namespace {

using namespace cogitor;
using namespace cogitor::hal;
using namespace cogitor::hal::host;
using namespace cogitor::motor;

uint32_t loop_now(void*) noexcept
{
    return test::g_fake_now;
}

Loop::Hooks loop_hooks()
{
    Loop::Hooks h{};
    h.now_ms = &loop_now;
    return h;
}

// ---- HAL fakes ----------------------------------------------------------

void test_pwm_encoder_fakes()
{
    FakePwm pwm;
    CHECK(pwm.set_frequency(1000) == Status::Closed);
    CHECK(pwm.set_duty(0) == Status::Closed);
    CHECK(pwm.set_enabled(false) == Status::Closed);

    PwmConfig bad{};
    bad.frequency_hz = 0;
    CHECK(pwm.begin(bad) == Status::InvalidArg);
    CHECK(!pwm.begun());
    CHECK_EQ_INT(pwm.begin_count(), 1);

    bad.frequency_hz = 1000;
    bad.duty_bp = 10001;
    CHECK(pwm.begin(bad) == Status::InvalidArg);
    CHECK(!pwm.begun());
    CHECK_EQ_INT(pwm.begin_count(), 2);

    PwmConfig cfg{};
    cfg.frequency_hz = 2500;
    cfg.duty_bp = 1234;
    cfg.inverted = true;
    CHECK(pwm.begin(cfg) == Status::Ok);
    CHECK(pwm.begun());
    CHECK_EQ_INT(pwm.begin_count(), 3);
    CHECK_EQ_INT(pwm.config().frequency_hz, 2500);
    CHECK_EQ_INT(pwm.config().duty_bp, 1234);
    CHECK(pwm.config().inverted);
    CHECK(pwm.duty_bp() == 1234);
    CHECK(pwm.frequency_hz() == 2500);
    CHECK(!pwm.output_enabled());
    CHECK_EQ_INT(pwm.duty_writes(), 0);
    CHECK_EQ_INT(pwm.enable_writes(), 0);

    CHECK(pwm.set_frequency(0) == Status::InvalidArg);
    CHECK_EQ_INT(pwm.frequency_writes(), 0);
    CHECK(pwm.set_frequency(500) == Status::Ok);
    CHECK(pwm.frequency_hz() == 500);
    CHECK_EQ_INT(pwm.frequency_writes(), 1);

    CHECK(pwm.set_duty(10001) == Status::InvalidArg);
    CHECK_EQ_INT(pwm.duty_writes(), 0);
    CHECK(pwm.set_duty(10000) == Status::Ok);
    CHECK(pwm.duty_bp() == 10000);
    CHECK_EQ_INT(pwm.duty_writes(), 1);

    CHECK(pwm.set_enabled(true) == Status::Ok);
    CHECK(pwm.output_enabled());
    CHECK_EQ_INT(pwm.enable_writes(), 1);

    pwm.set_error(Status::IoError);
    CHECK(pwm.set_duty(10) == Status::IoError);
    CHECK(pwm.duty_bp() == 10000);
    CHECK_EQ_INT(pwm.duty_writes(), 1);
    CHECK(pwm.set_enabled(false) == Status::IoError);
    CHECK(pwm.output_enabled());
    CHECK_EQ_INT(pwm.enable_writes(), 1);
    CHECK(pwm.begin(cfg) == Status::IoError);
    CHECK(!pwm.begun());

    pwm.reset();
    CHECK(!pwm.begun());
    CHECK_EQ_INT(pwm.begin_count(), 0);
    CHECK_EQ_INT(pwm.duty_writes(), 0);
    CHECK_EQ_INT(pwm.frequency_writes(), 0);
    CHECK_EQ_INT(pwm.enable_writes(), 0);
    CHECK(pwm.begin(cfg) == Status::Ok);
    CHECK(pwm.set_duty(1) == Status::Ok);
    CHECK(pwm.duty_bp() == 1);

    FakeEncoder enc;
    CHECK(enc.position().status() == Status::Closed);
    CHECK(enc.reset() == Status::Closed);

    EncoderConfig ebad{};
    ebad.counts_per_rev = 0;
    CHECK(enc.begin(ebad) == Status::InvalidArg);
    CHECK(!enc.begun());
    CHECK_EQ_INT(enc.begin_count(), 1);

    enc.set_counts(77);
    EncoderConfig ecfg{};
    ecfg.counts_per_rev = 4096;
    CHECK(enc.begin(ecfg) == Status::Ok);
    CHECK(enc.begun());
    CHECK_EQ_INT(enc.begin_count(), 2);
    CHECK_EQ_INT(enc.raw_counts(), 0);
    CHECK_EQ_INT(enc.config().counts_per_rev, 4096);
    CHECK(enc.position().value() == 0);

    enc.add_counts(50);
    CHECK(enc.position().value() == 50);
    enc.add_counts(-70);
    CHECK(enc.position().value() == -20);
    CHECK_EQ_INT(enc.reset_count(), 0);
    CHECK(enc.reset() == Status::Ok);
    CHECK(enc.position().value() == 0);
    CHECK_EQ_INT(enc.reset_count(), 1);

    enc.set_counts(INT32_MAX);
    enc.add_counts(1);
    CHECK_EQ_INT(enc.raw_counts(), INT32_MAX);
    enc.set_counts(INT32_MIN);
    enc.add_counts(-1);
    CHECK_EQ_INT(enc.raw_counts(), INT32_MIN);

    // Inverted output saturates instead of overflowing for INT32_MIN.
    enc.set_counts(INT32_MIN);
    EncoderConfig inv = ecfg;
    inv.inverted = true;
    CHECK(enc.begin(inv) == Status::Ok);
    enc.set_counts(INT32_MIN);
    CHECK(enc.position().value() == INT32_MAX);
    enc.set_counts(INT32_MAX);
    CHECK(enc.position().value() == -INT32_MAX);
    enc.set_counts(123);
    CHECK(enc.position().value() == -123);

    enc.set_error(Status::IoError);
    CHECK(enc.position().status() == Status::IoError);
    CHECK(enc.reset() == Status::IoError);
    CHECK_EQ_INT(enc.reset_count(), 1);
    CHECK(enc.begin(inv) == Status::IoError);
    CHECK(!enc.begun());
}

// ---- PID and ramp -------------------------------------------------------

PidConfig pid_cfg(int32_t kp, int32_t ki, int32_t kd)
{
    PidConfig c{};
    c.kp_q16 = kp;
    c.ki_q16 = ki;
    c.kd_q16 = kd;
    return c;
}

void test_pid_and_ramp()
{
    Pid pid;
    PidConfig bad{};
    bad.out_min = 10;
    bad.out_max = 5;
    CHECK(pid.configure(bad) == Status::InvalidArg);
    bad = PidConfig{};
    bad.integral_min = 10;
    bad.integral_max = 5;
    CHECK(pid.configure(bad) == Status::InvalidArg);

    PidConfig pc = pid_cfg(10 * kPidOne, 0, 0);
    pc.out_min = -10000;
    pc.out_max = 10000;
    CHECK(pid.configure(pc) == Status::Ok);
    CHECK(pid.update(100, 10) == 1000);
    CHECK(pid.output() == 1000);
    CHECK(pid.update(-25, 10) == -250);
    CHECK(pid.update(0, 0) == 0);
    pid.reset();
    CHECK(pid.output() == 0);
    CHECK(pid.update(1, 10) == 10);

    // Integral accumulates in Q16 and scales with dt.
    PidConfig ic = pid_cfg(0, kPidOne / 2, 0);
    CHECK(pid.configure(ic) == Status::Ok);
    CHECK(pid.update(100, 1000) == 50);
    CHECK(pid.update(100, 1000) == 100);
    CHECK(pid.update(100, 500) == 125);

    ic.integral_min = -10;
    ic.integral_max = 10;
    ic.ki_q16 = kPidOne;
    CHECK(pid.configure(ic) == Status::Ok);
    CHECK(pid.update(1, 1000) == 1);
    CHECK(pid.update(100, 1000) == 10);
    CHECK(pid.update(100, 1000) == 10);
    CHECK(pid.update(-1, 1000) == 9);
    CHECK(pid.update(-100, 1000) == -10);
    CHECK(pid.update(-100, 1000) == -10);

    // Output clamping.
    PidConfig oc = pid_cfg(kPidOne, 0, 0);
    oc.out_min = -100;
    oc.out_max = 100;
    CHECK(pid.configure(oc) == Status::Ok);
    CHECK(pid.update(1000, 10) == 100);
    CHECK(pid.update(-1000, 10) == -100);

    // Derivative on error; first update after reset has no D term.
    PidConfig dc = pid_cfg(0, 0, kPidOne);
    CHECK(pid.configure(dc) == Status::Ok);
    CHECK(pid.update(0, 1000) == 0);
    CHECK(pid.update(10, 1000) == 10);
    CHECK(pid.update(30, 1000) == 20);
    CHECK(pid.update(100, 0) == 0);
    CHECK(pid.update(120, 1000) == 20);
    pid.reset();
    CHECK(pid.update(50, 1000) == 0);
    CHECK(pid.update(50, 1000) == 0);

    // Saturating arithmetic with extreme values stays clamped.
    PidConfig extreme = pid_cfg(INT32_MAX, INT32_MAX, INT32_MAX);
    extreme.out_min = -7;
    extreme.out_max = 7;
    extreme.integral_min = -3;
    extreme.integral_max = 3;
    CHECK(pid.configure(extreme) == Status::Ok);
    CHECK(pid.update(INT32_MAX, UINT32_MAX) == 7);
    CHECK(pid.update(INT32_MIN, UINT32_MAX) == -7);
    extreme.out_min = 0;
    extreme.out_max = 0;
    CHECK(pid.configure(extreme) == Status::Ok);
    CHECK(pid.update(INT32_MAX, 1000) == 0);

    VelocityRamp ramp;
    CHECK(ramp.configure(-1) == Status::InvalidArg);
    CHECK(ramp.configure(1000) == Status::Ok);
    CHECK_EQ_INT(ramp.max_accel(), 1000);
    ramp.snap(0);
    CHECK_EQ_INT(ramp.current(), 0);
    CHECK_EQ_INT(ramp.target(), 0);
    ramp.set_target(1000);
    CHECK_EQ_INT(ramp.update(100), 100);
    CHECK_EQ_INT(ramp.update(100), 200);
    CHECK_EQ_INT(ramp.update(0), 200);
    ramp.set_target(-50);
    CHECK_EQ_INT(ramp.update(100), 100);
    CHECK_EQ_INT(ramp.update(100), 0);
    CHECK_EQ_INT(ramp.update(100), -50);
    CHECK_EQ_INT(ramp.update(100), -50);
    ramp.snap(-7);
    CHECK_EQ_INT(ramp.current(), -7);
    CHECK_EQ_INT(ramp.target(), -7);
    CHECK_EQ_INT(ramp.update(100), -7);

    // max_accel == 0 snaps immediately, even with dt == 0.
    CHECK(ramp.configure(0) == Status::Ok);
    ramp.snap(0);
    ramp.set_target(42);
    CHECK_EQ_INT(ramp.update(0), 42);
    ramp.set_target(-42);
    CHECK_EQ_INT(ramp.update(100), -42);

    // Extreme acceleration and dt do not overflow intermediate math.
    CHECK(ramp.configure(INT32_MAX) == Status::Ok);
    ramp.snap(0);
    ramp.set_target(INT32_MAX);
    CHECK_EQ_INT(ramp.update(UINT32_MAX), INT32_MAX);
    ramp.snap(0);
    ramp.set_target(INT32_MIN);
    CHECK_EQ_INT(ramp.update(UINT32_MAX), INT32_MIN);

    CHECK(ramp.configure(-5) == Status::InvalidArg);
    CHECK_EQ_INT(ramp.max_accel(), INT32_MAX);
}

// ---- Servo --------------------------------------------------------------

Status servo_begin_status(const ServoMotorConfig& cfg)
{
    FakePwm pwm;
    ServoMotor m(pwm, cfg);
    return m.begin();
}

void test_servo_motor()
{
    ServoMotorConfig bad;
    bad.pwm.frequency_hz = 0;
    CHECK(servo_begin_status(bad) == Status::InvalidArg);
    bad = ServoMotorConfig{};
    bad.min_pulse_us = 0;
    CHECK(servo_begin_status(bad) == Status::InvalidArg);
    bad = ServoMotorConfig{};
    bad.max_pulse_us = bad.min_pulse_us;
    CHECK(servo_begin_status(bad) == Status::InvalidArg);
    bad.max_pulse_us = bad.min_pulse_us - 1;
    CHECK(servo_begin_status(bad) == Status::InvalidArg);
    bad = ServoMotorConfig{};
    bad.pwm.frequency_hz = 1000;
    bad.min_pulse_us = 500;
    bad.max_pulse_us = 1000; // product == 1'000'000
    CHECK(servo_begin_status(bad) == Status::InvalidArg);

    FakePwm pwm;
    ServoMotorConfig cfg{};
    ServoMotor m(pwm, cfg);
    CHECK(m.capabilities() == MotorCapability::Position);
    CHECK(m.enable() == Status::Closed);
    CHECK(m.set_position(1500) == Status::Closed);
    CHECK(m.set_velocity(1) == Status::Unsupported);
    CHECK(m.home() == Status::Unsupported);
    CHECK(m.stop(StopMode::Hold) == Status::Closed);
    CHECK(m.stop(StopMode::Brake) == Status::Closed);
    CHECK(m.clear_faults() == Status::Closed);
    CHECK(m.status().state == MotorState::Disabled);

    CHECK(m.begin() == Status::Ok);
    CHECK(pwm.begun());
    CHECK(pwm.config().frequency_hz == 50);
    CHECK(pwm.config().duty_bp == 0);
    CHECK(!pwm.output_enabled());
    CHECK(m.status().state == MotorState::Disabled);
    CHECK(m.stop(StopMode::Brake) == Status::Unsupported);
    CHECK(m.set_position(1500) == Status::Closed);

    // Coast before enabling is safe and keeps the motor disabled.
    CHECK(m.stop(StopMode::Coast) == Status::Ok);
    CHECK(!pwm.output_enabled());
    CHECK(!m.status().enabled);

    CHECK(m.enable() == Status::Ok);
    CHECK(m.enable() == Status::Ok);
    CHECK(m.status().enabled);
    CHECK(m.status().state == MotorState::Idle);
    CHECK(!pwm.output_enabled());

    CHECK(m.set_position(499) == Status::InvalidArg);
    CHECK(m.set_position(2501) == Status::InvalidArg);
    CHECK_EQ_INT(m.status().position, 0);

    CHECK(m.set_position(500) == Status::Ok);
    CHECK(pwm.duty_bp() == 250);
    CHECK(pwm.output_enabled());
    CHECK_EQ_INT(m.status().position, 500);
    CHECK_EQ_INT(m.status().target, 500);
    CHECK_EQ_INT(m.status().duty_bp, 250);
    CHECK(m.status().mode == MotorMode::Position);
    CHECK(m.status().state == MotorState::Running);

    // Half-basis-point rounding: 501us at 50Hz -> 250.5bp -> 251bp.
    CHECK(m.set_position(501) == Status::Ok);
    CHECK(pwm.duty_bp() == 251);
    CHECK(m.set_position(1500) == Status::Ok);
    CHECK(pwm.duty_bp() == 750);
    CHECK(m.set_position(2500) == Status::Ok);
    CHECK(pwm.duty_bp() == 1250);
    CHECK_EQ_INT(m.status().duty_bp, 1250);

    // Hold keeps the current pulse output.
    CHECK(m.stop(StopMode::Hold) == Status::Ok);
    CHECK(pwm.output_enabled());
    CHECK(pwm.duty_bp() == 1250);
    CHECK(m.status().mode == MotorMode::Idle);
    CHECK(m.status().state == MotorState::Idle);
    CHECK_EQ_INT(m.status().target, 0);
    CHECK_EQ_INT(m.status().position, 2500);
    CHECK(m.stop(StopMode::Hold) == Status::Ok);

    CHECK(m.stop(static_cast<StopMode>(99)) == Status::InvalidArg);
    CHECK(m.stop(StopMode::Coast) == Status::Ok);
    CHECK(!pwm.output_enabled());
    CHECK(pwm.duty_bp() == 0);
    CHECK(!m.status().enabled);
    CHECK(m.status().state == MotorState::Disabled);
    CHECK_EQ_INT(m.status().position, 2500);
    CHECK(m.stop(StopMode::Hold) == Status::Closed);

    // PWM failure latches a driver fault and blocks motion.
    CHECK(m.enable() == Status::Ok);
    CHECK(m.set_position(1000) == Status::Ok);
    pwm.set_error(Status::IoError);
    CHECK(m.set_position(1200) == Status::IoError);
    CHECK(m.status().state == MotorState::Fault);
    CHECK(m.status().faults == MotorFault::Driver);
    CHECK(!m.status().enabled);
    CHECK(m.enable() == Status::Busy);
    CHECK(m.set_position(1000) == Status::Busy);
    CHECK(m.stop(StopMode::Hold) == Status::Busy);
    CHECK(m.stop(StopMode::Brake) == Status::Unsupported);
    CHECK(m.stop(StopMode::Coast) == Status::IoError);
    CHECK(m.clear_faults() == Status::IoError);
    CHECK(m.status().faults == MotorFault::Driver);

    pwm.set_error(Status::Ok);
    CHECK(m.clear_faults() == Status::Ok);
    CHECK(m.status().faults == MotorFault::None);
    CHECK(m.status().state == MotorState::Disabled);
    CHECK(!pwm.output_enabled());
    CHECK(pwm.duty_bp() == 0);
    CHECK(m.enable() == Status::Ok);
    CHECK(m.set_position(1500) == Status::Ok);
}

// ---- Stepper ------------------------------------------------------------

Status stepper_begin_status(const StepperMotorConfig& cfg)
{
    FakePwm pwm;
    FakeGpio dir;
    StepperMotor m(pwm, dir, nullptr, cfg);
    return m.begin();
}

void test_stepper_config_and_lifecycle()
{
    StepperMotorConfig bad;
    bad.max_velocity_sps = 0;
    CHECK(stepper_begin_status(bad) == Status::InvalidArg);
    bad = StepperMotorConfig{};
    bad.max_velocity_sps = -1;
    CHECK(stepper_begin_status(bad) == Status::InvalidArg);
    bad = StepperMotorConfig{};
    bad.max_accel_sps2 = -1;
    CHECK(stepper_begin_status(bad) == Status::InvalidArg);
    bad = StepperMotorConfig{};
    bad.step_duty_bp = 0;
    CHECK(stepper_begin_status(bad) == Status::InvalidArg);
    bad = StepperMotorConfig{};
    bad.step_duty_bp = 10001;
    CHECK(stepper_begin_status(bad) == Status::InvalidArg);
    bad = StepperMotorConfig{};
    bad.step_pwm.frequency_hz = 0;
    CHECK(stepper_begin_status(bad) == Status::InvalidArg);

    FakePwm pwm;
    FakeGpio dir;
    FakeGpio en;
    StepperMotorConfig cfg{};
    StepperMotor m(pwm, dir, &en, cfg);
    CHECK(m.capabilities() ==
          (MotorCapability::Velocity | MotorCapability::Position |
           MotorCapability::Homing));
    CHECK(m.enable() == Status::Closed);
    CHECK(m.set_velocity(1) == Status::Closed);
    CHECK(m.set_position(1) == Status::Closed);
    CHECK(m.stop(StopMode::Coast) == Status::Closed);
    CHECK(m.stop(StopMode::Brake) == Status::Closed);
    CHECK(m.home() == Status::Closed);
    CHECK(m.clear_faults() == Status::Closed);
    CHECK(m.status().state == MotorState::Disabled);

    CHECK(m.begin() == Status::Ok);
    CHECK(pwm.begun());
    CHECK(pwm.config().frequency_hz == 1000);
    CHECK(pwm.config().duty_bp == 0);
    CHECK_EQ_INT(pwm.duty_bp(), 5000);
    CHECK(!pwm.output_enabled());
    CHECK(dir.read()); // forward
    CHECK(!en.read());
    CHECK(m.status().state == MotorState::Disabled);

    CHECK(m.set_velocity(100) == Status::Closed);
    CHECK(m.set_position(10) == Status::Closed);
    CHECK(m.stop(StopMode::Hold) == Status::Closed);
    CHECK(m.stop(StopMode::Coast) == Status::Ok);
    CHECK(!m.status().enabled);

    CHECK(m.enable() == Status::Ok);
    CHECK(m.enable() == Status::Ok);
    CHECK(m.status().enabled);
    CHECK(m.status().state == MotorState::Idle);
    CHECK(pwm.duty_bp() == 5000);
    CHECK(!pwm.output_enabled());
    CHECK(en.read());

    CHECK(m.set_velocity(0) == Status::Ok);
    CHECK(!m.status().enabled);
    CHECK(m.status().state == MotorState::Disabled);
    CHECK(!pwm.output_enabled());
    CHECK(pwm.duty_bp() == 0);
    CHECK(!en.read());

    CHECK(m.enable() == Status::Ok);
    CHECK(m.set_velocity(1001) == Status::InvalidArg);
    CHECK(m.set_velocity(-1001) == Status::InvalidArg);
    CHECK(m.set_velocity(INT32_MAX) == Status::InvalidArg);
    CHECK(m.set_velocity(INT32_MIN) == Status::InvalidArg);
    CHECK(m.set_velocity(1000) == Status::Ok);
    CHECK(m.set_velocity(-1000) == Status::Ok);
    CHECK_EQ_INT(m.status().target, -1000);
    CHECK(m.stop(StopMode::Brake) == Status::Unsupported);
    CHECK(m.stop(static_cast<StopMode>(99)) == Status::InvalidArg);
    CHECK(m.set_position(10) == Status::Ok);
    CHECK(m.stop(StopMode::Hold) == Status::Ok);
    CHECK(m.status().enabled);
    CHECK(m.status().mode == MotorMode::Idle);
    CHECK(en.read());
    CHECK(!pwm.output_enabled());
    CHECK(m.stop(StopMode::Coast) == Status::Ok);
    CHECK(!m.status().enabled);
    CHECK(!en.read());
    m.disable();
    CHECK(!m.status().enabled);
    m.disable();
}

void test_stepper_velocity_and_direction()
{
    FakePwm pwm;
    FakeGpio dir;
    FakeGpio en;
    StepperMotorConfig cfg{};
    StepperMotor m(pwm, dir, &en, cfg);
    CHECK(m.begin() == Status::Ok);
    CHECK(m.enable() == Status::Ok);
    CHECK(m.set_velocity(100) == Status::Ok);
    CHECK(m.status().mode == MotorMode::Velocity);
    CHECK(m.status().state == MotorState::Running);
    CHECK(!pwm.output_enabled());

    m.poll(0); // baseline only
    CHECK(!pwm.output_enabled());
    CHECK_EQ_INT(pwm.frequency_writes(), 0);

    m.poll(100);
    CHECK(pwm.output_enabled());
    CHECK(pwm.frequency_hz() == 100);
    CHECK(pwm.duty_bp() == 5000);
    CHECK(dir.read());
    CHECK_EQ_INT(pwm.frequency_writes(), 1);
    CHECK_EQ_INT(pwm.duty_writes(), 3);
    CHECK_EQ_INT(pwm.enable_writes(), 4);
    CHECK_EQ_INT(m.status().position, 0);
    CHECK_EQ_INT(m.status().velocity, 100);
    CHECK_EQ_INT(m.status().target, 100);
    CHECK_EQ_INT(m.status().duty_bp, 5000);

    m.poll(150);
    CHECK_EQ_INT(m.status().position, 5);
    CHECK_EQ_INT(m.status().velocity, 100);
    CHECK_EQ_INT(pwm.frequency_writes(), 1);
    CHECK_EQ_INT(pwm.duty_writes(), 3);
    CHECK_EQ_INT(pwm.enable_writes(), 4);

    // Fractional step accumulator across polls.
    m.poll(154);
    CHECK_EQ_INT(m.status().position, 5);
    m.poll(160);
    CHECK_EQ_INT(m.status().position, 6);

    CHECK(m.set_velocity(200) == Status::Ok);
    m.poll(260);
    CHECK_EQ_INT(m.status().position, 16);
    CHECK_EQ_INT(m.status().velocity, 200);
    CHECK(pwm.frequency_hz() == 200);
    CHECK_EQ_INT(pwm.frequency_writes(), 2);
    CHECK_EQ_INT(pwm.enable_writes(), 6);

    m.poll(270);
    CHECK_EQ_INT(m.status().position, 18);

    CHECK(m.set_velocity(-50) == Status::Ok);
    m.poll(370);
    CHECK_EQ_INT(m.status().position, 38);
    CHECK_EQ_INT(m.status().velocity, -50);
    CHECK(!dir.read());
    CHECK(pwm.frequency_hz() == 50);
    CHECK_EQ_INT(pwm.frequency_writes(), 3);
    CHECK_EQ_INT(pwm.enable_writes(), 8);

    m.poll(420);
    CHECK_EQ_INT(m.status().position, 36);

    CHECK(m.set_velocity(0) == Status::Ok);
    CHECK(m.status().state == MotorState::Disabled);
    CHECK(!m.status().enabled);
    CHECK(!pwm.output_enabled());
    CHECK(pwm.duty_bp() == 0);
    CHECK(!en.read());
    CHECK_EQ_INT(m.status().position, 36);
}

void test_stepper_accel_and_zero_crossing()
{
    FakePwm pwm;
    FakeGpio dir;
    StepperMotorConfig cfg{};
    cfg.max_velocity_sps = 1000;
    cfg.max_accel_sps2 = 1000;
    StepperMotor m(pwm, dir, nullptr, cfg);
    CHECK(m.begin() == Status::Ok);
    CHECK(m.enable() == Status::Ok);
    CHECK(m.set_velocity(500) == Status::Ok);
    m.poll(0);

    const uint32_t expected_freq[] = {100, 200, 300, 400, 500};
    const int32_t expected_pos[] = {0, 10, 30, 60, 100};
    for (int i = 0; i < 5; ++i) {
        m.poll(static_cast<uint32_t>((i + 1) * 100));
        CHECK_EQ_INT(pwm.frequency_hz(), expected_freq[i]);
        CHECK_EQ_INT(m.status().position, expected_pos[i]);
        CHECK_EQ_INT(m.status().velocity, expected_freq[i]);
    }
    CHECK_EQ_INT(pwm.frequency_writes(), 5);

    m.poll(600);
    CHECK_EQ_INT(m.status().position, 150);
    CHECK_EQ_INT(pwm.frequency_writes(), 5);

    CHECK(m.set_velocity(-100) == Status::Ok);
    m.poll(700);
    CHECK_EQ_INT(m.status().position, 200);
    CHECK(pwm.frequency_hz() == 400);
    CHECK(dir.read());
    m.poll(800);
    CHECK_EQ_INT(m.status().position, 240);
    CHECK(pwm.frequency_hz() == 300);
    m.poll(900);
    CHECK_EQ_INT(m.status().position, 270);
    CHECK(pwm.frequency_hz() == 200);
    m.poll(1000);
    CHECK_EQ_INT(m.status().position, 290);
    CHECK(pwm.frequency_hz() == 100);
    m.poll(1100);
    CHECK_EQ_INT(m.status().position, 300);
    CHECK(!pwm.output_enabled());
    CHECK(pwm.duty_bp() == 0);
    CHECK_EQ_INT(m.status().velocity, 0);
    CHECK_EQ_INT(m.status().target, -100);
    CHECK(m.status().mode == MotorMode::Velocity);
    CHECK(m.status().state == MotorState::Running);

    m.poll(1200);
    CHECK(pwm.output_enabled());
    CHECK(!dir.read());
    CHECK(pwm.frequency_hz() == 100);
    CHECK_EQ_INT(m.status().velocity, -100);
    CHECK_EQ_INT(m.status().position, 300);
    CHECK(m.stop(StopMode::Coast) == Status::Ok);
}

void test_stepper_position()
{
    FakePwm pwm;
    FakeGpio dir;
    FakeGpio en;
    StepperMotorConfig cfg{};
    cfg.max_velocity_sps = 100;
    cfg.max_accel_sps2 = 0;
    StepperMotor m(pwm, dir, &en, cfg);
    CHECK(m.begin() == Status::Ok);
    CHECK(m.enable() == Status::Ok);
    CHECK(m.set_position(25) == Status::Ok);
    CHECK(m.status().mode == MotorMode::Position);
    CHECK(m.status().state == MotorState::Running);
    CHECK_EQ_INT(m.status().target, 25);
    m.poll(0);

    m.poll(100);
    CHECK(pwm.output_enabled());
    CHECK(pwm.frequency_hz() == 100);
    CHECK_EQ_INT(m.status().position, 0);
    CHECK_EQ_INT(m.status().velocity, 100);

    m.poll(150);
    CHECK_EQ_INT(m.status().position, 5);
    CHECK_EQ_INT(pwm.frequency_writes(), 1);
    m.poll(250);
    CHECK_EQ_INT(m.status().position, 15);
    m.poll(300);
    CHECK_EQ_INT(m.status().position, 20);
    m.poll(325);
    CHECK_EQ_INT(m.status().position, 22);
    m.poll(330);
    CHECK_EQ_INT(m.status().position, 23);
    m.poll(335);
    CHECK_EQ_INT(m.status().position, 23);
    m.poll(345);
    CHECK_EQ_INT(m.status().position, 24);
    m.poll(350);
    CHECK_EQ_INT(m.status().position, 25);
    CHECK(m.status().mode == MotorMode::Idle);
    CHECK(m.status().state == MotorState::Idle);
    CHECK_EQ_INT(m.status().target, 0);
    CHECK_EQ_INT(m.status().velocity, 0);
    CHECK(!pwm.output_enabled());
    CHECK(pwm.duty_bp() == 0);
    CHECK(en.read());
    CHECK(m.status().enabled);

    // Equal target only removes output.
    CHECK(m.set_position(25) == Status::Ok);
    CHECK(m.status().mode == MotorMode::Idle);
    CHECK_EQ_INT(m.status().position, 25);
    CHECK(!pwm.output_enabled());
    CHECK(pwm.duty_bp() == 0);

    // Position setpoint with acceleration uses a braking curve.
    CHECK(m.stop(StopMode::Coast) == Status::Ok);
    CHECK(m.enable() == Status::Ok);
    CHECK(m.home() == Status::Ok);
    CHECK_EQ_INT(m.status().position, 0);
    m.poll(0);

    FakePwm pwm2;
    FakeGpio dir2;
    StepperMotorConfig acc{};
    acc.max_velocity_sps = 1000;
    acc.max_accel_sps2 = 1000;
    StepperMotor m2(pwm2, dir2, nullptr, acc);
    CHECK(m2.begin() == Status::Ok);
    CHECK(m2.enable() == Status::Ok);
    CHECK(m2.set_position(2) == Status::Ok);
    m2.poll(0);
    m2.poll(100);
    CHECK(pwm2.frequency_hz() == 63); // floor(sqrt(2*1000*2))
    m2.poll(200);
    CHECK_EQ_INT(m2.status().position, 2);
    CHECK(m2.status().mode == MotorMode::Idle);
    CHECK(!pwm2.output_enabled());

    CHECK(m2.set_position(10) == Status::Ok);
    m2.poll(200); // still at target after last completion
    m2.poll(300);
    CHECK(pwm2.output_enabled());
    CHECK(pwm2.frequency_hz() == 100);
    m2.poll(400);
    CHECK_EQ_INT(m2.status().position, 10);
    CHECK(m2.status().mode == MotorMode::Idle);
}

void test_stepper_reverse_position_and_hold()
{
    FakePwm pwm;
    FakeGpio dir;
    FakeGpio en;
    StepperMotorConfig cfg{};
    cfg.max_velocity_sps = 100;
    cfg.max_accel_sps2 = 0;
    StepperMotor m(pwm, dir, &en, cfg);
    CHECK(m.begin() == Status::Ok);
    CHECK(m.enable() == Status::Ok);
    CHECK(m.set_velocity(100) == Status::Ok);
    m.poll(0);
    m.poll(100);
    m.poll(150);
    CHECK_EQ_INT(m.status().position, 5);

    CHECK(m.set_position(-10) == Status::Ok);
    m.poll(200);
    CHECK_EQ_INT(m.status().position, 10);
    CHECK(!dir.read());
    CHECK(pwm.frequency_hz() == 100);
    CHECK_EQ_INT(m.status().velocity, -100);
    m.poll(220);
    CHECK_EQ_INT(m.status().position, 8);
    m.poll(300);
    CHECK_EQ_INT(m.status().position, 0);
    m.poll(400);
    CHECK_EQ_INT(m.status().position, -10);
    CHECK(m.status().mode == MotorMode::Idle);
    CHECK(!pwm.output_enabled());

    // Hold keeps driver enabled but removes step pulses.
    CHECK(m.set_velocity(100) == Status::Ok);
    m.poll(400);
    m.poll(500);
    m.poll(600);
    CHECK_EQ_INT(m.status().position, 0);
    CHECK(pwm.output_enabled());
    CHECK(m.stop(StopMode::Hold) == Status::Ok);
    CHECK(m.status().enabled);
    CHECK(en.read());
    CHECK(m.status().mode == MotorMode::Idle);
    CHECK(!pwm.output_enabled());
    CHECK(pwm.duty_bp() == 5000);
    CHECK_EQ_INT(m.status().duty_bp, 0);
    CHECK_EQ_INT(m.status().position, 0);

    // Motion resumes from hold with the configured step duty.
    CHECK(m.set_velocity(100) == Status::Ok);
    m.poll(700);
    CHECK(pwm.output_enabled());
    CHECK(pwm.duty_bp() == 5000);
    m.poll(800);
    CHECK_EQ_INT(m.status().position, 10);

    // Home zeroes the tracked position and stops pulse output.
    CHECK(m.home() == Status::Ok);
    CHECK_EQ_INT(m.status().position, 0);
    CHECK_EQ_INT(m.status().velocity, 0);
    CHECK(m.status().mode == MotorMode::Idle);
    CHECK(m.status().enabled);
    CHECK(en.read());
    CHECK(!pwm.output_enabled());
    CHECK(pwm.duty_bp() == 0);
    m.poll(900); // fresh baseline
    m.poll(910);
    CHECK_EQ_INT(m.status().position, 0);
    CHECK(!pwm.output_enabled());
    CHECK(m.stop(StopMode::Coast) == Status::Ok);
}

void test_stepper_faults_and_saturation()
{
    // PWM error during enable.
    FakePwm pwm;
    FakeGpio dir;
    FakeGpio en;
    StepperMotorConfig cfg{};
    StepperMotor m(pwm, dir, &en, cfg);
    CHECK(m.begin() == Status::Ok);
    pwm.set_error(Status::IoError);
    CHECK(m.enable() == Status::IoError);
    CHECK(m.status().state == MotorState::Fault);
    CHECK(m.status().faults == MotorFault::Driver);
    CHECK(!m.status().enabled);
    CHECK(m.enable() == Status::Busy);
    CHECK(m.set_velocity(100) == Status::Busy);
    CHECK(m.set_position(10) == Status::Busy);
    CHECK(m.home() == Status::Busy);
    CHECK(m.stop(StopMode::Hold) == Status::Busy);
    CHECK(m.stop(StopMode::Coast) == Status::IoError);
    CHECK(m.clear_faults() == Status::IoError);
    CHECK(m.status().faults == MotorFault::Driver);

    pwm.set_error(Status::Ok);
    CHECK(m.clear_faults() == Status::Ok);
    CHECK(m.status().faults == MotorFault::None);
    CHECK(m.status().state == MotorState::Disabled);
    CHECK(!pwm.output_enabled());
    CHECK(pwm.duty_bp() == 0);
    CHECK(!en.read());
    CHECK(m.enable() == Status::Ok);

    // PWM error while starting pulses in poll().
    CHECK(m.set_velocity(100) == Status::Ok);
    m.poll(0);
    pwm.set_error(Status::IoError);
    m.poll(100);
    CHECK(m.status().state == MotorState::Fault);
    CHECK(m.status().faults == MotorFault::Driver);
    CHECK(!m.status().enabled);
    CHECK_EQ_INT(m.status().velocity, 0);
    pwm.set_error(Status::Ok);
    CHECK(m.clear_faults() == Status::Ok);
    CHECK(m.status().state == MotorState::Disabled);

    // Direction/enable inversion.
    FakePwm ipwm;
    FakeGpio idir;
    FakeGpio ien;
    StepperMotorConfig icfg{};
    icfg.invert_direction = true;
    icfg.enable_inverted = true;
    StepperMotor inv(ipwm, idir, &ien, icfg);
    CHECK(inv.begin() == Status::Ok);
    CHECK(!idir.read()); // forward inverted
    CHECK(ien.read());   // inactive asserts high when inverted
    CHECK(inv.enable() == Status::Ok);
    CHECK(!ien.read());  // active drives low
    CHECK(inv.set_velocity(100) == Status::Ok);
    inv.poll(0);
    inv.poll(100);
    CHECK(!idir.read());
    CHECK(inv.set_velocity(-100) == Status::Ok);
    inv.poll(200);
    CHECK(idir.read());

    // Large dt / max velocity never overflows and clamps position.
    FakePwm hpwm;
    FakeGpio hdir;
    FakeGpio hen;
    StepperMotorConfig hcfg{};
    hcfg.max_velocity_sps = INT32_MAX;
    hcfg.max_accel_sps2 = 0;
    hcfg.step_pwm.frequency_hz = 1000;
    StepperMotor h(hpwm, hdir, &hen, hcfg);
    CHECK(h.begin() == Status::Ok);
    CHECK(h.enable() == Status::Ok);
    CHECK(h.set_velocity(INT32_MAX) == Status::Ok);
    CHECK(h.set_velocity(INT32_MIN) == Status::InvalidArg);
    h.poll(0);
    h.poll(UINT32_MAX);
    CHECK(hpwm.output_enabled());
    CHECK_EQ_INT(h.status().velocity, INT32_MAX);
    CHECK_EQ_INT(h.status().position, 0);
    h.poll(UINT32_MAX - 1); // dt wraps to UINT32_MAX
    CHECK_EQ_INT(h.status().position, INT32_MAX);
    CHECK(h.set_velocity(-INT32_MAX) == Status::Ok);
    h.poll(UINT32_MAX - 2);
    CHECK_EQ_INT(h.status().position, INT32_MAX);
    CHECK(!hdir.read());
    CHECK(h.status().velocity == -INT32_MAX);
    h.poll(UINT32_MAX - 3);
    CHECK_EQ_INT(h.status().position, INT32_MIN);
    CHECK(h.status().velocity == -INT32_MAX);
}

// ---- DC motor -----------------------------------------------------------

DcMotorConfig dc_open_cfg()
{
    DcMotorConfig cfg{};
    cfg.max_duty_bp = 10000;
    cfg.max_velocity_cps = 1000;
    cfg.max_accel_cps2 = 0;
    return cfg;
}

DcMotorConfig dc_closed_cfg()
{
    DcMotorConfig cfg{};
    cfg.encoder.counts_per_rev = 4096;
    cfg.max_duty_bp = 10000;
    cfg.max_velocity_cps = 1000;
    cfg.max_accel_cps2 = 0;
    cfg.position_tolerance = 2;
    cfg.velocity_tolerance_cps = 5;
    cfg.velocity_pid = pid_cfg(10 * kPidOne, 0, 0);
    cfg.velocity_pid.out_min = -10000;
    cfg.velocity_pid.out_max = 10000;
    cfg.position_pid = pid_cfg(10 * kPidOne, 0, 0);
    cfg.position_pid.out_min = -1000;
    cfg.position_pid.out_max = 1000;
    return cfg;
}

Status dc_begin_status(const DcMotorConfig& cfg)
{
    FakePwm pwm;
    FakeGpio in1;
    FakeGpio in2;
    DcMotor m(pwm, in1, in2, nullptr, nullptr, cfg);
    return m.begin();
}

void test_dc_config_and_open_loop()
{
    DcMotorConfig bad = dc_open_cfg();
    bad.pwm.frequency_hz = 0;
    CHECK(dc_begin_status(bad) == Status::InvalidArg);
    bad = dc_open_cfg();
    bad.max_duty_bp = 0;
    CHECK(dc_begin_status(bad) == Status::InvalidArg);
    bad = dc_open_cfg();
    bad.max_duty_bp = 10001;
    CHECK(dc_begin_status(bad) == Status::InvalidArg);
    bad = dc_open_cfg();
    bad.max_velocity_cps = 0;
    CHECK(dc_begin_status(bad) == Status::InvalidArg);
    bad = dc_open_cfg();
    bad.max_accel_cps2 = -1;
    CHECK(dc_begin_status(bad) == Status::InvalidArg);
    bad = dc_open_cfg();
    bad.position_tolerance = -1;
    CHECK(dc_begin_status(bad) == Status::InvalidArg);
    bad = dc_open_cfg();
    bad.velocity_tolerance_cps = -1;
    CHECK(dc_begin_status(bad) == Status::InvalidArg);
    bad = dc_closed_cfg();
    bad.velocity_pid.out_min = 1;
    bad.velocity_pid.out_max = 0;
    CHECK(dc_begin_status(bad) == Status::InvalidArg);
    bad = dc_closed_cfg();
    bad.position_pid.integral_min = 1;
    bad.position_pid.integral_max = 0;
    CHECK(dc_begin_status(bad) == Status::InvalidArg);

    FakePwm pwm;
    FakeGpio in1;
    FakeGpio in2;
    FakeGpio en;
    DcMotorConfig cfg = dc_open_cfg();
    DcMotor m(pwm, in1, in2, nullptr, &en, cfg);
    CHECK(m.capabilities() ==
          (MotorCapability::Velocity | MotorCapability::Brake));
    CHECK(m.enable() == Status::Closed);
    CHECK(m.set_velocity(100) == Status::Closed);
    CHECK(m.set_position(10) == Status::Closed);
    CHECK(m.stop(StopMode::Coast) == Status::Closed);
    CHECK(m.stop(StopMode::Brake) == Status::Closed);
    CHECK(m.home() == Status::Closed);
    CHECK(m.clear_faults() == Status::Closed);

    CHECK(m.begin() == Status::Ok);
    CHECK(pwm.begun());
    CHECK(pwm.config().frequency_hz == 1000);
    CHECK(pwm.config().duty_bp == 0);
    CHECK(!pwm.output_enabled());
    CHECK(!in1.read());
    CHECK(!in2.read());
    CHECK(!en.read());
    CHECK(m.status().state == MotorState::Disabled);

    CHECK(m.set_velocity(100) == Status::Closed);
    CHECK(m.set_position(10) == Status::Closed);
    CHECK(m.stop(StopMode::Hold) == Status::Closed);
    CHECK(m.stop(StopMode::Brake) == Status::Closed);
    CHECK(m.stop(StopMode::Coast) == Status::Ok);
    CHECK(!m.status().enabled);

    CHECK(m.enable() == Status::Ok);
    CHECK(m.enable() == Status::Ok);
    CHECK(m.status().enabled);
    CHECK(m.status().state == MotorState::Idle);
    CHECK(en.read());
    CHECK(!pwm.output_enabled());

    CHECK(m.set_velocity(1001) == Status::InvalidArg);
    CHECK(m.set_velocity(-1001) == Status::InvalidArg);
    CHECK(m.set_velocity(INT32_MAX) == Status::InvalidArg);
    CHECK(m.set_velocity(INT32_MIN) == Status::InvalidArg);

    CHECK(m.set_velocity(500) == Status::Ok);
    CHECK(pwm.duty_bp() == 5000);
    CHECK(pwm.output_enabled());
    CHECK(in1.read());
    CHECK(!in2.read());
    CHECK(m.status().mode == MotorMode::Velocity);
    CHECK(m.status().state == MotorState::Running);
    CHECK_EQ_INT(m.status().velocity, 500);
    CHECK_EQ_INT(m.status().target, 500);
    CHECK_EQ_INT(m.status().duty_bp, 5000);

    // Open-loop drive must keep its duty across polls (no encoder feedback).
    const uint32_t duty_writes = pwm.duty_writes();
    const uint32_t enable_writes = pwm.enable_writes();
    m.poll(0);
    m.poll(100);
    m.poll(250);
    CHECK(pwm.duty_bp() == 5000);
    CHECK(pwm.output_enabled());
    CHECK_EQ_INT(pwm.duty_writes(), duty_writes);
    CHECK_EQ_INT(pwm.enable_writes(), enable_writes);
    CHECK_EQ_INT(m.status().velocity, 500);

    CHECK(m.set_velocity(-500) == Status::Ok);
    CHECK(pwm.duty_bp() == 5000);
    CHECK(!in1.read());
    CHECK(in2.read());
    CHECK_EQ_INT(m.status().duty_bp, 5000);
    CHECK_EQ_INT(m.status().target, -500);
    CHECK_EQ_INT(m.status().velocity, -500);
    CHECK(!en.read() == false); // still enabled

    // Rounding and minimum nonzero duty.
    CHECK(m.set_velocity(501) == Status::Ok);
    CHECK(pwm.duty_bp() == 5010);
    CHECK(m.set_velocity(-501) == Status::Ok);
    CHECK(pwm.duty_bp() == 5010);
    CHECK(m.set_position(10) == Status::Unsupported);
    CHECK(m.home() == Status::Unsupported);
    CHECK(m.stop(StopMode::Hold) == Status::Unsupported);

    // Brake drives both half-bridge legs with max duty.
    CHECK(m.set_velocity(300) == Status::Ok);
    CHECK(m.stop(StopMode::Brake) == Status::Ok);
    CHECK(in1.read());
    CHECK(in2.read());
    CHECK(pwm.duty_bp() == 10000);
    CHECK(pwm.output_enabled());
    CHECK(m.status().mode == MotorMode::Idle);
    CHECK(m.status().state == MotorState::Idle);
    CHECK(m.status().enabled);
    CHECK_EQ_INT(m.status().duty_bp, 10000);
    CHECK_EQ_INT(m.status().velocity, 0);
    CHECK(m.stop(static_cast<StopMode>(99)) == Status::InvalidArg);

    CHECK(m.set_velocity(200) == Status::Ok);
    m.disable();
    CHECK(!m.status().enabled);
    CHECK(m.status().state == MotorState::Disabled);
    CHECK(!pwm.output_enabled());
    CHECK(pwm.duty_bp() == 0);
    CHECK(!in1.read());
    CHECK(!in2.read());
    CHECK(!en.read());
    m.disable();

    // Zero velocity is a coast stop and disables the driver.
    CHECK(m.enable() == Status::Ok);
    CHECK(m.set_velocity(250) == Status::Ok);
    CHECK(pwm.duty_bp() == 2500);
    CHECK(m.set_velocity(0) == Status::Ok);
    CHECK(!m.status().enabled);
    CHECK(m.status().state == MotorState::Disabled);
    CHECK(!pwm.output_enabled());
    CHECK(pwm.duty_bp() == 0);
    CHECK(!in1.read());
    CHECK(!in2.read());
    CHECK(!en.read());

    // Minimum nonzero duty is one basis point.
    FakePwm pwm2;
    FakeGpio a2;
    FakeGpio b2;
    DcMotorConfig tiny = dc_open_cfg();
    tiny.max_velocity_cps = 100000;
    tiny.max_duty_bp = 100;
    DcMotor m2(pwm2, a2, b2, nullptr, nullptr, tiny);
    CHECK(m2.begin() == Status::Ok);
    CHECK(m2.enable() == Status::Ok);
    CHECK(m2.set_velocity(1) == Status::Ok);
    CHECK(pwm2.duty_bp() == 1);
    CHECK(m2.set_velocity(-1) == Status::Ok);
    CHECK(pwm2.duty_bp() == 1);

    // Enable pin polarity.
    FakePwm pwm3;
    FakeGpio a3;
    FakeGpio b3;
    FakeGpio e3;
    DcMotorConfig inv = dc_open_cfg();
    inv.enable_inverted = true;
    DcMotor m3(pwm3, a3, b3, nullptr, &e3, inv);
    CHECK(m3.begin() == Status::Ok);
    CHECK(e3.read()); // inactive high when inverted
    CHECK(m3.enable() == Status::Ok);
    CHECK(!e3.read()); // active low
    m3.disable();
    CHECK(e3.read());
}

void test_dc_closed_loop_velocity()
{
    FakePwm pwm;
    FakeGpio in1;
    FakeGpio in2;
    FakeGpio en;
    FakeEncoder enc;
    DcMotorConfig cfg = dc_closed_cfg();
    DcMotor m(pwm, in1, in2, &enc, &en, cfg);
    CHECK(m.capabilities() ==
          (MotorCapability::Velocity | MotorCapability::Brake |
           MotorCapability::Position | MotorCapability::Homing |
           MotorCapability::Feedback));
    CHECK(m.begin() == Status::Ok);
    CHECK(enc.begun());
    CHECK(enc.config().counts_per_rev == 4096);
    CHECK(m.enable() == Status::Ok);

    CHECK(m.set_velocity(100) == Status::Ok);
    CHECK(pwm.duty_bp() == 1000); // immediate open-loop feedforward
    CHECK(pwm.output_enabled());
    CHECK(in1.read());
    CHECK(!in2.read());
    CHECK(m.status().mode == MotorMode::Velocity);
    CHECK(m.status().state == MotorState::Running);
    CHECK_EQ_INT(m.status().velocity, 0);
    CHECK_EQ_INT(m.status().target, 100);
    CHECK_EQ_INT(m.status().duty_bp, 1000);

    m.poll(0); // baseline
    CHECK_EQ_INT(m.status().position, 0);
    m.poll(100); // feedback still 0 -> PID saturates at error*10
    CHECK(pwm.duty_bp() == 1000);
    CHECK_EQ_INT(m.status().velocity, 0);

    enc.set_counts(5);
    m.poll(200); // 5 counts / 100ms = 50 cps, error 50 -> duty 500
    CHECK_EQ_INT(m.status().position, 5);
    CHECK_EQ_INT(m.status().velocity, 50);
    CHECK_EQ_INT(m.status().duty_bp, 500);
    CHECK(pwm.duty_bp() == 500);
    CHECK(pwm.output_enabled());
    CHECK(in1.read());

    CHECK(m.set_velocity(-100) == Status::Ok);
    CHECK(!in1.read());
    CHECK(in2.read());
    CHECK_EQ_INT(m.status().target, -100);
    CHECK_EQ_INT(m.status().duty_bp, 1000);
    CHECK_EQ_INT(m.status().velocity, 50);

    m.poll(300); // feedback 0 -> error -100 -> duty -1000
    CHECK_EQ_INT(m.status().velocity, 0);
    CHECK_EQ_INT(m.status().duty_bp, 1000);
    CHECK(!in1.read());
    CHECK(in2.read());
    CHECK(pwm.duty_bp() == 1000);

    CHECK(m.set_velocity(1000) == Status::Ok);
    CHECK(m.set_velocity(-1000) == Status::Ok);
    CHECK(m.set_velocity(1001) == Status::InvalidArg);
    CHECK(m.set_velocity(-1001) == Status::InvalidArg);
    CHECK(m.set_velocity(0) == Status::Ok);
    CHECK(!m.status().enabled);
    CHECK(m.status().state == MotorState::Disabled);
    CHECK(!pwm.output_enabled());
    CHECK(!in1.read());
    CHECK(!in2.read());
    CHECK(!en.read());
    CHECK_EQ_INT(m.status().position, 5);

    // Re-enable establishes a fresh feedback baseline.
    CHECK(m.enable() == Status::Ok);
    CHECK(m.set_velocity(100) == Status::Ok);
    m.poll(0);
    m.poll(100);
    CHECK_EQ_INT(m.status().velocity, 0);
    CHECK_EQ_INT(m.status().position, 5);

    // Acceleration-limited velocity loop.
    FakePwm pwm2;
    FakeGpio a2;
    FakeGpio b2;
    FakeEncoder enc2;
    DcMotorConfig acc = dc_closed_cfg();
    acc.max_accel_cps2 = 1000;
    DcMotor m2(pwm2, a2, b2, &enc2, nullptr, acc);
    CHECK(m2.begin() == Status::Ok);
    CHECK(m2.enable() == Status::Ok);
    CHECK(m2.set_velocity(500) == Status::Ok);
    CHECK(!pwm2.output_enabled());
    CHECK_EQ_INT(m2.status().duty_bp, 0);
    m2.poll(0);
    m2.poll(100); // ramp setpoint 100 -> duty 1000
    CHECK_EQ_INT(pwm2.duty_bp(), 1000);
    CHECK_EQ_INT(m2.status().velocity, 0);
    m2.poll(200); // ramp setpoint 200 -> duty 2000
    CHECK_EQ_INT(pwm2.duty_bp(), 2000);
    enc2.set_counts(10);
    m2.poll(300); // feedback 100cps, setpoint 300 -> duty 2000
    CHECK_EQ_INT(m2.status().position, 10);
    CHECK_EQ_INT(m2.status().velocity, 100);
    CHECK_EQ_INT(pwm2.duty_bp(), 2000);

    const uint32_t writes = pwm2.duty_writes();
    enc2.set_counts(12);
    m2.poll(300); // dt == 0: position follows encoder, no loop update
    CHECK_EQ_INT(m2.status().position, 12);
    CHECK_EQ_INT(m2.status().velocity, 100);
    CHECK_EQ_INT(pwm2.duty_writes(), writes);

    // No derivative kick at zero error with pure P controller.
    enc2.set_counts(20);
    m2.poll(400); // delta 10 over 100ms -> 100cps, setpoint 400 -> duty 3000
    CHECK_EQ_INT(m2.status().position, 20);
    CHECK_EQ_INT(m2.status().velocity, 100);
    CHECK_EQ_INT(pwm2.duty_bp(), 3000);

    m2.disable();
}

void test_dc_closed_loop_position_and_hold()
{
    FakePwm pwm;
    FakeGpio in1;
    FakeGpio in2;
    FakeGpio en;
    FakeEncoder enc;
    DcMotorConfig cfg = dc_closed_cfg();
    DcMotor m(pwm, in1, in2, &enc, &en, cfg);
    CHECK(m.begin() == Status::Ok);
    CHECK(m.enable() == Status::Ok);
    CHECK(m.set_position(100) == Status::Ok);
    CHECK(m.status().mode == MotorMode::Position);
    CHECK(m.status().state == MotorState::Running);
    CHECK_EQ_INT(m.status().target, 100);

    m.poll(0); // baseline
    m.poll(100); // pos error 100 -> velocity setpoint 1000 -> duty 10000
    CHECK_EQ_INT(m.status().position, 0);
    CHECK_EQ_INT(m.status().velocity, 0);
    CHECK_EQ_INT(m.status().duty_bp, 10000);
    CHECK(pwm.duty_bp() == 10000);
    CHECK(pwm.output_enabled());
    CHECK(in1.read());
    CHECK(!in2.read());

    enc.set_counts(50);
    m.poll(200); // velocity 500 matches setpoint -> duty 0
    CHECK_EQ_INT(m.status().position, 50);
    CHECK_EQ_INT(m.status().velocity, 500);
    CHECK_EQ_INT(m.status().duty_bp, 0);
    CHECK(!pwm.output_enabled());
    CHECK(pwm.duty_bp() == 0);
    CHECK(m.status().mode == MotorMode::Position);

    enc.set_counts(101);
    m.poll(300); // overshoot by 1, velocity 510 -> reverse drive
    CHECK_EQ_INT(m.status().position, 101);
    CHECK_EQ_INT(m.status().velocity, 510);
    CHECK_EQ_INT(m.status().duty_bp, 5200);
    CHECK(!in1.read());
    CHECK(in2.read());
    CHECK(pwm.duty_bp() == 5200);

    m.poll(400); // stopped inside both tolerances -> settle and idle
    CHECK_EQ_INT(m.status().position, 101);
    CHECK_EQ_INT(m.status().velocity, 0);
    CHECK(m.status().mode == MotorMode::Idle);
    CHECK(m.status().state == MotorState::Idle);
    CHECK_EQ_INT(m.status().target, 0);
    CHECK_EQ_INT(m.status().duty_bp, 0);
    CHECK(!pwm.output_enabled());
    CHECK(!in1.read());
    CHECK(!in2.read());
    CHECK(m.status().enabled);

    // Tolerance boundaries are inclusive.
    FakePwm bpwm;
    FakeGpio ba;
    FakeGpio bb;
    FakeEncoder benc;
    DcMotorConfig bcfg = dc_closed_cfg();
    bcfg.velocity_pid = pid_cfg(0, 0, 0);
    bcfg.position_pid = pid_cfg(0, 0, 0);
    bcfg.position_tolerance = 2;
    bcfg.velocity_tolerance_cps = 80;
    DcMotor bm(bpwm, ba, bb, &benc, nullptr, bcfg);
    CHECK(bm.begin() == Status::Ok);
    CHECK(bm.enable() == Status::Ok);
    CHECK(bm.set_position(10) == Status::Ok);
    bm.poll(0);
    benc.set_counts(6);
    bm.poll(100); // pos error 4 > 2, must stay positioning
    CHECK_EQ_INT(bm.status().position, 6);
    CHECK_EQ_INT(bm.status().velocity, 60);
    CHECK(bm.status().mode == MotorMode::Position);
    CHECK(bm.status().state == MotorState::Running);
    benc.set_counts(8);
    bm.poll(200); // pos error 2 == tol, velocity 20 <= 80 -> settle
    CHECK_EQ_INT(bm.status().position, 8);
    CHECK_EQ_INT(bm.status().velocity, 20);
    CHECK(bm.status().mode == MotorMode::Idle);
    CHECK(bm.status().state == MotorState::Idle);
    CHECK(!bpwm.output_enabled());

    // Hold mode actively corrects displacement and coasts at rest.
    FakePwm hpwm;
    FakeGpio ha;
    FakeGpio hb;
    FakeGpio hen;
    FakeEncoder henc;
    DcMotor hm(hpwm, ha, hb, &henc, &hen, cfg);
    CHECK(hm.begin() == Status::Ok);
    CHECK(hm.enable() == Status::Ok);
    CHECK(hm.stop(StopMode::Hold) == Status::Ok);
    CHECK(hm.status().mode == MotorMode::Position);
    CHECK_EQ_INT(hm.status().target, 0);
    CHECK(hm.status().enabled);
    CHECK(hen.read());
    hm.poll(0);
    henc.set_counts(10);
    hm.poll(100); // displaced +10, velocity 100 -> drive negative
    CHECK_EQ_INT(hm.status().position, 10);
    CHECK_EQ_INT(hm.status().velocity, 100);
    CHECK(hm.status().duty_bp == 2000);
    CHECK(!ha.read());
    CHECK(hb.read());
    hm.poll(200); // stationary but off target -> keep correcting
    CHECK_EQ_INT(hm.status().position, 10);
    CHECK_EQ_INT(hm.status().velocity, 0);
    CHECK(hm.status().mode == MotorMode::Position);
    CHECK_EQ_INT(hm.status().duty_bp, 1000);
    henc.set_counts(0);
    hm.poll(300); // returning at -100 cps -> reverses drive to brake
    CHECK_EQ_INT(hm.status().position, 0);
    CHECK_EQ_INT(hm.status().velocity, -100);
    CHECK_EQ_INT(hm.status().duty_bp, 1000);
    CHECK(ha.read());
    CHECK(!hb.read());
    hm.poll(400); // on target at rest -> output off but still holding mode
    CHECK_EQ_INT(hm.status().position, 0);
    CHECK_EQ_INT(hm.status().velocity, 0);
    CHECK(hm.status().mode == MotorMode::Position);
    CHECK_EQ_INT(hm.status().duty_bp, 0);
    CHECK(!hpwm.output_enabled());
    CHECK(hm.status().enabled);
    CHECK(hm.status().state == MotorState::Running);

    // Hold on a motor without an encoder is unsupported; disabled is closed.
    FakePwm npwm;
    FakeGpio na;
    FakeGpio nb;
    DcMotor nm(npwm, na, nb, nullptr, nullptr, dc_open_cfg());
    CHECK(nm.begin() == Status::Ok);
    CHECK(nm.stop(StopMode::Hold) == Status::Closed);
    CHECK(nm.enable() == Status::Ok);
    CHECK(nm.stop(StopMode::Hold) == Status::Unsupported);
}

void test_dc_home_wrap_and_faults()
{
    // Encoder wrap-safe velocity/position tracking.
    FakePwm pwm;
    FakeGpio in1;
    FakeGpio in2;
    FakeGpio en;
    FakeEncoder enc;
    DcMotorConfig cfg = dc_closed_cfg();
    cfg.position_tolerance = 2;
    cfg.velocity_tolerance_cps = 5;
    DcMotor m(pwm, in1, in2, &enc, &en, cfg);
    CHECK(m.begin() == Status::Ok);
    CHECK(m.enable() == Status::Ok);
    m.poll(0); // baseline

    enc.set_counts(INT32_MAX);
    m.poll(100);
    CHECK_EQ_INT(m.status().position, INT32_MAX);
    CHECK_EQ_INT(m.status().velocity, INT32_MAX);

    enc.set_counts(INT32_MIN);
    m.poll(200); // +1 count across the signed wrap
    CHECK_EQ_INT(m.status().position, INT32_MIN);
    CHECK_EQ_INT(m.status().velocity, 10);

    enc.set_counts(INT32_MAX);
    m.poll(300); // -1 count across the signed wrap
    CHECK_EQ_INT(m.status().position, INT32_MAX);
    CHECK_EQ_INT(m.status().velocity, -10);

    // Home zeroes encoder and tracked position; disabled motors may home.
    m.poll(400); // settle velocity to 0
    CHECK(m.home() == Status::Ok);
    CHECK_EQ_INT(enc.reset_count(), 1);
    CHECK_EQ_INT(enc.position().value(), 0);
    CHECK_EQ_INT(m.status().position, 0);
    CHECK_EQ_INT(m.status().velocity, 0);
    CHECK_EQ_INT(m.status().target, 0);
    CHECK(m.status().mode == MotorMode::Idle);
    CHECK(m.status().enabled);
    CHECK(enc.begun());

    // Encoder read error during poll latches a fault and disables outputs.
    enc.set_error(Status::IoError);
    enc.set_counts(55);
    m.poll(500);
    CHECK(m.status().state == MotorState::Fault);
    CHECK(m.status().faults == MotorFault::Encoder);
    CHECK(!m.status().enabled);
    CHECK(!pwm.output_enabled());
    CHECK(!in1.read());
    CHECK(!in2.read());
    CHECK(!en.read());
    CHECK(m.enable() == Status::Busy);
    CHECK(m.set_velocity(100) == Status::Busy);
    CHECK(m.set_position(10) == Status::Busy);
    CHECK(m.set_velocity(0) == Status::Busy);
    CHECK(m.home() == Status::Busy);
    CHECK(m.stop(StopMode::Brake) == Status::Busy);
    CHECK(m.stop(StopMode::Hold) == Status::Busy);
    CHECK(m.stop(StopMode::Coast) == Status::Ok);
    CHECK(m.clear_faults() == Status::IoError);
    CHECK(m.status().faults == MotorFault::Encoder);

    enc.set_error(Status::Ok);
    CHECK(m.clear_faults() == Status::Ok);
    CHECK(m.status().faults == MotorFault::None);
    CHECK(m.status().state == MotorState::Disabled);
    CHECK_EQ_INT(m.status().position, 55); // restored from encoder
    CHECK(!en.read());
    CHECK(m.enable() == Status::Ok);

    // Encoder reset error during home.
    enc.set_error(Status::IoError);
    CHECK(m.home() == Status::IoError);
    CHECK(m.status().faults == MotorFault::Encoder);
    CHECK(!m.status().enabled);
    enc.set_error(Status::Ok);
    CHECK(m.clear_faults() == Status::Ok);
    CHECK_EQ_INT(m.status().position, 55);

    // PWM failure during open-loop drive.
    FakePwm opwm;
    FakeGpio oa;
    FakeGpio ob;
    FakeGpio oen;
    DcMotor om(opwm, oa, ob, nullptr, &oen, dc_open_cfg());
    CHECK(om.begin() == Status::Ok);
    CHECK(om.enable() == Status::Ok);
    opwm.set_error(Status::IoError);
    CHECK(om.set_velocity(500) == Status::IoError);
    CHECK(om.status().state == MotorState::Fault);
    CHECK(om.status().faults == MotorFault::Driver);
    CHECK(!om.status().enabled);
    CHECK(!oa.read());
    CHECK(!ob.read());
    CHECK(!oen.read());
    CHECK(om.enable() == Status::Busy);
    CHECK(om.set_velocity(100) == Status::Busy);
    CHECK(om.stop(StopMode::Brake) == Status::Busy);
    CHECK(om.stop(StopMode::Coast) == Status::IoError);
    CHECK(om.clear_faults() == Status::IoError);
    opwm.set_error(Status::Ok);
    CHECK(om.clear_faults() == Status::Ok);
    CHECK(om.status().faults == MotorFault::None);
    CHECK(om.status().state == MotorState::Disabled);
    CHECK(!opwm.output_enabled());
    CHECK(opwm.duty_bp() == 0);
    CHECK(!oen.read());
    CHECK(om.enable() == Status::Ok);
    CHECK(om.set_velocity(500) == Status::Ok);
    CHECK(opwm.duty_bp() == 5000);

    // PWM error while starting the motor.
    FakePwm ipwm;
    FakeGpio ia;
    FakeGpio ib;
    DcMotorConfig bad = dc_open_cfg();
    ipwm.set_error(Status::IoError);
    DcMotor im(ipwm, ia, ib, nullptr, nullptr, bad);
    CHECK(im.begin() == Status::IoError);
    CHECK(im.enable() == Status::Closed);
    ipwm.set_error(Status::Ok);
    CHECK(im.begin() == Status::Ok);
    CHECK(im.enable() == Status::Ok);
}

} // namespace

// ---- MotorService -------------------------------------------------------

namespace {

using namespace cogitor::app;

struct FakeTransport final : iot::Transport {
    const char* name() const noexcept override { return "fake"; }

    Status send_status = Status::Ok;
    bool connected_ = false;
    struct Sent {
        iot::Channel ch = iot::Channel::Telemetry;
        std::string json;
        iot::QoS qos = iot::QoS::AtMostOnce;
        bool retain = false;
    };
    std::vector<Sent> sent;

    Status start() override
    {
        if (!connected_) {
            connected_ = true;
            if (on_connected) {
                on_connected();
            }
        }
        return Status::Ok;
    }

    void stop() noexcept override
    {
        if (connected_) {
            connected_ = false;
            if (on_disconnected) {
                on_disconnected();
            }
        }
    }

    bool connected() const noexcept override { return connected_; }

    Status send(iot::Channel ch, std::string_view json, iot::QoS qos,
                bool retain) override
    {
        if (!connected_) {
            return Status::Closed;
        }
        if (send_status != Status::Ok) {
            return send_status;
        }
        sent.push_back(Sent{ch, std::string(json), qos, retain});
        return Status::Ok;
    }

    void emit_connected()
    {
        if (!connected_) {
            connected_ = true;
            if (on_connected) {
                on_connected();
            }
        }
    }

    void emit_disconnected()
    {
        if (connected_) {
            connected_ = false;
            if (on_disconnected) {
                on_disconnected();
            }
        }
    }

    void emit_rpc(std::string_view json)
    {
        if (on_message) {
            on_message(iot::Channel::RpcRequest, json);
        }
    }

    const Sent* last(iot::Channel ch) const
    {
        for (size_t i = sent.size(); i-- > 0;) {
            if (sent[i].ch == ch) {
                return &sent[i];
            }
        }
        return nullptr;
    }

    int count(iot::Channel ch) const
    {
        int n = 0;
        for (const Sent& s : sent) {
            if (s.ch == ch) {
                ++n;
            }
        }
        return n;
    }
};

struct FakeStorage final : hal::Storage {
    Result<size_t> get(std::string_view, std::span<uint8_t>) override
    {
        return Status::NotFound;
    }
    Status set(std::string_view, std::span<const uint8_t>) override
    {
        return Status::Ok;
    }
    Status erase(std::string_view) override { return Status::Ok; }
    Status commit() override { return Status::Ok; }
};

iot::DeviceConfig device_cfg()
{
    iot::DeviceConfig c{};
    c.host = "broker.test";
    c.port = 1883;
    c.product_id = "prod";
    c.device_id = "dev";
    c.access_token = "token";
    return c;
}

struct StubMotor final : Motor {
    Status begin_status = Status::Ok;
    Status enable_status = Status::Ok;
    Status set_velocity_status = Status::Ok;
    Status set_position_status = Status::Ok;
    Status stop_status = Status::Ok;
    Status home_status = Status::Ok;
    Status clear_status = Status::Ok;
    MotorCapability caps = MotorCapability::Velocity | MotorCapability::Position |
                           MotorCapability::Homing | MotorCapability::Brake |
                           MotorCapability::Feedback;
    MotorStatus st{};
    StopMode last_stop = StopMode::Coast;
    int32_t last_value = 0;
    uint32_t last_poll_ms = 0;
    int begin_calls = 0;
    int enable_calls = 0;
    int disable_calls = 0;
    int set_velocity_calls = 0;
    int set_position_calls = 0;
    int stop_calls = 0;
    int home_calls = 0;
    int clear_calls = 0;
    int poll_calls = 0;

    Status begin() override
    {
        ++begin_calls;
        if (begin_status != Status::Ok) {
            return begin_status;
        }
        st = MotorStatus{};
        st.state = MotorState::Disabled;
        st.enabled = false;
        return Status::Ok;
    }

    MotorCapability capabilities() const noexcept override { return caps; }

    Status enable() override
    {
        ++enable_calls;
        if (enable_status != Status::Ok) {
            return enable_status;
        }
        st.enabled = true;
        st.mode = MotorMode::Idle;
        if (st.faults == MotorFault::None) {
            st.state = MotorState::Idle;
        }
        return Status::Ok;
    }

    void disable() override
    {
        ++disable_calls;
        st.enabled = false;
        st.mode = MotorMode::Idle;
        st.state = MotorState::Disabled;
        st.target = 0;
        st.velocity = 0;
        st.duty_bp = 0;
    }

    Status set_velocity(int32_t velocity) override
    {
        ++set_velocity_calls;
        last_value = velocity;
        if (set_velocity_status != Status::Ok) {
            return set_velocity_status;
        }
        if (velocity == 0) {
            st.enabled = false;
            st.state = MotorState::Disabled;
            st.mode = MotorMode::Idle;
            st.target = 0;
            st.velocity = 0;
            st.duty_bp = 0;
        } else {
            st.enabled = true;
            st.mode = MotorMode::Velocity;
            st.target = velocity;
            st.velocity = velocity;
            st.state = MotorState::Running;
        }
        return Status::Ok;
    }

    Status set_position(int32_t position) override
    {
        ++set_position_calls;
        last_value = position;
        if (set_position_status != Status::Ok) {
            return set_position_status;
        }
        st.enabled = true;
        if (position == st.position) {
            st.mode = MotorMode::Idle;
            st.target = position;
            st.velocity = 0;
            st.state = MotorState::Idle;
        } else {
            st.mode = MotorMode::Position;
            st.target = position;
            st.state = MotorState::Running;
        }
        return Status::Ok;
    }

    Status stop(StopMode mode) override
    {
        ++stop_calls;
        last_stop = mode;
        if (stop_status != Status::Ok) {
            return stop_status;
        }
        st.mode = MotorMode::Idle;
        st.target = 0;
        st.velocity = 0;
        st.duty_bp = 0;
        if (mode == StopMode::Coast) {
            st.enabled = false;
            st.state = MotorState::Disabled;
        } else {
            st.state = st.enabled ? MotorState::Idle : MotorState::Disabled;
        }
        return Status::Ok;
    }

    Status home() override
    {
        ++home_calls;
        if (home_status != Status::Ok) {
            return home_status;
        }
        st.position = 0;
        st.target = 0;
        st.velocity = 0;
        st.mode = MotorMode::Idle;
        if (st.faults == MotorFault::None) {
            st.state = st.enabled ? MotorState::Idle : MotorState::Disabled;
        }
        return Status::Ok;
    }

    Status clear_faults() override
    {
        ++clear_calls;
        if (clear_status != Status::Ok) {
            return clear_status;
        }
        st.faults = MotorFault::None;
        st.enabled = false;
        st.mode = MotorMode::Idle;
        st.target = 0;
        st.velocity = 0;
        st.duty_bp = 0;
        st.state = MotorState::Disabled;
        return Status::Ok;
    }

    void poll(uint32_t now_ms) override
    {
        ++poll_calls;
        last_poll_ms = now_ms;
    }

    MotorStatus status() const noexcept override { return st; }
};

struct RpcResult {
    std::string raw;
    int code = -7777;
    std::string data;
};

int response_code(std::string_view json)
{
    JsonReader rd(json);
    std::string_view raw;
    int64_t value = 0;
    if (!rd.find("code", raw) || !JsonReader::as_i64(raw, value)) {
        return -7777;
    }
    return static_cast<int>(value);
}

std::string response_data(std::string_view json)
{
    JsonReader rd(json);
    std::string_view raw;
    if (!rd.find("data", raw)) {
        return {};
    }
    return std::string(raw);
}

RpcResult rpc_call(FakeTransport& tr, std::string_view id,
                   std::string_view method, std::string_view params = "{}")
{
    std::string req = "{\"id\":\"";
    req.append(id);
    req += "\",\"method\":\"";
    req.append(method);
    req += "\",\"params\":";
    req.append(params);
    req += "}";
    const size_t before = tr.sent.size();
    tr.emit_rpc(req);
    RpcResult r{};
    if (tr.sent.size() != before + 1u) {
        ++test::g_checks;
        test::fail(__FILE__, __LINE__, "rpc response count");
        return r;
    }
    const FakeTransport::Sent& s = tr.sent.back();
    ++test::g_checks;
    if (s.ch != iot::Channel::RpcResponse) {
        test::fail(__FILE__, __LINE__, "rpc response channel");
    }
    r.raw = s.json;
    r.code = response_code(r.raw);
    r.data = response_data(r.raw);
    return r;
}

MotorServiceOptions service_opts()
{
    MotorServiceOptions o{};
    o.poll_interval_ms = 10;
    o.telemetry_interval_ms = 0;
    o.command_timeout_ms = 0;
    o.clock = &test::fake_now;
    return o;
}

void test_motor_service_registry()
{
    test::g_fake_now = 0;
    FakeTransport tr;
    FakeStorage stg;
    iot::Session session(tr, device_cfg(), stg);
    Loop loop(loop_hooks());
    MotorService svc(session, loop, service_opts());

    CHECK(std::string_view(svc.name()) == "motor");
    CHECK(!svc.started());
    CHECK(!svc.healthy());
    CHECK_EQ_INT(svc.count(), 0);
    CHECK(svc.options().poll_interval_ms == 10);

    StubMotor m1;
    StubMotor m2;
    const std::string max_id(COGITOR_MOTOR_ID_MAX - 1, 'a');
    const std::string too_long(COGITOR_MOTOR_ID_MAX, 'a');
    const std::string too_long2(COGITOR_MOTOR_ID_MAX + 5, 'b');
    CHECK(svc.add("", m1) == Status::InvalidArg);
    CHECK(svc.add(too_long, m1) == Status::InvalidArg);
    CHECK(svc.add(too_long2, m1) == Status::InvalidArg);
    CHECK_EQ_INT(svc.count(), 0);
    CHECK(svc.add(max_id, m1) == Status::Ok);
    CHECK_EQ_INT(svc.count(), 1);
    CHECK(svc.find(max_id) == &m1);
    CHECK(svc.find("") == nullptr);
    CHECK(svc.find("nope") == nullptr);
    CHECK(svc.add(max_id, m2) == Status::InvalidArg);
    CHECK_EQ_INT(svc.count(), 1);
    CHECK(svc.add("m2", m2) == Status::Ok);
    CHECK_EQ_INT(svc.count(), 2);
    CHECK_EQ_INT(m1.begin_calls, 0);
    CHECK_EQ_INT(m2.begin_calls, 0);

    // Capacity is bounded by COGITOR_MOTOR_MAX_MOTORS.
    MotorService full(session, loop, service_opts());
    std::vector<StubMotor> pool(COGITOR_MOTOR_MAX_MOTORS);
    for (size_t i = 0; i < pool.size(); ++i) {
        const std::string id = "p" + std::to_string(i);
        CHECK(full.add(id, pool[i]) == Status::Ok);
        CHECK(full.find(id) == &pool[i]);
    }
    CHECK_EQ_INT(full.count(), COGITOR_MOTOR_MAX_MOTORS);
    StubMotor overflow;
    CHECK(full.add("overflow", overflow) == Status::NoMem);
    CHECK_EQ_INT(overflow.begin_calls, 0);

    // init() begins every motor once and is idempotent.
    CHECK(svc.init());
    CHECK(svc.init());
    CHECK_EQ_INT(m1.begin_calls, 1);
    CHECK_EQ_INT(m2.begin_calls, 1);
    CHECK(!svc.started());
    CHECK(!svc.healthy());

    // Adding after init immediately begins the new motor.
    StubMotor m3;
    CHECK(svc.add("m3", m3) == Status::Ok);
    CHECK_EQ_INT(m3.begin_calls, 1);

    StubMotor bad;
    bad.begin_status = Status::IoError;
    CHECK(svc.add("bad", bad) == Status::IoError);
    CHECK(svc.find("bad") == nullptr);
    CHECK_EQ_INT(svc.count(), 3);
    CHECK_EQ_INT(bad.begin_calls, 1);
}

void test_motor_service_lifecycle()
{
    test::g_fake_now = 0;
    FakeTransport tr;
    FakeStorage stg;
    iot::Session session(tr, device_cfg(), stg);
    Loop loop(loop_hooks());
    CHECK(session.start() == Status::Ok);
    CHECK(session.online());

    MotorServiceOptions opts = service_opts();
    opts.poll_interval_ms = 10;
    MotorService svc(session, loop, opts);
    StubMotor m;
    CHECK(svc.add("m", m) == Status::Ok);
    CHECK_EQ_INT(m.begin_calls, 0);
    CHECK(svc.start());
    CHECK(svc.started());
    CHECK(svc.healthy());
    CHECK_EQ_INT(m.begin_calls, 1);
    CHECK(svc.start());
    CHECK_EQ_INT(m.begin_calls, 1);

    StubMotor late;
    CHECK(svc.add("late", late) == Status::Busy);
    CHECK_EQ_INT(late.begin_calls, 0);

    const RpcResult status = rpc_call(tr, "s1", "motor.status", "{\"motor\":\"m\"}");
    CHECK(status.code == 0);
    CHECK(status.data ==
          "{\"id\":\"m\",\"enabled\":false,\"state\":\"disabled\","
          "\"mode\":\"idle\",\"faults\":0,\"position\":0,\"velocity\":0,"
          "\"target\":0,\"duty\":0}");

    // Timer drives polls through the Loop.
    test::g_fake_now = 10;
    (void)loop.step(10);
    CHECK_EQ_INT(m.poll_calls, 1);
    CHECK_EQ_INT(m.last_poll_ms, 10);
    CHECK(svc.stats().polls == 1);

    test::g_fake_now = 20;
    (void)loop.step(20);
    CHECK_EQ_INT(m.poll_calls, 2);
    CHECK_EQ_INT(m.last_poll_ms, 20);
    CHECK(svc.stats().polls == 2);

    // Active command is aborted with a coast stop when the service stops.
    const RpcResult run = rpc_call(tr, "s2", "motor.set",
                                   "{\"motor\":\"m\",\"velocity\":100}");
    CHECK(run.code == 0);
    CHECK_EQ_INT(m.set_velocity_calls, 1);
    CHECK_EQ_INT(m.stop_calls, 0);

    svc.stop();
    CHECK(!svc.started());
    CHECK(!svc.healthy());
    CHECK_EQ_INT(m.stop_calls, 1);
    CHECK(m.last_stop == StopMode::Coast);
    CHECK(svc.stats().commands == 1);

    const RpcResult stopped =
        rpc_call(tr, "s3", "motor.status", "{\"motor\":\"m\"}");
    CHECK(stopped.code == 503);
    CHECK(stopped.data.empty());
    const RpcResult set_stopped =
        rpc_call(tr, "s4", "motor.set", "{\"motor\":\"m\",\"velocity\":10}");
    CHECK(set_stopped.code == 503);

    // Stopped timer no longer polls.
    test::g_fake_now = 30;
    (void)loop.step(30);
    CHECK_EQ_INT(m.poll_calls, 2);

    // Restart reuses init and already-registered RPCs.
    CHECK(svc.start());
    CHECK(svc.started());
    CHECK_EQ_INT(m.begin_calls, 1);
    CHECK_EQ_INT(svc.stats().commands, 0);
    CHECK_EQ_INT(svc.stats().polls, 0);
    test::g_fake_now = 40;
    (void)loop.step(40);
    CHECK_EQ_INT(m.poll_calls, 3);
    const RpcResult restarted =
        rpc_call(tr, "s5", "motor.status", "{\"motor\":\"m\"}");
    CHECK(restarted.code == 0);

    // A motor added while stopped is initialized immediately and used on start.
    test::g_fake_now = 40;
    svc.stop();
    StubMotor m2;
    CHECK(svc.add("m2", m2) == Status::Ok);
    CHECK_EQ_INT(m2.begin_calls, 1);
    CHECK(svc.start());
    CHECK_EQ_INT(m2.begin_calls, 1);
    const RpcResult s2 =
        rpc_call(tr, "s6", "motor.status", "{\"motor\":\"m2\"}");
    CHECK(s2.code == 0);
    svc.stop();

    // A failing begin prevents start and can be recovered after a retry.
    FakeTransport tr2;
    FakeStorage stg2;
    iot::Session session2(tr2, device_cfg(), stg2);
    Loop loop2(loop_hooks());
    MotorService svc2(session2, loop2, service_opts());
    StubMotor bad;
    bad.begin_status = Status::IoError;
    CHECK(svc2.add("bad", bad) == Status::Ok);
    CHECK(!svc2.init());
    CHECK(!svc2.started());
    CHECK_EQ_INT(bad.begin_calls, 1);
    CHECK(!svc2.start());
    CHECK_EQ_INT(bad.begin_calls, 2);
    CHECK(!svc2.started());
    bad.begin_status = Status::Ok;
    CHECK(svc2.start());
    CHECK_EQ_INT(bad.begin_calls, 3);
    CHECK(svc2.started());
    svc2.stop();
}

void test_motor_service_rpc()
{
    test::g_fake_now = 0;
    FakeTransport tr;
    FakeStorage stg;
    iot::Session session(tr, device_cfg(), stg);
    Loop loop(loop_hooks());
    CHECK(session.start() == Status::Ok);
    MotorService svc(session, loop, service_opts());
    StubMotor m;
    StubMotor limited;
    limited.caps = MotorCapability::None;
    CHECK(svc.add("m", m) == Status::Ok);
    CHECK(svc.add("limited", limited) == Status::Ok);
    CHECK(svc.start());
    CHECK(m.begin_calls == 1);
    CHECK(limited.begin_calls == 1);

    // Parameter validation.
    CHECK(rpc_call(tr, "r1", "motor.status", "{}").code == 400);
    CHECK(rpc_call(tr, "r2", "motor.status", "{\"motor\":\"\"}").code == 400);
    CHECK(rpc_call(tr, "r3", "motor.status", "{\"motor\":5}").code == 400);
    const std::string long_id(COGITOR_MOTOR_ID_MAX + 3, 'x');
    CHECK(rpc_call(tr, "r4", "motor.status",
                   "{\"motor\":\"" + long_id + "\"}")
              .code == 400);
    CHECK(rpc_call(tr, "r5", "motor.status",
                   "{\"motor\":\"missing\"}")
              .code == 404);
    CHECK(rpc_call(tr, "r6", "motor.stop",
                   "{\"motor\":\"missing\"}")
              .code == 404);
    CHECK(rpc_call(tr, "r7", "motor.home",
                   "{\"motor\":\"missing\"}")
              .code == 404);
    CHECK(rpc_call(tr, "r8", "motor.clear_faults",
                   "{\"motor\":\"missing\"}")
              .code == 404);
    CHECK(rpc_call(tr, "r9", "motor.set",
                   "{\"motor\":\"missing\",\"velocity\":1}")
              .code == 404);

    // motor.set requires exactly one integer in-range target.
    CHECK(rpc_call(tr, "v1", "motor.set", "{\"motor\":\"m\"}").code == 400);
    CHECK(rpc_call(tr, "v2", "motor.set",
                   "{\"motor\":\"m\",\"velocity\":1,\"position\":1}")
              .code == 400);
    CHECK(rpc_call(tr, "v3", "motor.set",
                   "{\"motor\":\"m\",\"velocity\":\"10\"}")
              .code == 400);
    CHECK(rpc_call(tr, "v4", "motor.set",
                   "{\"motor\":\"m\",\"velocity\":1.5}")
              .code == 400);
    CHECK(rpc_call(tr, "v5", "motor.set",
                   "{\"motor\":\"m\",\"velocity\":2147483648}")
              .code == 400);
    CHECK(rpc_call(tr, "v6", "motor.set",
                   "{\"motor\":\"m\",\"position\":-2147483649}")
              .code == 400);
    CHECK(rpc_call(tr, "v7", "motor.set",
                   "{\"motor\":\"m\",\"position\":true}")
              .code == 400);
    CHECK_EQ_INT(m.enable_calls, 0);
    CHECK_EQ_INT(m.set_velocity_calls, 0);
    CHECK_EQ_INT(m.set_position_calls, 0);

    // Combined faults block commands until cleared.
    m.st.faults = MotorFault::Driver;
    m.st.state = MotorState::Disabled;
    CHECK(rpc_call(tr, "f1", "motor.set",
                   "{\"motor\":\"m\",\"velocity\":10}")
              .code == 409);
    CHECK(rpc_call(tr, "f2", "motor.set",
                   "{\"motor\":\"m\",\"position\":10}")
              .code == 409);
    CHECK(rpc_call(tr, "f3", "motor.home", "{\"motor\":\"m\"}").code == 409);
    const RpcResult sfault =
        rpc_call(tr, "f4", "motor.status", "{\"motor\":\"m\"}");
    CHECK(sfault.code == 0);
    CHECK(sfault.data ==
          "{\"id\":\"m\",\"enabled\":false,\"state\":\"fault\","
          "\"mode\":\"idle\",\"faults\":2,\"position\":0,\"velocity\":0,"
          "\"target\":0,\"duty\":0}");
    m.clear_status = Status::IoError;
    CHECK(rpc_call(tr, "f5", "motor.clear_faults", "{\"motor\":\"m\"}")
              .code == 500);
    CHECK_EQ_INT(m.clear_calls, 1);
    CHECK(m.st.faults == MotorFault::Driver);
    m.clear_status = Status::Ok;
    const RpcResult cleared =
        rpc_call(tr, "f6", "motor.clear_faults", "{\"motor\":\"m\"}");
    CHECK(cleared.code == 0);
    CHECK_EQ_INT(m.clear_calls, 2);
    CHECK(m.st.faults == MotorFault::None);
    CHECK(cleared.data ==
          "{\"id\":\"m\",\"enabled\":false,\"state\":\"disabled\","
          "\"mode\":\"idle\",\"faults\":0,\"position\":0,\"velocity\":0,"
          "\"target\":0,\"duty\":0}");

    // Capability checks.
    CHECK(rpc_call(tr, "c1", "motor.set",
                   "{\"motor\":\"limited\",\"velocity\":10}")
              .code == 501);
    CHECK(rpc_call(tr, "c2", "motor.set",
                   "{\"motor\":\"limited\",\"position\":10}")
              .code == 501);
    CHECK(rpc_call(tr, "c3", "motor.home", "{\"motor\":\"limited\"}")
              .code == 501);
    CHECK_EQ_INT(limited.enable_calls, 0);
    CHECK_EQ_INT(limited.home_calls, 0);
    const RpcResult lim_stop =
        rpc_call(tr, "c4", "motor.stop", "{\"motor\":\"limited\"}");
    CHECK(lim_stop.code == 0);
    CHECK_EQ_INT(limited.stop_calls, 1);

    // Successful velocity set auto-enables and reports a snapshot.
    const uint32_t commands_before_vel = svc.stats().commands;
    const RpcResult vel = rpc_call(
        tr, "set1", "motor.set", "{\"motor\":\"m\",\"velocity\":123}");
    CHECK(vel.code == 0);
    CHECK_EQ_INT(m.enable_calls, 1);
    CHECK_EQ_INT(m.set_velocity_calls, 1);
    CHECK_EQ_INT(m.last_value, 123);
    CHECK(vel.data ==
          "{\"id\":\"m\",\"enabled\":true,\"state\":\"running\","
          "\"mode\":\"velocity\",\"faults\":0,\"position\":0,\"velocity\":123,"
          "\"target\":123,\"duty\":0}");
    CHECK(svc.stats().commands == commands_before_vel + 1u);

    // Successful position set.
    const uint32_t commands_before_pos = svc.stats().commands;
    const RpcResult pos = rpc_call(
        tr, "set2", "motor.set", "{\"motor\":\"m\",\"position\":100}");
    CHECK(pos.code == 0);
    CHECK_EQ_INT(m.set_position_calls, 1);
    CHECK_EQ_INT(m.last_value, 100);
    CHECK(pos.data ==
          "{\"id\":\"m\",\"enabled\":true,\"state\":\"running\","
          "\"mode\":\"position\",\"faults\":0,\"position\":0,\"velocity\":123,"
          "\"target\":100,\"duty\":0}");
    CHECK(svc.stats().commands == commands_before_pos + 1u);

    // Position equal to the current position completes immediately.
    m.st.position = 100;
    const RpcResult pos_same = rpc_call(
        tr, "set3", "motor.set", "{\"motor\":\"m\",\"position\":100}");
    CHECK(pos_same.code == 0);
    CHECK(pos_same.data ==
          "{\"id\":\"m\",\"enabled\":true,\"state\":\"idle\","
          "\"mode\":\"idle\",\"faults\":0,\"position\":100,\"velocity\":0,"
          "\"target\":100,\"duty\":0}");

    // Zero velocity is accepted and reports a disabled motor.
    const RpcResult zero = rpc_call(
        tr, "set4", "motor.set", "{\"motor\":\"m\",\"velocity\":0}");
    CHECK(zero.code == 0);
    CHECK(zero.data ==
          "{\"id\":\"m\",\"enabled\":false,\"state\":\"disabled\","
          "\"mode\":\"idle\",\"faults\":0,\"position\":100,\"velocity\":0,"
          "\"target\":0,\"duty\":0}");
    CHECK_EQ_INT(m.set_velocity_calls, 2);

    // Driver error statuses map to response codes.
    m.enable_status = Status::Closed;
    CHECK(rpc_call(tr, "e1", "motor.set",
                   "{\"motor\":\"m\",\"velocity\":10}")
              .code == 409);
    m.enable_status = Status::Ok;
    m.set_velocity_status = Status::InvalidArg;
    CHECK(rpc_call(tr, "e2", "motor.set",
                   "{\"motor\":\"m\",\"velocity\":10}")
              .code == 400);
    m.set_velocity_status = Status::Unsupported;
    CHECK(rpc_call(tr, "e3", "motor.set",
                   "{\"motor\":\"m\",\"velocity\":10}")
              .code == 501);
    m.set_velocity_status = Status::Busy;
    CHECK(rpc_call(tr, "e4", "motor.set",
                   "{\"motor\":\"m\",\"velocity\":10}")
              .code == 409);
    m.set_velocity_status = Status::IoError;
    CHECK(rpc_call(tr, "e5", "motor.set",
                   "{\"motor\":\"m\",\"velocity\":10}")
              .code == 500);
    m.set_velocity_status = Status::Ok;
    m.set_position_status = Status::Timeout;
    CHECK(rpc_call(tr, "e6", "motor.set",
                   "{\"motor\":\"m\",\"position\":5}")
              .code == 504);
    m.set_position_status = Status::Ok;

    // Stop defaults to coast and accepts brake/hold.
    CHECK(rpc_call(tr, "st0", "motor.set",
                   "{\"motor\":\"m\",\"velocity\":200}")
              .code == 0);
    CHECK(m.st.enabled);
    const RpcResult coast =
        rpc_call(tr, "st1", "motor.stop", "{\"motor\":\"m\"}");
    CHECK(coast.code == 0);
    CHECK(m.last_stop == StopMode::Coast);
    CHECK(coast.data ==
          "{\"id\":\"m\",\"enabled\":false,\"state\":\"disabled\","
          "\"mode\":\"idle\",\"faults\":0,\"position\":100,\"velocity\":0,"
          "\"target\":0,\"duty\":0}");
    CHECK(rpc_call(tr, "st2", "motor.set",
                   "{\"motor\":\"m\",\"velocity\":200}")
              .code == 0);
    const RpcResult brake = rpc_call(
        tr, "st3", "motor.stop", "{\"motor\":\"m\",\"mode\":\"brake\"}");
    CHECK(brake.code == 0);
    CHECK(m.last_stop == StopMode::Brake);
    CHECK(m.st.enabled);
    CHECK(brake.data.find("\"state\":\"idle\"") != std::string::npos);
    CHECK(rpc_call(tr, "st4", "motor.set",
                   "{\"motor\":\"m\",\"velocity\":200}")
              .code == 0);
    const RpcResult hold = rpc_call(
        tr, "st5", "motor.stop", "{\"motor\":\"m\",\"mode\":\"hold\"}");
    CHECK(hold.code == 0);
    CHECK(m.last_stop == StopMode::Hold);
    CHECK(m.st.enabled);
    CHECK(rpc_call(tr, "st6", "motor.stop",
                   "{\"motor\":\"m\",\"mode\":\"fast\"}")
              .code == 400);
    CHECK(rpc_call(tr, "st7", "motor.stop",
                   "{\"motor\":\"m\",\"mode\":1}")
              .code == 400);
    m.stop_status = Status::Unsupported;
    CHECK(rpc_call(tr, "st8", "motor.stop", "{\"motor\":\"m\"}")
              .code == 501);
    m.stop_status = Status::Ok;

    // Home clears position and keeps the service running.
    const RpcResult home =
        rpc_call(tr, "h1", "motor.home", "{\"motor\":\"m\"}");
    CHECK(home.code == 0);
    CHECK_EQ_INT(m.home_calls, 1);
    CHECK(home.data ==
          "{\"id\":\"m\",\"enabled\":true,\"state\":\"idle\","
          "\"mode\":\"idle\",\"faults\":0,\"position\":0,\"velocity\":0,"
          "\"target\":0,\"duty\":0}");
    m.home_status = Status::Busy;
    CHECK(rpc_call(tr, "h2", "motor.home", "{\"motor\":\"m\"}")
              .code == 409);
    m.home_status = Status::Ok;
}

void test_motor_service_watchdog()
{
    test::g_fake_now = 0;
    FakeTransport tr;
    FakeStorage stg;
    iot::Session session(tr, device_cfg(), stg);
    Loop loop(loop_hooks());
    CHECK(session.start() == Status::Ok);
    MotorServiceOptions opts = service_opts();
    opts.command_timeout_ms = 50;
    MotorService svc(session, loop, opts);
    StubMotor m;
    CHECK(svc.add("m", m) == Status::Ok);
    CHECK(svc.start());
    CHECK(m.begin_calls == 1);

    const RpcResult run = rpc_call(
        tr, "t1", "motor.set", "{\"motor\":\"m\",\"velocity\":100}");
    CHECK(run.code == 0);
    CHECK_EQ_INT(m.stop_calls, 0);

    svc.poll(49);
    CHECK_EQ_INT(m.stop_calls, 0);
    CHECK(svc.stats().timeouts == 0);
    svc.poll(50);
    CHECK_EQ_INT(m.stop_calls, 1);
    CHECK(m.last_stop == StopMode::Coast);
    CHECK(svc.stats().timeouts == 1);
    CHECK(svc.stats().polls == 2);
    CHECK(!m.st.enabled);
    const RpcResult timed_out =
        rpc_call(tr, "t2", "motor.status", "{\"motor\":\"m\"}");
    CHECK(timed_out.code == 0);
    CHECK(timed_out.data ==
          "{\"id\":\"m\",\"enabled\":false,\"state\":\"fault\","
          "\"mode\":\"idle\",\"faults\":4,\"position\":0,\"velocity\":0,"
          "\"target\":0,\"duty\":0}");

    // Timed-out motor rejects commands until faults are cleared.
    CHECK(rpc_call(tr, "t3", "motor.set",
                   "{\"motor\":\"m\",\"velocity\":10}")
              .code == 409);
    CHECK(rpc_call(tr, "t4", "motor.home", "{\"motor\":\"m\"}").code == 409);
    m.clear_status = Status::IoError;
    CHECK(rpc_call(tr, "t5", "motor.clear_faults", "{\"motor\":\"m\"}")
              .code == 500);
    CHECK(m.st.faults == MotorFault::None);
    const RpcResult still_fault =
        rpc_call(tr, "t6", "motor.status", "{\"motor\":\"m\"}");
    CHECK(still_fault.data.find("\"state\":\"fault\",\"mode\":\"idle\","
                               "\"faults\":4")
              != std::string::npos);
    m.clear_status = Status::Ok;
    const RpcResult cleared =
        rpc_call(tr, "t7", "motor.clear_faults", "{\"motor\":\"m\"}");
    CHECK(cleared.code == 0);
    CHECK(cleared.data.find("\"state\":\"disabled\"") != std::string::npos);
    CHECK(cleared.data.find("\"faults\":0") != std::string::npos);

    // Watchdog arithmetic is safe across 32-bit timer wrap.
    test::g_fake_now = UINT32_MAX - 10;
    const RpcResult wrap_run = rpc_call(
        tr, "w1", "motor.set", "{\"motor\":\"m\",\"velocity\":100}");
    CHECK(wrap_run.code == 0);
    test::g_fake_now = static_cast<uint32_t>(UINT32_MAX - 10u + 49u);
    svc.poll(test::g_fake_now);
    CHECK(svc.stats().timeouts == 1);
    CHECK_EQ_INT(m.stop_calls, 1);
    test::g_fake_now = static_cast<uint32_t>(UINT32_MAX - 10u + 50u);
    svc.poll(test::g_fake_now);
    CHECK(svc.stats().timeouts == 2);
    CHECK_EQ_INT(m.stop_calls, 2);
    CHECK(rpc_call(tr, "w2", "motor.clear_faults", "{\"motor\":\"m\"}")
              .code == 0);

    // A command that leaves the Running state clears the lease, not a timeout.
    test::g_fake_now = 100;
    CHECK(rpc_call(tr, "n1", "motor.set",
                   "{\"motor\":\"m\",\"velocity\":100}")
              .code == 0);
    m.st.state = MotorState::Idle;
    m.st.mode = MotorMode::Idle;
    svc.poll(1000);
    CHECK(svc.stats().timeouts == 2);
    CHECK_EQ_INT(m.stop_calls, 2);

    // A motor fault also cancels the lease without adding a timeout fault.
    CHECK(rpc_call(tr, "n2", "motor.clear_faults", "{\"motor\":\"m\"}")
              .code == 0);
    test::g_fake_now = 1000;
    CHECK(rpc_call(tr, "n3", "motor.set",
                   "{\"motor\":\"m\",\"velocity\":100}")
              .code == 0);
    m.st.faults = MotorFault::Encoder;
    m.st.state = MotorState::Fault;
    svc.poll(5000);
    CHECK(svc.stats().timeouts == 2);
    CHECK_EQ_INT(m.stop_calls, 2);
    const RpcResult driver_fault =
        rpc_call(tr, "n4", "motor.status", "{\"motor\":\"m\"}");
    CHECK(driver_fault.data.find("\"faults\":1") != std::string::npos);

    // Explicit stop releases the lease as well.
    CHECK(rpc_call(tr, "n5", "motor.clear_faults", "{\"motor\":\"m\"}")
              .code == 0);
    test::g_fake_now = 5000;
    CHECK(rpc_call(tr, "n6", "motor.set",
                   "{\"motor\":\"m\",\"velocity\":100}")
              .code == 0);
    CHECK(rpc_call(tr, "n7", "motor.stop", "{\"motor\":\"m\"}")
              .code == 0);
    const uint32_t stops_before = static_cast<uint32_t>(m.stop_calls);
    svc.poll(9000);
    CHECK(svc.stats().timeouts == 2);
    CHECK_EQ_INT(m.stop_calls, static_cast<int>(stops_before));

    // A timeout of zero disables the watchdog entirely.
    FakeTransport tr2;
    FakeStorage stg2;
    iot::Session session2(tr2, device_cfg(), stg2);
    Loop loop2(loop_hooks());
    CHECK(session2.start() == Status::Ok);
    MotorService svc2(session2, loop2, service_opts());
    StubMotor m2;
    CHECK(svc2.add("m2", m2) == Status::Ok);
    CHECK(svc2.start());
    CHECK(rpc_call(tr2, "z1", "motor.set",
                   "{\"motor\":\"m2\",\"velocity\":100}")
              .code == 0);
    svc2.poll(1000000);
    CHECK(svc2.stats().timeouts == 0);
    CHECK_EQ_INT(m2.stop_calls, 0);
    CHECK(m2.st.state == MotorState::Running);
    const RpcResult still_running =
        rpc_call(tr2, "z2", "motor.status", "{\"motor\":\"m2\"}");
    CHECK(still_running.data.find("\"state\":\"running\"") !=
          std::string::npos);
    svc2.stop();
}

void test_motor_service_telemetry()
{
    test::g_fake_now = 0;
    FakeTransport tr;
    FakeStorage stg;
    iot::Session session(tr, device_cfg(), stg);
    Loop loop(loop_hooks());
    MotorServiceOptions opts = service_opts();
    opts.poll_interval_ms = 10;
    opts.telemetry_interval_ms = 100;
    MotorService svc(session, loop, opts);
    StubMotor left;
    StubMotor right;
    CHECK(svc.add("left", left) == Status::Ok);
    CHECK(svc.add("right", right) == Status::Ok);
    CHECK(svc.start());
    left.st.enabled = true;
    left.st.state = MotorState::Idle;
    left.st.mode = MotorMode::Idle;
    left.st.faults = MotorFault::None;
    left.st.position = 0;
    left.st.velocity = 0;
    left.st.target = 0;
    left.st.duty_bp = 0;
    right.st.enabled = false;
    right.st.state = MotorState::Disabled;
    right.st.mode = MotorMode::Idle;
    right.st.faults = MotorFault::Encoder;
    right.st.position = -5;
    right.st.velocity = -6;
    right.st.target = -7;
    right.st.duty_bp = 10000;
    CHECK(!session.online());

    // Periodic attempts while offline do not emit telemetry.
    test::g_fake_now = 10;
    (void)loop.step(10);
    CHECK_EQ_INT(tr.count(iot::Channel::Telemetry), 0);
    CHECK(svc.stats().telemetry_sent == 0);
    CHECK(svc.stats().polls >= 1);

    // Manual report is Closed while offline.
    CHECK(svc.report_status() == Status::Closed);
    CHECK_EQ_INT(tr.count(iot::Channel::Telemetry), 0);

    CHECK(session.start() == Status::Ok);
    CHECK(session.online());
    tr.sent.clear();

    const std::string expected =
        "{\"motors\":["
        "{\"id\":\"left\",\"enabled\":true,\"state\":\"idle\","
        "\"mode\":\"idle\",\"faults\":0,\"position\":0,\"velocity\":0,"
        "\"target\":0,\"duty\":0},"
        "{\"id\":\"right\",\"enabled\":false,\"state\":\"fault\","
        "\"mode\":\"idle\",\"faults\":1,\"position\":-5,\"velocity\":-6,"
        "\"target\":-7,\"duty\":10000}"
        "]}";
    CHECK(svc.report_status() == Status::Ok);
    CHECK_EQ_INT(tr.count(iot::Channel::Telemetry), 1);
    const FakeTransport::Sent* sent = tr.last(iot::Channel::Telemetry);
    CHECK(sent != nullptr);
    CHECK(sent->json == expected);
    CHECK(sent->qos == iot::QoS::AtMostOnce);
    CHECK(!sent->retain);
    CHECK(svc.stats().telemetry_sent == 1);
    CHECK(svc.report_status() == Status::Ok);
    CHECK_EQ_INT(tr.count(iot::Channel::Telemetry), 2);
    CHECK(svc.stats().telemetry_sent == 2);

    // Timer cadence: last attempt at t=10 scheduled next for t=110.
    tr.sent.clear();
    for (uint32_t t = 20; t <= 100; t += 10) {
        test::g_fake_now = t;
        (void)loop.step(t);
    }
    CHECK_EQ_INT(tr.count(iot::Channel::Telemetry), 0);
    test::g_fake_now = 110;
    (void)loop.step(110);
    CHECK_EQ_INT(tr.count(iot::Channel::Telemetry), 1);
    CHECK(tr.last(iot::Channel::Telemetry)->json == expected);
    CHECK(svc.stats().telemetry_sent == 3);
    for (uint32_t t = 120; t <= 200; t += 10) {
        test::g_fake_now = t;
        (void)loop.step(t);
    }
    CHECK_EQ_INT(tr.count(iot::Channel::Telemetry), 1);
    test::g_fake_now = 210;
    (void)loop.step(210);
    CHECK_EQ_INT(tr.count(iot::Channel::Telemetry), 2);
    CHECK(svc.stats().telemetry_sent == 4);

    // Transport failures propagate and are not counted.
    tr.send_status = Status::IoError;
    CHECK(svc.report_status() == Status::IoError);
    CHECK(svc.stats().telemetry_sent == 4);
    tr.send_status = Status::Ok;

    // Offline transitions stop telemetry emission.
    tr.emit_disconnected();
    CHECK(!session.online());
    const size_t before_offline = tr.sent.size();
    CHECK(svc.report_status() == Status::Closed);
    CHECK(tr.sent.size() == before_offline);
    CHECK(svc.stats().telemetry_sent == 4);
    tr.emit_connected();
    CHECK(session.online());
    CHECK(svc.report_status() == Status::Ok);
    CHECK(svc.stats().telemetry_sent == 5);

    // Stopping the service cancels periodic polling and telemetry.
    svc.stop();
    tr.sent.clear();
    const uint32_t polls_before = svc.stats().polls;
    for (uint32_t t = 220; t <= 500; t += 10) {
        test::g_fake_now = t;
        (void)loop.step(t);
    }
    CHECK_EQ_INT(tr.count(iot::Channel::Telemetry), 0);
    CHECK(svc.stats().polls == polls_before);
}

void test_motor_service_end_to_end()
{
    test::g_fake_now = 0;
    FakeTransport tr;
    FakeStorage stg;
    iot::Session session(tr, device_cfg(), stg);
    Loop loop(loop_hooks());
    CHECK(session.start() == Status::Ok);

    FakePwm pwm;
    FakeGpio dir;
    FakeGpio en;
    StepperMotorConfig cfg{};
    cfg.max_velocity_sps = 100;
    cfg.max_accel_sps2 = 0;
    StepperMotor step(pwm, dir, &en, cfg);

    MotorService svc(session, loop, service_opts());
    CHECK(svc.add("stepper", step) == Status::Ok);
    CHECK(svc.start());
    CHECK(pwm.begun());
    CHECK(!en.read());

    const RpcResult initial =
        rpc_call(tr, "e1", "motor.status", "{\"motor\":\"stepper\"}");
    CHECK(initial.code == 0);
    CHECK(initial.data ==
          "{\"id\":\"stepper\",\"enabled\":false,\"state\":\"disabled\","
          "\"mode\":\"idle\",\"faults\":0,\"position\":0,\"velocity\":0,"
          "\"target\":0,\"duty\":0}");

    const RpcResult set = rpc_call(
        tr, "e2", "motor.set", "{\"motor\":\"stepper\",\"position\":5}");
    CHECK(set.code == 0);
    CHECK(en.read());
    CHECK(set.data ==
          "{\"id\":\"stepper\",\"enabled\":true,\"state\":\"running\","
          "\"mode\":\"position\",\"faults\":0,\"position\":0,"
          "\"velocity\":0,\"target\":5,\"duty\":0}");
    CHECK(!pwm.output_enabled());

    svc.poll(10); // baseline for the stepper
    CHECK(!pwm.output_enabled());
    svc.poll(110); // start stepping at full velocity
    CHECK(pwm.output_enabled());
    CHECK(pwm.frequency_hz() == 100);
    CHECK(dir.read());
    CHECK_EQ_INT(step.status().position, 0);
    CHECK_EQ_INT(step.status().velocity, 100);

    svc.poll(210); // 10 steps requested, clamped to the 5-step target
    CHECK_EQ_INT(step.status().position, 5);
    CHECK(step.status().mode == MotorMode::Idle);
    CHECK(!pwm.output_enabled());
    CHECK(en.read());
    const RpcResult done =
        rpc_call(tr, "e3", "motor.status", "{\"motor\":\"stepper\"}");
    CHECK(done.code == 0);
    CHECK(done.data ==
          "{\"id\":\"stepper\",\"enabled\":true,\"state\":\"idle\","
          "\"mode\":\"idle\",\"faults\":0,\"position\":5,\"velocity\":0,"
          "\"target\":0,\"duty\":0}");

    const RpcResult home =
        rpc_call(tr, "e4", "motor.home", "{\"motor\":\"stepper\"}");
    CHECK(home.code == 0);
    CHECK_EQ_INT(step.status().position, 0);
    CHECK(step.status().enabled);
    CHECK(home.data.find("\"position\":0") != std::string::npos);

    const RpcResult coast =
        rpc_call(tr, "e5", "motor.stop", "{\"motor\":\"stepper\"}");
    CHECK(coast.code == 0);
    CHECK(!en.read());
    CHECK(!step.status().enabled);
    CHECK(coast.data.find("\"enabled\":false") != std::string::npos);

    svc.stop();
    CHECK(!step.status().enabled);
}

} // namespace

void motor()
{
    test_pwm_encoder_fakes();
    test_pid_and_ramp();
    test_servo_motor();
    test_stepper_config_and_lifecycle();
    test_stepper_velocity_and_direction();
    test_stepper_accel_and_zero_crossing();
    test_stepper_position();
    test_stepper_reverse_position_and_hold();
    test_stepper_faults_and_saturation();
    test_dc_config_and_open_loop();
    test_dc_closed_loop_velocity();
    test_dc_closed_loop_position_and_hold();
    test_dc_home_wrap_and_faults();
    test_motor_service_registry();
    test_motor_service_lifecycle();
    test_motor_service_rpc();
    test_motor_service_watchdog();
    test_motor_service_telemetry();
    test_motor_service_end_to_end();
}

} // namespace tests
