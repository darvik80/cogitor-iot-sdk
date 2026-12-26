#include <cstdint>
#include <span>
#include <string_view>

#include "cogitor/app/netbridge_stm32.hpp"
#include "cogitor/app/service_manager.hpp"
#include "cogitor/core/loop.hpp"
#include "cogitor/hal/port.hpp"
#include "cogitor/hal/stm32.hpp"
#include "cogitor/hal/storage.hpp"
#include "cogitor/hal/system.hpp"
#include "cogitor/iot/config.hpp"
#include "cogitor/iot/transport.hpp"
#include "netbridge_example_app.hpp"

#ifndef COGITOR_EXAMPLE_WIFI_SSID
#define COGITOR_EXAMPLE_WIFI_SSID ""
#endif
#ifndef COGITOR_EXAMPLE_WIFI_PASSWORD
#define COGITOR_EXAMPLE_WIFI_PASSWORD ""
#endif
#ifndef COGITOR_EXAMPLE_TRANSPORT_COAP
#define COGITOR_EXAMPLE_TRANSPORT_COAP 0
#endif
#ifndef COGITOR_EXAMPLE_COAP_PLAIN_UDP
#define COGITOR_EXAMPLE_COAP_PLAIN_UDP 0
#endif
#ifndef COGITOR_EXAMPLE_HOST
#define COGITOR_EXAMPLE_HOST ""
#endif
#ifndef COGITOR_EXAMPLE_PORT
#define COGITOR_EXAMPLE_PORT (COGITOR_EXAMPLE_TRANSPORT_COAP ? 5684 : 1883)
#endif
#ifndef COGITOR_EXAMPLE_PRODUCT_ID
#define COGITOR_EXAMPLE_PRODUCT_ID ""
#endif
#ifndef COGITOR_EXAMPLE_DEVICE_ID
#define COGITOR_EXAMPLE_DEVICE_ID ""
#endif
#ifndef COGITOR_EXAMPLE_ACCESS_TOKEN
#define COGITOR_EXAMPLE_ACCESS_TOKEN ""
#endif

#if COGITOR_EXAMPLE_TRANSPORT_COAP
#include "cogitor/hal/mbedtls_dtls.hpp"
#include "cogitor/iot/coap_transport.hpp"
#else
#include "cogitor/iot/mqtt_transport.hpp"
#include "cogitor/proto/mqtt/client.hpp"
#endif

namespace {

constexpr cogitor::iot::DeviceConfig kDeviceConfig{
    COGITOR_EXAMPLE_HOST,
    static_cast<uint16_t>(COGITOR_EXAMPLE_PORT),
    COGITOR_EXAMPLE_PRODUCT_ID,
    COGITOR_EXAMPLE_DEVICE_ID,
    COGITOR_EXAMPLE_ACCESS_TOKEN,
};

class NoStorage final : public cogitor::hal::Storage {
public:
    cogitor::Result<size_t> get(std::string_view, std::span<uint8_t>) override
    {
        return cogitor::Status::NotFound;
    }
    cogitor::Status set(std::string_view, std::span<const uint8_t>) override
    {
        return cogitor::Status::Unsupported;
    }
    cogitor::Status erase(std::string_view) override
    {
        return cogitor::Status::Unsupported;
    }
    cogitor::Status commit() override { return cogitor::Status::Unsupported; }
};

/// Seconds since scheduler start; IotService turns it into wall time with the
/// platform NTP offset, so no RTC or LWIP SNTP client is required.
int64_t boot_epoch_ms() noexcept
{
    return static_cast<int64_t>(cogitor::hal::uptime_s()) * 1000;
}

} // namespace

/// Call from a FreeRTOS task after tcpip_init() and scheduler start.
extern "C" void cogitor_netbridge_example_start(void)
{
    using namespace cogitor;

    if (COGITOR_EXAMPLE_HOST[0] == '\0') {
        return;
    }

    static NoStorage storage;
    static Loop loop(hal::loop_hooks());
#if COGITOR_EXAMPLE_TRANSPORT_COAP
    static hal::stm32::UdpDatagram udp;
#if COGITOR_EXAMPLE_COAP_PLAIN_UDP
    static const iot::CoapTransportOptions kCoapOptions{
        .security = iot::CoapSecurity::PlainUdp, .port = kDeviceConfig.port};
    static iot::CoapTransport transport(udp, kDeviceConfig, kCoapOptions);
#else
    static hal::mbedtls::DtlsDatagram dtls(udp);
    static const iot::CoapTransportOptions kCoapOptions{.port = kDeviceConfig.port};
    static iot::CoapTransport transport(dtls, kDeviceConfig, kCoapOptions);
#endif
#else
    static hal::stm32::TcpStream stream;
    static mqtt::Client client(stream);
    static iot::MqttTransport transport(client, kDeviceConfig);
#endif
    app::IotServiceOptions iot_opts{};
    iot_opts.epoch_clock = &boot_epoch_ms;
    static cogitor_example::NetbridgeExampleApp app(transport, loop, kDeviceConfig,
                                                    storage, iot_opts);
    if (!app.setup()) {
        return;
    }

    static app::NetbridgeStm32 netbridge;
    app::ServiceManager services;
    if (!services.add(netbridge) || !services.add(app.iot(), 1u) ||
        !services.add(app.metrics(), 1u << 1)) {
        return;
    }
    if (!services.bring_up()) {
        return;
    }

    if (COGITOR_EXAMPLE_WIFI_SSID[0] != '\0') {
        (void)netbridge.set_wifi_credentials(COGITOR_EXAMPLE_WIFI_SSID,
                                             COGITOR_EXAMPLE_WIFI_PASSWORD, true);
    }

    loop.run();
}
