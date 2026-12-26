# ESP32 glue between cogitor::app::IotService and netbridge.
# Consumer project adds this directory and netbridge/hosts/esp32 to
# EXTRA_COMPONENT_DIRS and lists cogitor_netbridge in REQUIRES.

idf_component_register(
    SRCS "src/netbridge_esp32.cpp" "src/netbridge_metrics.cpp"
    INCLUDE_DIRS "include"
    REQUIRES cogitor-iot cogitor-app cogitor-core netbridge_esp32 esp_netif
)
