#include "garland_app.hpp"

#include <cstdint>
#include <span>
#include <string_view>

#include "cogitor/core/function_ref.hpp"
#include "cogitor/core/result.hpp"
#include "cogitor/hal/netlink.hpp"
#include "cogitor/hal/system.hpp"
#include "cogitor/hal/tls.hpp"
#include "cogitor/iot/config.hpp"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "nvs_flash.h"

extern "C" {
// EMBED_TXTFILES "certs/cogitor_ca.pem" -> PEM in flash with trailing NUL.
extern const uint8_t cogitor_ca_pem_start[] asm("_binary_cogitor_ca_pem_start");
extern const uint8_t cogitor_ca_pem_end[] asm("_binary_cogitor_ca_pem_end");
}

namespace {

constexpr const char* kTag = "garland";

/// The embedded PEM keeps the assembler's trailing NUL; strip it so the length
/// matches the certificate text.
std::string_view ca_pem() noexcept
{
    const size_t len = static_cast<size_t>(cogitor_ca_pem_end - cogitor_ca_pem_start);
    const size_t used = (len > 0 && cogitor_ca_pem_start[len - 1] == '\0') ? len - 1 : len;
    return std::string_view(reinterpret_cast<const char*>(cogitor_ca_pem_start), used);
}

constexpr cogitor::iot::DeviceConfig kDeviceConfig{
    CONFIG_COGITOR_GARLAND_MQTT_HOST,
    CONFIG_COGITOR_GARLAND_MQTT_PORT,
    CONFIG_COGITOR_GARLAND_PRODUCT_ID,
    CONFIG_COGITOR_GARLAND_DEVICE_ID,
    CONFIG_COGITOR_GARLAND_ACCESS_TOKEN,
};

constexpr const char* kDefaultGarlandConfig =
    R"json({"strips":[{"gpio":16,"length":8},{"gpio":17,"length":8}],"mode":"effect","effect":"blink","interval_ms":200,"brightness":32})json";

constexpr const char* kIotManifest =
    R"json({"kind":"builtin","title":"Cogitor IoT Client","abi":2,"description":"MQTT/TLS connection to Cogitor IoT platform; uses active transport","softDepends":["mqtt"],"properties":[]})json";
constexpr const char* const kIotSoftDeps[] = {"mqtt", nullptr};
constexpr const char* const kAvailableTransports[] = {"mqtt", nullptr};

/// Raw boot clock in "epoch" shape: monotonic microseconds since power-on,
/// widened to ms. IotService measures its NTP offset against this clock, so it
/// must stay uncorrected.
int64_t boot_epoch_ms() noexcept
{
    return static_cast<int64_t>(esp_timer_get_time()) / 1000;
}

cogitor::app::IotServiceOptions iot_options() noexcept
{
    cogitor::app::IotServiceOptions opts{};
    // net_up stays unset: IotService falls back to hal::net_up(), which reports
    // the default STA netif that WifiSta brings up.
    opts.epoch_clock = &boot_epoch_ms;
    opts.ntp_enabled = true;
    opts.fw_version = esp_app_get_description()->version;
    return opts;
}

cogitor::extensions::ExtensionServiceOptions extension_options() noexcept
{
    cogitor::extensions::ExtensionServiceOptions opts{};
    opts.active_transport = "mqtt";
    opts.available_transports = kAvailableTransports;
    return opts;
}

} // namespace

namespace cogitor_example {

GarlandApp::GarlandApp() noexcept
    : wifi_(CONFIG_COGITOR_GARLAND_WIFI_SSID, CONFIG_COGITOR_GARLAND_WIFI_PASSWORD),
      mqtt_client_(broker_tls_),
      transport_(mqtt_client_, kDeviceConfig),
      session_(transport_, kDeviceConfig, storage_),
      iot_(session_, loop_, iot_options()),
      ota_downloader_(ota_tls_),
      ota_(session_, loop_, ota_downloader_, ota_target_, ota_options(this)),
      leds_(led_hw_, session_),
      garland_(leds_, session_, storage_, loop_),
      metrics_(session_, loop_),
      extensions_(session_, extension_options())
{
    session_.on_ntp_response = cogitor::bind<&GarlandApp::on_ntp_response>(this);
    session_.on_online =
        cogitor::bind<&cogitor::extensions::ExtensionService::on_online>(&extensions_);
    session_.on_attribute_update =
        cogitor::bind<&cogitor::extensions::ExtensionService::on_attribute_update>(&extensions_);
}

bool GarlandApp::init_storage() noexcept
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        (void)nvs_flash_erase();
        err = nvs_flash_init();
    }
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "nvs init failed: %d", static_cast<int>(err));
        return false;
    }
    if (storage_.init() != cogitor::Status::Ok) {
        ESP_LOGE(kTag, "nvs storage init failed");
        return false;
    }
    return true;
}

