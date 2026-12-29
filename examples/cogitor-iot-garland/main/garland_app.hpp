#pragma once

#include <cstdint>
#include <string_view>

#include "cogitor/app/iot_service.hpp"
#include "cogitor/app/metrics_service.hpp"
#include "cogitor/app/ota_service.hpp"
#include "cogitor/app/service_manager.hpp"
#include "cogitor/core/json.hpp"
#include "cogitor/core/loop.hpp"
#include "cogitor/extensions/extension_service.hpp"
#include "cogitor/garland/garland_service.hpp"
#include "cogitor/garland/led_strip_service.hpp"
#include "cogitor/hal/esp32.hpp"
#include "cogitor/hal/port.hpp"
#include "cogitor/iot/mqtt_transport.hpp"
#include "cogitor/iot/session.hpp"
#include "cogitor/ota/esp_ota_target.hpp"
#include "cogitor/ota/http_downloader.hpp"
#include "cogitor/proto/mqtt/client.hpp"

namespace cogitor_example {

/// Composition root of the garland example. Every object is a direct member
/// declared in dependency order, so the constructor is a plain member-initializer
/// list and no service pointer or shared state lives at file scope. run() walks
/// the bring-up sequence and hands control to the loop; the extension callbacks
/// receive `this` as their ctx and reach the service they speak for as a member.
class GarlandApp final {
public:
    GarlandApp() noexcept;

    /// Runs the firmware; returns only when setup failed.
    void run() noexcept;

private:
    bool init_storage() noexcept;
    bool start_wifi() noexcept;
    bool configure_tls() noexcept;
    bool start_extensions() noexcept;
    bool register_services() noexcept;
    void seed_garland_config() noexcept;

    static cogitor::app::OtaServiceOptions ota_options(void* ctx) noexcept;

    static const char* iot_manifest(void* ctx) noexcept;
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

    // Declaration order is construction order: a member may only reference
    // members declared above it.
    cogitor::hal::esp32::WifiSta wifi_;
    cogitor::hal::esp32::NvsStorage storage_{};
    cogitor::Loop loop_{cogitor::hal::loop_hooks()};
    cogitor::hal::esp32::HeapMetrics heap_metrics_{};
    cogitor::hal::esp32::TlsStream broker_tls_{};
    cogitor::mqtt::Client mqtt_client_;
    cogitor::iot::MqttTransport transport_;
    cogitor::iot::Session session_;
    cogitor::app::IotService iot_;
    cogitor::hal::esp32::TlsStream ota_tls_{};
    cogitor::ota::HttpDownloader ota_downloader_;
    cogitor::ota::esp32::EspOtaTarget ota_target_{};
    cogitor::app::OtaService ota_;
    cogitor::hal::esp32::LedStrip led_hw_{};
    cogitor::garland::LedStripService leds_;
    cogitor::garland::GarlandService garland_;
    cogitor::app::MetricsService metrics_;
    cogitor::extensions::ExtensionService extensions_;
    cogitor::app::ServiceManager services_{};
    int64_t logged_ntp_offset_ms_ = 0;
    char garland_cfg_buf_[cogitor::garland::GarlandService::kConfigMax]{};
};

} // namespace cogitor_example
