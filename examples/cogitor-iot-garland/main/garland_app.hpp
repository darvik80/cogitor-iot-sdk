#pragma once

#include <cstdint>
#include <string_view>

#include "cogitor/app/service_manager.hpp"
#include "cogitor/core/json.hpp"
#include "cogitor/core/loop.hpp"
#include "cogitor/core/result.hpp"
#include "cogitor/garland/garland_service.hpp"
#include "cogitor/hal/esp32.hpp"
#include "cogitor/hal/port.hpp"
#include "cogitor/iot/session.hpp"

namespace cogitor_example {

/// Composition root of the garland example: brings up Wi-Fi, transport, session
/// and services, then hands control to the loop. Extension callbacks receive
/// `this` as their ctx and resolve services through ServiceManager::get<T>(),
/// so no service pointer or shared state lives at file scope.
class GarlandApp final {
public:
    GarlandApp() noexcept;

    /// Runs the firmware; returns only when setup failed.
    void run() noexcept;

private:
    bool init_nvs() noexcept;
    bool start_wifi() noexcept;
    void seed_garland_config(cogitor::garland::GarlandService& garland) noexcept;

    static const char* iot_manifest(void* ctx) noexcept;
    static bool iot_start(void* ctx) noexcept;
    static bool iot_running(void* ctx) noexcept;
    static const char* led_manifest(void* ctx) noexcept;
    static bool led_start(void* ctx) noexcept;
    static bool led_stop(void* ctx) noexcept;
    static bool led_running(void* ctx) noexcept;
    static const char* garland_manifest(void* ctx) noexcept;
    static bool garland_write_config(void* ctx, cogitor::JsonWriter& out) noexcept;
    static cogitor::Status garland_set_config(void* ctx, std::string_view json) noexcept;
    static bool garland_start(void* ctx) noexcept;
    static bool garland_stop(void* ctx) noexcept;
    static bool garland_running(void* ctx) noexcept;

    static void ota_installed(void* ctx) noexcept;
    void on_ota_installed() noexcept;
    void on_ntp_response(const cogitor::iot::NtpResult& result) noexcept;
    static int64_t boot_epoch_ms() noexcept;
    uint64_t synced_epoch_ms() noexcept;

    /// Internal RAM on purpose: the esp_event task touches Wi-Fi during flash
    /// writes, when the PSRAM cache is off.
    cogitor::hal::esp32::WifiSta wifi_;
    cogitor::hal::esp32::NvsStorage storage_{};
    cogitor::Loop loop_{cogitor::hal::loop_hooks()};
    cogitor::hal::esp32::HeapMetrics heap_metrics_{};
    cogitor::app::ServiceManager services_{};
    cogitor::iot::Session* session_ = nullptr;
    int64_t logged_ntp_offset_ms_ = 0;
    char garland_cfg_buf_[cogitor::garland::GarlandService::kConfigMax]{};
};

} // namespace cogitor_example
