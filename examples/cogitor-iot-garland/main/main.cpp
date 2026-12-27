#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>

#include "cogitor/app/iot_service.hpp"
#include "cogitor/app/metrics_service.hpp"
#include "cogitor/app/service_manager.hpp"
#include "cogitor/core/function_ref.hpp"
#include "cogitor/core/json.hpp"
#include "cogitor/core/loop.hpp"
#include "cogitor/core/result.hpp"
#include "cogitor/extensions/extension_service.hpp"
#include "cogitor/garland/garland_service.hpp"
#include "cogitor/garland/led_strip_service.hpp"
#include "cogitor/hal/esp32.hpp"
#include "cogitor/hal/mem.hpp"
#include "cogitor/hal/port.hpp"
#include "cogitor/iot/config.hpp"
#include "cogitor/iot/session.hpp"
#if CONFIG_COGITOR_GARLAND_TRANSPORT_COAP
#include "cogitor/iot/coap_transport.hpp"
#if !CONFIG_COGITOR_GARLAND_COAP_PLAIN_UDP &&                                       \
    !(CONFIG_MBEDTLS_KEY_EXCHANGE_PSK && CONFIG_MBEDTLS_SSL_PROTO_DTLS)
#error "CoAP/DTLS needs CONFIG_MBEDTLS_KEY_EXCHANGE_PSK and CONFIG_MBEDTLS_SSL_PROTO_DTLS"
#endif
#if !CONFIG_COGITOR_GARLAND_COAP_PLAIN_UDP
#include "cogitor/hal/mbedtls_dtls.hpp"
#endif
#else
#include "cogitor/hal/tls.hpp"
#include "cogitor/iot/mqtt_transport.hpp"
#include "cogitor/proto/mqtt/client.hpp"
#endif
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "nvs_flash.h"

#if CONFIG_COGITOR_EXTRA_OTA
#if !CONFIG_COGITOR_EXTRA_HTTP
#error "OTA in this example needs the HTTP extra for the firmware downloader"
#endif
#include "cogitor/app/ota_service.hpp"
#include "cogitor/hal/system.hpp"
#include "cogitor/hal/tls.hpp"
#include "cogitor/ota/esp_ota_target.hpp"
#include "cogitor/ota/http_downloader.hpp"
#endif

#if !CONFIG_COGITOR_GARLAND_TRANSPORT_COAP || CONFIG_COGITOR_EXTRA_OTA
extern "C" {
// EMBED_TXTFILES "certs/cogitor_ca.pem" -> PEM in flash with trailing NUL.
extern const uint8_t cogitor_ca_pem_start[] asm("_binary_cogitor_ca_pem_start");
extern const uint8_t cogitor_ca_pem_end[] asm("_binary_cogitor_ca_pem_end");
}
#endif

