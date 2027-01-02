#pragma once

#include <cstdint>
#include <string_view>

#include "cogitor/app/service.hpp"
#include "cogitor/core/loop.hpp"
#include "cogitor/core/result.hpp"
#include "cogitor/extensions/extension_service.hpp"
#include "cogitor/iot/session.hpp"

namespace cogitor::app {

/// Verbosity ranks, ordered: a log is kept when its rank is at or above the floor. The
/// platform spells its critical level "crit"; firmware logs it as "ERROR".
enum LogLevel : int { kLogTrace = 0, kLogDebug = 1, kLogInfo = 2, kLogWarn = 3, kLogCrit = 4 };

struct IotServiceOptions {
    using ClockFn = uint32_t (*)() noexcept;
    using EpochFn = int64_t (*)() noexcept;
    using NetUpFn = bool (*)() noexcept;
    using RebootFn = void (*)(uint32_t delay_ms) noexcept;

    uint32_t poll_interval_ms = 10;
    uint32_t retry_min_ms = 1000;
    uint32_t retry_max_ms = 60000;

    bool ntp_enabled = true;
    uint32_t ntp_resync_ms = 10u * 60u * 1000u;

    bool logs_enabled = true;
    /// Floor for a log, until the extension card moves it.
    int log_level = kLogInfo;
    uint32_t metrics_interval_ms = 60u * 1000u;

    /// Takes the platform's `reboot` RPC method: the answer is sent first and the reset happens
    /// `delayMs` later, which is how long the transport needs to flush it. Null leaves the method
    /// to the application; `hal::reboot` is the usual value.
    RebootFn reboot = nullptr;
    /// Delay used when the call omits `delayMs`, as the platform's method catalog defaults it.
    uint32_t reboot_delay_ms = 500;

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

    /// Effective log switch: opts.logs_enabled until the `iot` extension writes `logs`.
    bool logs_enabled() const noexcept { return logs_enabled_; }
    /// Effective verbosity floor: opts.log_level until the `iot` extension writes `level`.
    int log_level() const noexcept { return log_level_; }
    /// A `reboot` call has been answered and its reset is still owed.
    bool reboot_pending() const noexcept { return reboot_pending_; }

    /// The cloud session as the platform drives it: the builtin `iot` extension, which is the card
    /// the console treats as core (Stop and Restart are blocked there, because dropping the session
    /// would also drop the way back). Its properties are the controls: `logs` opens and closes the
    /// upload, `level` moves the floor, `sync` is momentary and issues one NTP request. Hand it to
    /// extensions::ExtensionService::add(); start() re-seeds the gate from opts_, so a reboot
    /// returns the device to its compiled defaults.
    extensions::ExtensionDef iot_extension() noexcept;

    /// Publishes a log entry when the session is up and the level passes the current floor;
    /// a log the platform switched off answers Ok without publishing. Closed while offline.
    /// Increments stats().logs_sent on success.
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
    int on_reboot(std::string_view params, JsonWriter& resp) noexcept;

    static const char* iot_manifest(void* ctx) noexcept;
    static bool iot_write_config(void* ctx, JsonWriter& out) noexcept;
    static Status iot_set_config(void* ctx, std::string_view config_json) noexcept;
    static bool iot_start(void* ctx) noexcept;
    static bool iot_running(void* ctx) noexcept;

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
    /// Runtime log gate, seeded from opts_ and moved by the platform's desired attributes.
    bool logs_enabled_ = true;
    int log_level_ = kLogInfo;
    /// `reboot` is claimed once per object: Session keeps its RPC table across a restart.
    bool reboot_claimed_ = false;
    bool reboot_pending_ = false;
    uint32_t reboot_due_ms_ = 0;
    int64_t ntp_offset_ms_ = 0;
    int64_t ntp_sent_epoch_ms_ = 0;
    uint32_t retry_delay_ms_ = 0;
    uint32_t next_retry_ms_ = 0;
    uint32_t next_ntp_ms_ = 0;
    uint32_t next_metrics_ms_ = 0;
};

} // namespace cogitor::app
