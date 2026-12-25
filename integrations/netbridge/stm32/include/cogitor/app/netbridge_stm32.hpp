#pragma once

#include <cstdint>

#include "cogitor/app/service.hpp"

namespace cogitor::app {

struct NetbridgeStm32Options {
    uint32_t task_priority = 2;
    uint32_t task_stack_bytes = 4096;
    uint32_t poll_interval_ms = 2;
    bool set_default_netif = true;
    bool start_dhcp = true;
    uint32_t wifi_retry_ms = 5000;
};

struct NetbridgeWifiStatus {
    bool associated = false;
    int8_t rssi = 0;
    uint8_t channel = 0;
    uint8_t bssid[6] = {};
    uint8_t sta_mac[6] = {};
    char ssid[33] = {};
};

/// Runs the netbridge STM32 link on its own FreeRTOS task and registers a
/// socket-capable lwIP netif. Requirements: lwIP initialized with tcpip_init()
/// (NO_SYS=0, sockets enabled), FreeRTOS running, and start() called from a
/// task after the scheduler is up. Only one instance per firmware is allowed.
class NetbridgeStm32 final : public Service {
public:
    explicit NetbridgeStm32(const NetbridgeStm32Options& opts = {}) noexcept;
    ~NetbridgeStm32() noexcept override;

    const char* name() const noexcept override { return "netbridge"; }
    bool init() noexcept override;
    bool start() noexcept override;
    void stop() noexcept override;
    bool healthy() const noexcept override;

    /// Link handshake with the bridge completed.
    bool ready() const noexcept;
    /// Bridge radio reports an association.
    bool associated() const noexcept;
    /// Negotiated link rate in bit/s.
    uint32_t baud() const noexcept;
    /// Snapshot of the last Wi-Fi association report (task-safe).
    bool wifi_status(NetbridgeWifiStatus& out) const noexcept;

    /// Credentials handed to the bridge once the link is ready.
    bool set_wifi_credentials(const char* ssid, const char* pass,
                              bool save = false) noexcept;
    void clear_wifi_credentials() noexcept;

private:
    struct Impl;
    static Impl* shared() noexcept;
    Impl* impl_ = nullptr;
};

} // namespace cogitor::app