namespace {

constexpr const char* kTag = "garland";

#if !CONFIG_COGITOR_GARLAND_TRANSPORT_COAP || CONFIG_COGITOR_EXTRA_OTA
/// The embedded PEM keeps the assembler's trailing NUL; strip it so the length
/// matches the certificate text.
std::string_view ca_pem() noexcept
{
    const size_t len = static_cast<size_t>(cogitor_ca_pem_end - cogitor_ca_pem_start);
    const size_t used = (len > 0 && cogitor_ca_pem_start[len - 1] == '\0') ? len - 1 : len;
    return std::string_view(reinterpret_cast<const char*>(cogitor_ca_pem_start), used);
}
#endif

#if CONFIG_COGITOR_GARLAND_TRANSPORT_COAP
constexpr uint16_t kPlatformPort = CONFIG_COGITOR_GARLAND_COAP_PORT;
constexpr const char* kPlatformHost = CONFIG_COGITOR_GARLAND_COAP_HOST;
#else
constexpr uint16_t kPlatformPort = CONFIG_COGITOR_GARLAND_MQTT_PORT;
constexpr const char* kPlatformHost = CONFIG_COGITOR_GARLAND_MQTT_HOST;
#endif

constexpr cogitor::iot::DeviceConfig kDeviceConfig{
    kPlatformHost,
    kPlatformPort,
    CONFIG_COGITOR_GARLAND_PRODUCT_ID,
    CONFIG_COGITOR_GARLAND_DEVICE_ID,
    CONFIG_COGITOR_GARLAND_ACCESS_TOKEN,
};

constexpr const char* kDefaultGarlandConfig =
    R"json({"strips":[{"gpio":16,"length":8},{"gpio":17,"length":8}],"mode":"effect","effect":"blink","interval_ms":200,"brightness":32})json";

cogitor::hal::esp32::WifiSta* g_wifi = nullptr;
#if CONFIG_COGITOR_EXTRA_OTA
cogitor::iot::Session* g_session = nullptr;

/// Runs once the new image is committed and its version has been reported. The
/// version publish needs to reach the platform before the reset, so the socket is
/// served once and then given a short grace period.
void ota_installed(void*) noexcept
{
    if (g_session != nullptr) {
        (void)g_session->poll(0);
    }
    ESP_LOGI(kTag, "firmware installed, rebooting into the new slot");
    cogitor::hal::reboot(500);
}
#endif

bool net_up() noexcept
{
    return g_wifi != nullptr && g_wifi->link_up();
}

constexpr const char* kIotManifest =
    R"json({"kind":"builtin","title":"Cogitor IoT Client","abi":2,"description":"MQTT/TLS connection to Cogitor IoT platform; uses active transport","softDepends":["mqtt","coap"],"properties":[]})json";
constexpr const char* const kIotSoftDeps[] = {"mqtt", "coap", nullptr};

cogitor::garland::LedStripService* g_led = nullptr;
cogitor::garland::GarlandService* g_garland = nullptr;
cogitor::app::IotService* g_iot = nullptr;

/// Raw boot clock in "epoch" shape: monotonic microseconds since power-on,
/// widened to ms. IotService measures its NTP offset against this clock, so it
/// must stay uncorrected; only synced_epoch_ms() below applies the offset.
int64_t boot_epoch_ms() noexcept
{
    return static_cast<int64_t>(esp_timer_get_time()) / 1000;
}

int64_t g_ntp_offset_ms = 0;

uint64_t synced_epoch_ms() noexcept
{
    const int64_t epoch = boot_epoch_ms() + g_ntp_offset_ms;
    return epoch > 0 ? static_cast<uint64_t>(epoch) : 0u;
}

/// Chained after IotService::on_ntp_response, which already stored the offset.
void on_ntp_response(const cogitor::iot::NtpResult&) noexcept
{
    if (g_iot == nullptr || !g_iot->ntp_synced() ||
        g_iot->ntp_offset_ms() == g_ntp_offset_ms) {
        return;
    }
    g_ntp_offset_ms = g_iot->ntp_offset_ms();
    ESP_LOGI(kTag, "ntp synced: offset=%lld ms epoch=%llu",
             static_cast<long long>(g_ntp_offset_ms),
             static_cast<unsigned long long>(synced_epoch_ms()));
}

char g_garland_cfg_buf[cogitor::garland::GarlandService::kConfigMax]{};

const char* iot_manifest(void*) noexcept { return kIotManifest; }
bool iot_start(void*) noexcept { return g_iot != nullptr && g_iot->healthy(); }
bool iot_running(void*) noexcept { return g_iot != nullptr && g_iot->healthy(); }

const char* led_manifest(void*) noexcept
{
    return cogitor::garland::LedStripService::manifest_json();
}
bool led_start(void*) noexcept { return g_led != nullptr && g_led->start(); }
bool led_stop(void*) noexcept
{
    if (g_led == nullptr) {
        return false;
    }
    g_led->stop();
    return true;
}
bool led_running(void*) noexcept { return g_led != nullptr && g_led->started(); }

const char* garland_manifest(void*) noexcept
{
    return cogitor::garland::GarlandService::manifest_json();
}
bool garland_write_config(void*, cogitor::JsonWriter& out) noexcept
{
    if (g_garland == nullptr) {
        return false;
    }
    const cogitor::Result<size_t> written = g_garland->config_json(
        std::span<char>(g_garland_cfg_buf, sizeof(g_garland_cfg_buf)));
    if (!written) {
        return false;
    }
    return out.raw(std::string_view(g_garland_cfg_buf, written.value()));
}
cogitor::Status garland_set_config(void*, std::string_view json) noexcept
{
    if (g_garland == nullptr) {
        return cogitor::Status::InvalidArg;
    }
    return g_garland->set_config(json);
}
bool garland_start(void*) noexcept { return g_garland != nullptr && g_garland->start(); }
bool garland_stop(void*) noexcept
{
    if (g_garland == nullptr) {
        return false;
    }
    g_garland->stop();
    return true;
}
bool garland_running(void*) noexcept { return g_garland != nullptr && g_garland->started(); }

} // namespace