bool GarlandApp::start_wifi() noexcept
{
    if (wifi_.start() != cogitor::Status::Ok) {
        ESP_LOGE(kTag, "wifi start failed");
        return false;
    }
    if (cogitor::hal::wait_link(wifi_, 30000) != cogitor::Status::Ok) {
        ESP_LOGW(kTag, "wifi link is not up yet, session will retry");
    }
    return true;
}

bool GarlandApp::configure_tls() noexcept
{
    cogitor::hal::TlsConfig broker{};
    broker.auth = cogitor::hal::TlsConfig::Auth::Ca;
    broker.ca_pem = ca_pem();
    // esp-tls always pins a name: it uses common_name, else the host passed to open(),
    // so the broker leaf must carry this host in its SAN either way. Sending it as SNI
    // only also puts it in the ClientHello.
    broker.sni = CONFIG_COGITOR_GARLAND_MQTT_HOST;
    if (broker_tls_.configure(broker) != cogitor::Status::Ok) {
        ESP_LOGE(kTag, "broker tls configure failed");
        return false;
    }

    // The broker connection belongs to the session transport, so the firmware
    // download gets its own TLS stream. No SNI is set here: esp-tls falls back to the
    // host of each connect() call, which is the platform base URL and can differ from
    // the MQTT host, so that name must be in the download server's SAN.
    cogitor::hal::TlsConfig ota{};
    ota.auth = cogitor::hal::TlsConfig::Auth::Ca;
#if CONFIG_COGITOR_GARLAND_OTA_CA_BUNDLE
    // Public-CA download endpoints (Let's Encrypt, a CDN) verify against the esp-idf
    // bundle, so no extra root has to be added to main/certs. Trust::Bundle rejects a
    // non-empty ca_pem instead of ignoring it.
    ota.trust = cogitor::hal::TlsConfig::Trust::Bundle;
#else
    ota.ca_pem = ca_pem();
#endif
    if (ota_tls_.configure(ota) != cogitor::Status::Ok) {
        ESP_LOGE(kTag, "ota tls configure failed");
        return false;
    }
    return true;
}

void GarlandApp::seed_garland_config() noexcept
{
    using cogitor::Result;
    using cogitor::Status;
    if (!garland_.init()) {
        return;
    }
    const Result<size_t> stored =
        storage_.get(cogitor::garland::GarlandServiceOptions{}.storage_key,
                     std::span<uint8_t>(reinterpret_cast<uint8_t*>(garland_cfg_buf_),
                                        sizeof(garland_cfg_buf_)));
    if (stored.status() != Status::NotFound) {
        return;
    }
    const Status seeded = garland_.set_config(kDefaultGarlandConfig);
    if (seeded != Status::Ok) {
        ESP_LOGW(kTag, "default garland config not saved: %d", static_cast<int>(seeded));
    }
}

bool GarlandApp::start_extensions() noexcept
{
    using cogitor::Status;
    using cogitor::extensions::ExtensionDef;
    using cogitor::extensions::ExtensionOps;

    const ExtensionDef iot_def{
        .name = "iot",
        .role = "core",
        .soft_depends = kIotSoftDeps,
        .ops = ExtensionOps{.ctx = this,
                            .manifest_json = &GarlandApp::iot_manifest,
                            .start = &GarlandApp::iot_running,
                            .running = &GarlandApp::iot_running},
    };
    const ExtensionDef led_def{
        .name = "led",
        .ops = ExtensionOps{.ctx = this,
                            .manifest_json = &GarlandApp::led_manifest,
                            .start = &GarlandApp::led_start,
                            .stop = &GarlandApp::led_stop,
                            .running = &GarlandApp::led_running},
    };
    const ExtensionDef garland_def{
        .name = "garland",
        .depends_on = "led",
        .ops = ExtensionOps{.ctx = this,
                            .manifest_json = &GarlandApp::garland_manifest,
                            .write_config = &GarlandApp::garland_write_config,
                            .set_config = &GarlandApp::garland_set_config,
                            .start = &GarlandApp::garland_start,
                            .stop = &GarlandApp::garland_stop,
                            .running = &GarlandApp::garland_running},
    };
    if (extensions_.add(iot_def) != Status::Ok || extensions_.add(led_def) != Status::Ok ||
        extensions_.add(garland_def) != Status::Ok || !extensions_.start()) {
        ESP_LOGE(kTag, "extension service setup failed");
        return false;
    }
    return true;
}

bool GarlandApp::register_services() noexcept
{
    // A dependency mask may only name earlier slots, so the enum doubles as the
    // registration order: leds first, garland on top of leds, the session owner
    // iot next, then the services that publish through the session.
    enum Slot : uint32_t { kLed = 0, kGarland = 1, kIot = 2, kMetrics = 3, kOta = 4 };
    if (!services_.add(leds_, 0u) || !services_.add(garland_, 1u << kLed) ||
        !services_.add(iot_, 0u) || !services_.add(metrics_, 1u << kIot) ||
        !services_.add(ota_, 1u << kIot)) {
        ESP_LOGE(kTag, "service registration failed");
        return false;
    }
    return true;
}

