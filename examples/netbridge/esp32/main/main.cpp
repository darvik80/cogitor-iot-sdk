#include <cstdint>

#include "cogitor/app/netbridge_esp32.hpp"
#include "cogitor/app/netbridge_metrics.hpp"
#include "cogitor/app/service_manager.hpp"
#include "cogitor/core/loop.hpp"
#include "cogitor/hal/esp32.hpp"
#include "cogitor/hal/port.hpp"
#include "cogitor/iot/config.hpp"
#include "esp_err.h"
#include "netbridge_example_app.hpp"
#include "nvs_flash.h"

namespace {

const cogitor::iot::DeviceConfig kDeviceConfig{
    CONFIG_COGITOR_EXAMPLE_MQTT_HOST,
    static_cast<uint16_t>(CONFIG_COGITOR_EXAMPLE_MQTT_PORT),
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
    static hal::esp32::TcpStream stream;
    static cogitor_example::NetbridgeExampleApp app(loop, stream, kDeviceConfig, storage);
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