extern "C" void app_main(void)
{
    using namespace cogitor;

    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        (void)nvs_flash_erase();
        err = nvs_flash_init();
    }
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "nvs init failed: %d", static_cast<int>(err));
        return;
    }

    static hal::esp32::WifiSta wifi(CONFIG_COGITOR_GARLAND_WIFI_SSID,
                                   CONFIG_COGITOR_GARLAND_WIFI_PASSWORD);
    g_wifi = &wifi;
    if (wifi.start() != Status::Ok) {
        ESP_LOGE(kTag, "wifi start failed");
        return;
    }
    if (hal::wait_link(wifi, 30000) != Status::Ok) {
        ESP_LOGW(kTag, "wifi link is not up yet, session will retry");
    }

#if !CONFIG_COGITOR_GARLAND_TRANSPORT_COAP
    static hal::esp32::TlsStream tls;
    hal::TlsConfig tls_cfg{};
    tls_cfg.auth = hal::TlsConfig::Auth::Ca;
    tls_cfg.ca_pem = ca_pem();
    // esp-tls always pins a name: it uses common_name, else the host passed to open(),
    // so the broker leaf must carry this host in its SAN either way. Sending it as SNI
    // only also puts it in the ClientHello.
    tls_cfg.sni = CONFIG_COGITOR_GARLAND_MQTT_HOST;
    if (tls.configure(tls_cfg) != Status::Ok) {
        ESP_LOGE(kTag, "tls configure failed");
        return;
    }
#endif

    static hal::esp32::NvsStorage storage;
    if (storage.init() != Status::Ok) {
        ESP_LOGE(kTag, "nvs storage init failed");
        return;
    }

    static Loop loop(hal::loop_hooks());
#if CONFIG_COGITOR_GARLAND_TRANSPORT_COAP
    static hal::esp32::UdpDatagram udp;
    iot::CoapTransportOptions coap_opts{};
    coap_opts.port = kDeviceConfig.port;
    coap_opts.epoch_clock = &synced_epoch_ms;
  #if CONFIG_COGITOR_GARLAND_COAP_PLAIN_UDP
    coap_opts.security = iot::CoapSecurity::PlainUdp;
    ESP_LOGI(kTag, "transport: CoAP over plain UDP with token auth");
    static COGITOR_PSRAM_BSS iot::CoapTransport transport(udp, kDeviceConfig, coap_opts);
  #else
    static COGITOR_PSRAM_BSS hal::mbedtls::DtlsDatagram dtls(udp);
    ESP_LOGI(kTag, "transport: CoAPS over DTLS-PSK");
    static COGITOR_PSRAM_BSS iot::CoapTransport transport(dtls, kDeviceConfig, coap_opts);
  #endif
#else
    static COGITOR_PSRAM_BSS mqtt::Client mqtt_client(tls);
    static iot::MqttTransport transport(mqtt_client, kDeviceConfig);
#endif
    static COGITOR_PSRAM_BSS iot::Session session(transport, kDeviceConfig, storage);
    app::IotServiceOptions iot_opts{};
    iot_opts.net_up = &net_up;
    iot_opts.epoch_clock = &boot_epoch_ms;
    iot_opts.ntp_enabled = true;
    iot_opts.fw_version = esp_app_get_description()->version;
    static app::IotService iot_svc(session, loop, iot_opts);

#if CONFIG_COGITOR_EXTRA_OTA
    g_session = &session;
    // The broker connection belongs to the session transport, so the firmware
    // download gets its own TLS stream. No SNI is set here: esp-tls falls back to the
    // host of each connect() call, which is the platform base URL and can differ from
    // the MQTT host, so that name must be in the download server's SAN.
    static hal::esp32::TlsStream ota_tls;
    hal::TlsConfig ota_tls_cfg{};
    ota_tls_cfg.auth = hal::TlsConfig::Auth::Ca;
#if CONFIG_COGITOR_GARLAND_OTA_CA_BUNDLE
    // Public-CA download endpoints (Let's Encrypt, a CDN) verify against the esp-idf
    // bundle, so no extra root has to be added to main/certs. Trust::Bundle rejects a
    // non-empty ca_pem instead of ignoring it.
    ota_tls_cfg.trust = hal::TlsConfig::Trust::Bundle;
#else
    ota_tls_cfg.ca_pem = ca_pem();
#endif
    if (ota_tls.configure(ota_tls_cfg) != Status::Ok) {
        ESP_LOGE(kTag, "ota tls configure failed");
        return;
    }
    static ota::HttpDownloader ota_downloader(ota_tls);
    static ota::esp32::EspOtaTarget ota_target;
    app::OtaServiceOptions ota_opts{};
    ota_opts.updater.progress_step = 10;
    ota_opts.current_version = iot_opts.fw_version;
    ota_opts.on_installed = &ota_installed;
    static app::OtaService ota_svc(session, loop, ota_downloader, ota_target, ota_opts);
