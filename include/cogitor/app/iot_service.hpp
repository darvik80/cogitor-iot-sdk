#pragma once

#include <cstdint>
#include <string_view>

#include "cogitor/app/service.hpp"
#include "cogitor/core/loop.hpp"
#include "cogitor/core/result.hpp"
#include "cogitor/iot/session.hpp"

namespace cogitor::app {

struct IotServiceOptions {
    using ClockFn = uint32_t (*)() noexcept;
    using EpochFn = int64_t (*)() noexcept;
    using NetUpFn = bool (*)() noexcept;

    uint32_t poll_interval_ms = 10;
    uint32_t retry_min_ms = 1000;
    uint32_t retry_max_ms = 60000;

    bool ntp_enabled = true;
    uint32_t ntp_resync_ms = 10u * 60u * 1000u;

    bool logs_enabled = true;
    uint32_t metrics_interval_ms = 60u * 1000u;

    ClockFn clock = nullptr;         ///< Monotonic ms; nullptr: hal::now_ms
    EpochFn epoch_clock = nullptr;   ///< Unix epoch ms; nullptr disables NTP and timestamps
    NetUpFn net_up = nullptr;        ///< nullptr: hal::net_up

    /// Firmware version reported to the platform on every connect (OTA `main`
    /// module). Empty keeps the device silent: the platform cannot target it by
    /// version and auto-OTA never fires.
    std::string_view fw_version = {};
};

struct IotServiceStats {
    uint32_t connects = 0;
    uint32_t disconnects = 0;
    uint32_t reconnects = 0;
    uint32_t connect_failures = 0;
    uint32_t ntp_syncs = 0;
    uint32_t metrics_sent = 0;
    uint32_t logs_sent = 0;
};

/// Glue between Loop, netlink events and the IoT session: connect/reconnect
/// backoff, NTP, log/metrics reporting. Business services use Session directly.
class IotService final : public Service {
public:
    explicit IotService(iot::Session& session, Loop& loop,
                        const IotServiceOptions& opts = {}) noexcept;

    const char* name() const noexcept override { return "iot"; }
    bool init() noexcept override;
    bool start() noexcept override;
    void stop() noexcept override;
    bool healthy() const noexcept override;

    bool online() const noexcept { return started_ && session_.online(); }
    bool net_available() const noexcept { return net_available_; }

    const IotServiceOptions& options() const noexcept { return opts_; }
    const IotServiceStats& stats() const noexcept { return stats_; }

    /// Status of the most recent failed connect attempt; Ok once a session is up.
    Status last_connect_status() const noexcept { return last_connect_status_; }

    bool ntp_synced() const noexcept { return ntp_synced_; }
    int64_t ntp_offset_ms() const noexcept { return ntp_offset_ms_; }

    /// Corrected wall clock in Unix epoch ms; 0 when no epoch_clock is configured.
    int64_t now_epoch_ms() const noexcept;

    Status report_log(std::string_view level, std::string_view module,
                      std::string_view message) noexcept;
    Status report_metrics() noexcept;

private:
    void on_net_up(const SystemEventData& data) noexcept;
    void on_net_down(const SystemEventData& data) noexcept;
    void on_tick() noexcept;
    void on_online() noexcept;
    void on_offline() noexcept;
    void on_ntp_response(const iot::NtpResult& result) noexcept;

    void attempt_connect(uint32_t now) noexcept;
    void handle_net_up(uint32_t now) noexcept;
    void handle_net_down() noexcept;
    void send_ntp_request(uint32_t now) noexcept;
    Status send_metrics(uint32_t now) noexcept;

    uint32_t now_ms() const noexcept;
    bool check_net_up() const noexcept;

    iot::Session& session_;
    Loop& loop_;
    IotServiceOptions opts_;

    function_ref<void()> prev_online_{};
    function_ref<void()> prev_offline_{};
    function_ref<void(const iot::NtpResult&)> prev_ntp_response_{};

    TimerId timer_id_ = 0;
    SubId net_up_sub_ = 0;
    SubId net_down_sub_ = 0;

    IotServiceStats stats_{};
    Status last_connect_status_ = Status::Ok;
    bool started_ = false;
    bool net_available_ = false;
    bool transport_active_ = false;
    bool ntp_pending_ = false;
    bool ntp_synced_ = false;
    bool ntp_periodic_ = false;
    int64_t ntp_offset_ms_ = 0;
    int64_t ntp_sent_epoch_ms_ = 0;
    uint32_t retry_delay_ms_ = 0;
    uint32_t next_retry_ms_ = 0;
    uint32_t next_ntp_ms_ = 0;
    uint32_t next_metrics_ms_ = 0;
};

} // namespace cogitor::app
