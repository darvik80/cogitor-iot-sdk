#include <cstdint>
#include <span>
#include <string_view>

#include "cogitor/app/netbridge_stm32.hpp"
#include "cogitor/app/service_manager.hpp"
#include "cogitor/core/loop.hpp"
#include "cogitor/hal/port.hpp"
#include "cogitor/hal/stm32.hpp"
#include "cogitor/hal/storage.hpp"
#include "cogitor/iot/config.hpp"
#include "netbridge_example_app.hpp"

#ifndef COGITOR_EXAMPLE_WIFI_SSID
#define COGITOR_EXAMPLE_WIFI_SSID ""
#endif
#ifndef COGITOR_EXAMPLE_WIFI_PASSWORD
#define COGITOR_EXAMPLE_WIFI_PASSWORD ""
#endif
#ifndef COGITOR_EXAMPLE_MQTT_HOST
#define COGITOR_EXAMPLE_MQTT_HOST ""
#endif
#ifndef COGITOR_EXAMPLE_MQTT_PORT
#define COGITOR_EXAMPLE_MQTT_PORT 1883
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

namespace {

constexpr cogitor::iot::DeviceConfig kDeviceConfig{
    COGITOR_EXAMPLE_MQTT_HOST,
    static_cast<uint16_t>(COGITOR_EXAMPLE_MQTT_PORT),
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

} // namespace

/// Call from a FreeRTOS task after tcpip_init() and scheduler start.
extern "C" void cogitor_netbridge_example_start(void)
{
    using namespace cogitor;

    if (COGITOR_EXAMPLE_MQTT_HOST[0] == '\0') {
        return;
    }

    static hal::stm32::TcpStream stream;
    static NoStorage storage;
    static Loop loop(hal::loop_hooks());
    static cogitor_example::NetbridgeExampleApp app(loop, stream, kDeviceConfig, storage);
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