#endif

    static hal::esp32::LedStrip led_hw;
    static COGITOR_PSRAM_BSS garland::LedStripService led_svc(led_hw, session);
    static COGITOR_PSRAM_BSS garland::GarlandService garland_svc(led_svc, session, storage, loop);

    static hal::esp32::HeapMetrics heap_metrics;
    static app::MetricsService metrics_svc(session, loop);
    if (metrics_svc.add_source(heap_metrics) != Status::Ok ||
        metrics_svc.add_source(wifi) != Status::Ok) {
        ESP_LOGE(kTag, "metrics source registration failed");
        return;
    }

    if (garland_svc.init()) {
        const Result<size_t> stored =
            storage.get(garland::GarlandServiceOptions{}.storage_key,
                        std::span<uint8_t>(reinterpret_cast<uint8_t*>(g_garland_cfg_buf),
                                           sizeof(g_garland_cfg_buf)));
        if (stored.status() == Status::NotFound) {
            const Status seeded = garland_svc.set_config(kDefaultGarlandConfig);
            if (seeded != Status::Ok) {
                ESP_LOGW(kTag, "default garland config not saved: %d",
                         static_cast<int>(seeded));
            }
        }
    }

#if CONFIG_COGITOR_GARLAND_TRANSPORT_COAP
    static const char* const kAvailableTransports[] = {"coap", nullptr};
    constexpr const char* kActiveTransport = "coap";
#else
    static const char* const kAvailableTransports[] = {"mqtt", nullptr};
    constexpr const char* kActiveTransport = "mqtt";
#endif
    extensions::ExtensionServiceOptions ext_opts{};
    ext_opts.active_transport = kActiveTransport;
    ext_opts.available_transports = kAvailableTransports;
    static extensions::ExtensionService ext(session, ext_opts);

    extensions::ExtensionDef iot_def{};
    iot_def.name = "iot";
    iot_def.kind = "builtin";
    iot_def.role = "core";
    iot_def.version = "1.0.0";
    iot_def.soft_depends = kIotSoftDeps;
    iot_def.ops.manifest_json = &iot_manifest;
    iot_def.ops.start = &iot_start;
    iot_def.ops.running = &iot_running;

    extensions::ExtensionDef led_def{};
    led_def.name = "led";
    led_def.kind = "builtin";
    led_def.role = "normal";
    led_def.version = "1.0.0";
    led_def.ops.manifest_json = &led_manifest;
    led_def.ops.start = &led_start;
    led_def.ops.stop = &led_stop;
    led_def.ops.running = &led_running;

    extensions::ExtensionDef garland_def{};
    garland_def.name = "garland";
    garland_def.kind = "builtin";
    garland_def.role = "normal";
    garland_def.version = "1.0.0";
    garland_def.depends_on = "led";
    garland_def.ops.manifest_json = &garland_manifest;
    garland_def.ops.write_config = &garland_write_config;
    garland_def.ops.set_config = &garland_set_config;
    garland_def.ops.start = &garland_start;
    garland_def.ops.stop = &garland_stop;
    garland_def.ops.running = &garland_running;

    if (ext.add(iot_def) != Status::Ok || ext.add(led_def) != Status::Ok ||
        ext.add(garland_def) != Status::Ok || !ext.start()) {
        ESP_LOGE(kTag, "extension service setup failed");
        return;
    }

    g_led = &led_svc;
    g_garland = &garland_svc;
    g_iot = &iot_svc;
    session.on_ntp_response = cogitor::fn<&on_ntp_response>();
    session.on_online = bind<&extensions::ExtensionService::on_online>(&ext);
    session.on_attribute_update =
        bind<&extensions::ExtensionService::on_attribute_update>(&ext);

    app::ServiceManager services;
    if (!services.add(led_svc, 0u) || !services.add(garland_svc, 1u << 0) ||
        !services.add(iot_svc, 0u) || !services.add(metrics_svc, 1u << 2)
#if CONFIG_COGITOR_EXTRA_OTA
        || !services.add(ota_svc, 1u << 2)
#endif
    ) {
        ESP_LOGE(kTag, "service registration failed");
        return;
    }
    if (!services.bring_up()) {
        ESP_LOGE(kTag, "service bring-up failed");
        return;
    }

    ESP_LOGI(kTag, "cogitor garland ready: endpoint=%s:%d product=%s device=%s",
             kPlatformHost, static_cast<int>(kDeviceConfig.port),
             CONFIG_COGITOR_GARLAND_PRODUCT_ID, CONFIG_COGITOR_GARLAND_DEVICE_ID);
    loop.run();
}
