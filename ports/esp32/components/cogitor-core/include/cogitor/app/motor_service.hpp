#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "cogitor/app/service.hpp"
#include "cogitor/core/config.hpp"
#include "cogitor/core/loop.hpp"
#include "cogitor/motor/motor.hpp"
#include "cogitor/iot/session.hpp"

namespace cogitor::app {

struct MotorServiceOptions {
    using ClockFn = uint32_t (*)() noexcept;

    uint32_t poll_interval_ms = 10;
    uint32_t telemetry_interval_ms = 1000;  ///< 0 disables periodic telemetry
    uint32_t command_timeout_ms = 0;        ///< 0 disables the command watchdog
    ClockFn clock = nullptr;                ///< Monotonic ms; nullptr: hal::now_ms
};

struct MotorServiceStats {
    uint32_t polls = 0;
    uint32_t commands = 0;
    uint32_t timeouts = 0;
    uint32_t telemetry_sent = 0;
};

/// Exposes registered motors over Cogitor RPC and telemetry on the single Loop
/// thread. Each motor is polled from the service timer; set commands are
/// lease-based and stop the motor when command_timeout_ms elapses.
class MotorService final : public Service {
public:
    static constexpr size_t kMaxMotors = COGITOR_MOTOR_MAX_MOTORS;

    MotorService(iot::Session& session, Loop& loop,
                 const MotorServiceOptions& opts = {}) noexcept;

    const char* name() const noexcept override { return "motor"; }
    bool init() noexcept override;
    bool start() noexcept override;
    void stop() noexcept override;
    bool healthy() const noexcept override;

    /// Registers a motor under a stable id. Ids are unique and shorter than
    /// COGITOR_MOTOR_ID_MAX bytes including the terminator.
    Status add(std::string_view id, motor::Motor& motor) noexcept;
    motor::Motor* find(std::string_view id) noexcept;

    bool started() const noexcept { return started_; }
    size_t count() const noexcept { return count_; }
    const MotorServiceOptions& options() const noexcept { return opts_; }
    const MotorServiceStats& stats() const noexcept { return stats_; }

    /// Polls every motor and enforces command timeouts. Called from the timer.
    void poll(uint32_t now_ms) noexcept;
    /// Publishes a snapshot of all motors on the telemetry channel.
    Status report_status() noexcept;

private:
    struct Entry {
        char id[COGITOR_MOTOR_ID_MAX] = {};
        size_t id_len = 0;
        motor::Motor* motor = nullptr;
        motor::MotorFault service_faults = motor::MotorFault::None;
        bool active_command = false;
        uint32_t last_command_ms = 0;
    };

    enum class IdLookup : uint8_t { Ok, BadParam, NotFound };

    IdLookup lookup_param(std::string_view params, Entry*& out) noexcept;
    Entry* lookup(std::string_view id) noexcept;
    motor::MotorStatus snapshot(const Entry& e) const noexcept;
    bool write_snapshot(JsonWriter& w, const Entry& e) const noexcept;

    bool register_rpcs() noexcept;
    void on_tick() noexcept;
    uint32_t now_ms() const noexcept;

    int rpc_set(std::string_view params, JsonWriter& resp) noexcept;
    int rpc_stop(std::string_view params, JsonWriter& resp) noexcept;
    int rpc_status(std::string_view params, JsonWriter& resp) noexcept;
    int rpc_home(std::string_view params, JsonWriter& resp) noexcept;
    int rpc_clear_faults(std::string_view params, JsonWriter& resp) noexcept;

    iot::Session& session_;
    Loop& loop_;
    MotorServiceOptions opts_;

    Entry entries_[kMaxMotors > 0 ? kMaxMotors : 1]{};
    size_t count_ = 0;

    TimerId timer_id_ = 0;
    bool initialized_ = false;
    bool started_ = false;
    bool rpc_set_done_ = false;
    bool rpc_stop_done_ = false;
    bool rpc_status_done_ = false;
    bool rpc_home_done_ = false;
    bool rpc_clear_done_ = false;

    MotorServiceStats stats_{};
    uint32_t next_telemetry_ms_ = 0;
};

} // namespace cogitor::app
