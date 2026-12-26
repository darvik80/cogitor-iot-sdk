#include <cstdint>

#include "cogitor/app/netbridge_esp32.hpp"
#include "cogitor/app/netbridge_metrics.hpp"
#include "cogitor/app/service_manager.hpp"
#include "cogitor/core/loop.hpp"
#include "cogitor/hal/esp32.hpp"
#include "cogitor/hal/mbedtls_dtls.hpp"
#include "cogitor/hal/port.hpp"
#include "cogitor/iot/config.hpp"
#include "cogitor/iot/transport.hpp"
#include "esp_err.h"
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
    static cogitor_example::NetbridgeExampleApp app(transport, loop, kDeviceConfig, storage);
    if (!app.setup()) {
        return;
    }

    static app::NetbridgeEsp32 netbridge;
    static app::NetbridgeMetrics netbridge_metrics(netbridge);
    if (app.metrics().add_source(netbridge_metrics) != Status::Ok) {
        return;
    }

    app::ServiceManager services;
    if (!services.add(netbridge) || !services.add(app.iot(), 1u) ||
        !services.add(app.metrics(), 1u << 1)) {
        return;
    }
    if (!services.bring_up()) {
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
