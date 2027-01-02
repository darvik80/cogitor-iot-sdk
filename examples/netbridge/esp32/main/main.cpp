#include <cstdint>

#include "cogitor/app/netbridge_esp32.hpp"
#include "cogitor/app/netbridge_metrics.hpp"
#include "cogitor/core/loop.hpp"
#include "cogitor/extensions/extension_service.hpp"
#include "cogitor/hal/esp32.hpp"
#include "cogitor/hal/mbedtls_dtls.hpp"
#include "cogitor/hal/port.hpp"
#include "cogitor/hal/system.hpp"
#include "cogitor/iot/config.hpp"
#include "cogitor/iot/transport.hpp"
#include "esp_app_desc.h"
#include "esp_err.h"
#include "esp_timer.h"
#include "netbridge_example_app.hpp"
#include "nvs_flash.h"

#if CONFIG_COGITOR_EXAMPLE_TRANSPORT_COAP
#include "cogitor/iot/coap_transport.hpp"
#if !CONFIG_COGITOR_EXAMPLE_COAP_PLAIN_UDP &&                                        \
    !(CONFIG_MBEDTLS_KEY_EXCHANGE_PSK && CONFIG_MBEDTLS_SSL_PROTO_DTLS)
#error "CoAP/DTLS needs CONFIG_MBEDTLS_KEY_EXCHANGE_PSK and CONFIG_MBEDTLS_SSL_PROTO_DTLS (see sdkconfig.defaults)"
#endif
#else
#include "cogitor/iot/mqtt_transport.hpp"
#include "cogitor/proto/mqtt/client.hpp"
#endif

namespace {

const cogitor::iot::DeviceConfig kDeviceConfig{
    CONFIG_COGITOR_EXAMPLE_HOST,
    static_cast<uint16_t>(CONFIG_COGITOR_EXAMPLE_PORT),
    CONFIG_COGITOR_EXAMPLE_PRODUCT_ID,
    CONFIG_COGITOR_EXAMPLE_DEVICE_ID,
    CONFIG_COGITOR_EXAMPLE_ACCESS_TOKEN,
};

/// Monotonic boot clock: IotService turns it into wall time with the platform
/// NTP offset, without an RTC or the LWIP SNTP client.
int64_t boot_epoch_ms() noexcept
{
    return static_cast<int64_t>(esp_timer_get_time()) / 1000;
}

/// The Extensions tab reads these manifests through the `extension` RPC. Neither name can be
/// stopped from the panel: the cloud client is how the panel is reached, and the link carries
/// everything above it.
constexpr const char* kIotManifest =
    R"json({"kind":"builtin","title":"Cogitor IoT Client","abi":2,"description":"Platform session over the transport built into the image","properties":[]})json";
constexpr const char* kNetlinkManifest =
    R"json({"kind":"builtin","title":"Netbridge link","abi":2,"description":"ESP32 station side of the SPI/UART bridge to the network coprocessor","properties":[]})json";

/// The image carries one transport, so the panel is offered exactly that one.
#if CONFIG_COGITOR_EXAMPLE_TRANSPORT_COAP
constexpr const char* kTransportName = "coap";
#else
constexpr const char* kTransportName = "mqtt";
#endif
constexpr const char* const kTransportList[] = {kTransportName, nullptr};
constexpr const char* const kIotSoftDeps[] = {kTransportName, nullptr};

bool iot_running(void* ctx) noexcept
{
    return static_cast<cogitor::app::IotService*>(ctx)->online();
}

bool netlink_running(void* ctx) noexcept
{
    return static_cast<cogitor::app::NetbridgeEsp32*>(ctx)->ready();
}

bool netlink_start(void* ctx) noexcept
{
    return static_cast<cogitor::app::NetbridgeEsp32*>(ctx)->start();
}

const char* iot_manifest(void*) noexcept
{
    return kIotManifest;
}

const char* netlink_manifest(void*) noexcept
{
    return kNetlinkManifest;
}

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
        return;
    }

    static hal::esp32::NvsStorage storage;
    if (storage.init() != Status::Ok) {
        return;
    }

    static Loop loop(hal::loop_hooks());
#if CONFIG_COGITOR_EXAMPLE_TRANSPORT_COAP
    static hal::esp32::UdpDatagram udp;
    iot::CoapTransportOptions coap_opts{};
    coap_opts.port = kDeviceConfig.port;
#if CONFIG_COGITOR_EXAMPLE_COAP_PLAIN_UDP
    coap_opts.security = iot::CoapSecurity::PlainUdp;
    static iot::CoapTransport transport(udp, kDeviceConfig, coap_opts);
#else
    static hal::mbedtls::DtlsDatagram dtls(udp);
    static iot::CoapTransport transport(dtls, kDeviceConfig, coap_opts);
#endif
#else
    static hal::esp32::TcpStream stream;
    static mqtt::Client client(stream);
    static iot::MqttTransport transport(client, kDeviceConfig);
#endif
    app::IotServiceOptions iot_opts{};
    iot_opts.epoch_clock = &boot_epoch_ms;
    iot_opts.fw_version = esp_app_get_description()->version;
    iot_opts.reboot = &hal::reboot;
    extensions::ExtensionServiceOptions ext_opts{};
    ext_opts.active_transport = kTransportName;
    ext_opts.available_transports = kTransportList;
    static cogitor_example::NetbridgeExampleApp app(transport, loop, kDeviceConfig,
                                                    storage, iot_opts, ext_opts);
    if (!app.setup()) {
        return;
    }

    static app::NetbridgeEsp32 netbridge;
    static app::NetbridgeMetrics netbridge_metrics(netbridge);
    if (app.metrics().add_source(netbridge_metrics) != Status::Ok) {
        return;
    }

    const extensions::ExtensionDef netlink_def{
        .name = "netlink",
        .ops = extensions::ExtensionOps{.ctx = &netbridge,
                                        .manifest_json = &netlink_manifest,
                                        .start = &netlink_start,
                                        .running = &netlink_running},
    };
    const extensions::ExtensionDef iot_def{
        .name = "iot",
        .role = "core",
        .depends_on = "netlink",
        .soft_depends = kIotSoftDeps,
        .ops = extensions::ExtensionOps{.ctx = &app.iot(),
                                        .manifest_json = &iot_manifest,
                                        .start = &iot_running,
                                        .running = &iot_running},
    };
    if (!app.add_extension(netlink_def) || !app.add_extension(iot_def) ||
        !app.start_extensions()) {
        return;
    }

    // Start order: netbridge brings up the link, IotService connects through it,
    // metrics publishes after IotService.
    if (!netbridge.init() || !netbridge.start() || !app.iot().init() || !app.iot().start() ||
        !app.metrics().init() || !app.metrics().start()) {
        return;
    }

    if (CONFIG_COGITOR_EXAMPLE_WIFI_SSID[0] != '\0') {
        (void)netbridge.configure_wifi(CONFIG_COGITOR_EXAMPLE_WIFI_SSID,
                                       CONFIG_COGITOR_EXAMPLE_WIFI_PASSWORD, true);
    } else {
        (void)netbridge.connect_wifi();
    }

    loop.run();
}