void GarlandApp::run() noexcept
{
    using cogitor::Status;

    if (!init_storage() || !start_wifi() || !configure_tls()) {
        return;
    }
    seed_garland_config();
    if (!start_extensions()) {
        return;
    }
    if (metrics_.add_source(heap_metrics_) != Status::Ok ||
        metrics_.add_source(wifi_) != Status::Ok) {
        ESP_LOGE(kTag, "metrics source registration failed");
        return;
    }
    if (!register_services()) {
        return;
    }
    if (!services_.bring_up()) {
        ESP_LOGE(kTag, "service bring-up failed");
        return;
    }

    ESP_LOGI(kTag, "cogitor garland ready: endpoint=%s:%d product=%s device=%s",
             CONFIG_COGITOR_GARLAND_MQTT_HOST, static_cast<int>(kDeviceConfig.port),
             CONFIG_COGITOR_GARLAND_PRODUCT_ID, CONFIG_COGITOR_GARLAND_DEVICE_ID);
    loop_.run();
}

cogitor::app::OtaServiceOptions GarlandApp::ota_options(void* ctx) noexcept
{
    cogitor::app::OtaServiceOptions opts{};
    opts.updater.progress_step = 10;
    opts.current_version = esp_app_get_description()->version;
    opts.on_installed = &GarlandApp::ota_installed;
    opts.on_installed_ctx = ctx;
    return opts;
}

const char* GarlandApp::iot_manifest(void*) noexcept
{
    return kIotManifest;
}

bool GarlandApp::iot_running(void* ctx) noexcept
{
    return static_cast<const GarlandApp*>(ctx)->iot_.healthy();
}

const char* GarlandApp::led_manifest(void*) noexcept
{
    return cogitor::garland::LedStripService::manifest_json();
}

bool GarlandApp::led_start(void* ctx) noexcept
{
    return static_cast<GarlandApp*>(ctx)->leds_.start();
}

bool GarlandApp::led_stop(void* ctx) noexcept
{
    static_cast<GarlandApp*>(ctx)->leds_.stop();
    return true;
}

bool GarlandApp::led_running(void* ctx) noexcept
{
    return static_cast<const GarlandApp*>(ctx)->leds_.started();
}

const char* GarlandApp::garland_manifest(void*) noexcept
{
    return cogitor::garland::GarlandService::manifest_json();
}

bool GarlandApp::garland_write_config(void* ctx, cogitor::JsonWriter& out) noexcept
{
    auto* self = static_cast<GarlandApp*>(ctx);
    const cogitor::Result<size_t> written = self->garland_.config_json(
        std::span<char>(self->garland_cfg_buf_, sizeof(self->garland_cfg_buf_)));
    if (!written) {
        return false;
    }
    return out.raw(std::string_view(self->garland_cfg_buf_, written.value()));
}

cogitor::Status GarlandApp::garland_set_config(void* ctx, std::string_view json) noexcept
{
    return static_cast<GarlandApp*>(ctx)->garland_.set_config(json);
}

bool GarlandApp::garland_start(void* ctx) noexcept
{
    return static_cast<GarlandApp*>(ctx)->garland_.start();
}

bool GarlandApp::garland_stop(void* ctx) noexcept
{
    static_cast<GarlandApp*>(ctx)->garland_.stop();
    return true;
}

bool GarlandApp::garland_running(void* ctx) noexcept
{
    return static_cast<const GarlandApp*>(ctx)->garland_.started();
}

/// Runs once the new image is committed and its version has been reported. The
/// version publish needs to reach the platform before the reset, so the socket is
/// served once and then given a short grace period.
void GarlandApp::ota_installed(void* ctx) noexcept
{
    static_cast<GarlandApp*>(ctx)->on_ota_installed();
}

void GarlandApp::on_ota_installed() noexcept
{
    (void)session_.poll(0);
    ESP_LOGI(kTag, "firmware installed, rebooting into the new slot");
    cogitor::hal::reboot(500);
}

/// Chained after IotService::on_ntp_response, which already stored the offset.
void GarlandApp::on_ntp_response(const cogitor::iot::NtpResult&) noexcept
{
    if (!iot_.ntp_synced() || iot_.ntp_offset_ms() == logged_ntp_offset_ms_) {
        return;
    }
    logged_ntp_offset_ms_ = iot_.ntp_offset_ms();
    ESP_LOGI(kTag, "ntp synced: offset=%lld ms epoch=%lld",
             static_cast<long long>(logged_ntp_offset_ms_),
             static_cast<long long>(iot_.now_epoch_ms()));
}

} // namespace cogitor_example
