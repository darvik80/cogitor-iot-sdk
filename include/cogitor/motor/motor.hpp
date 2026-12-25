#pragma once

#include <cstdint>

#include "cogitor/core/result.hpp"

namespace cogitor::motor {

enum class MotorState : uint8_t { Disabled = 0, Idle, Running, Fault };
enum class MotorMode : uint8_t { Idle = 0, Velocity, Position };
enum class StopMode : uint8_t { Coast = 0, Brake, Hold };

enum class MotorCapability : uint16_t {
    None = 0,
    Velocity = 1u << 0,
    Position = 1u << 1,
    Homing = 1u << 2,
    Brake = 1u << 3,
    Feedback = 1u << 4,
};

enum class MotorFault : uint16_t {
    None = 0,
    Encoder = 1u << 0,
    Driver = 1u << 1,
    CommandTimeout = 1u << 2,
    OverCurrent = 1u << 3,
    OverTemp = 1u << 4,
    Limit = 1u << 5,
};

constexpr MotorCapability operator|(MotorCapability a, MotorCapability b) noexcept
{
    return static_cast<MotorCapability>(static_cast<uint16_t>(a) |
                                        static_cast<uint16_t>(b));
}

constexpr MotorCapability operator&(MotorCapability a, MotorCapability b) noexcept
{
    return static_cast<MotorCapability>(static_cast<uint16_t>(a) &
                                        static_cast<uint16_t>(b));
}

constexpr MotorCapability& operator|=(MotorCapability& a, MotorCapability b) noexcept
{
    a = a | b;
    return a;
}

constexpr bool has_capability(MotorCapability set, MotorCapability bit) noexcept
{
    return (static_cast<uint16_t>(set) & static_cast<uint16_t>(bit)) != 0u;
}

constexpr MotorFault operator|(MotorFault a, MotorFault b) noexcept
{
    return static_cast<MotorFault>(static_cast<uint16_t>(a) |
                                   static_cast<uint16_t>(b));
}

constexpr MotorFault operator&(MotorFault a, MotorFault b) noexcept
{
    return static_cast<MotorFault>(static_cast<uint16_t>(a) &
                                   static_cast<uint16_t>(b));
}

constexpr MotorFault& operator|=(MotorFault& a, MotorFault b) noexcept
{
    a = a | b;
    return a;
}

constexpr uint16_t fault_bits(MotorFault faults) noexcept
{
    return static_cast<uint16_t>(faults);
}

constexpr const char* motor_state_name(MotorState state) noexcept
{
    switch (state) {
    case MotorState::Disabled: return "disabled";
    case MotorState::Idle:     return "idle";
    case MotorState::Running:  return "running";
    case MotorState::Fault:    return "fault";
    }
    return "unknown";
}

constexpr const char* motor_mode_name(MotorMode mode) noexcept
{
    switch (mode) {
    case MotorMode::Idle:     return "idle";
    case MotorMode::Velocity: return "velocity";
    case MotorMode::Position: return "position";
    }
    return "unknown";
}

constexpr const char* stop_mode_name(StopMode mode) noexcept
{
    switch (mode) {
    case StopMode::Coast: return "coast";
    case StopMode::Brake: return "brake";
    case StopMode::Hold:  return "hold";
    }
    return "unknown";
}

/// Position/velocity/target units are driver-defined counts or pulses.
struct MotorStatus {
    MotorState state = MotorState::Disabled;
    MotorMode mode = MotorMode::Idle;
    MotorFault faults = MotorFault::None;
    int32_t position = 0;
    int32_t velocity = 0;
    int32_t target = 0;
    uint16_t duty_bp = 0;
    bool enabled = false;
};

class Motor {
public:
    virtual ~Motor() = default;

    virtual Status begin() = 0;
    virtual MotorCapability capabilities() const noexcept = 0;
    virtual Status enable() = 0;
    virtual void disable() = 0;
    virtual Status set_velocity(int32_t velocity) = 0;
    virtual Status set_position(int32_t position) = 0;
    virtual Status stop(StopMode mode = StopMode::Coast) = 0;
    virtual Status home() { return Status::Unsupported; }
    virtual Status clear_faults() = 0;
    virtual void poll(uint32_t now_ms) = 0;
    virtual MotorStatus status() const noexcept = 0;
};

} // namespace cogitor::motor
