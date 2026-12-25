idf_component_register(
    SRCS
        "../../../src/core/loop.cpp"
        "../../../src/core/json.cpp"
        "../src/loop_hooks.cpp"
        "../src/system.cpp"
        "../src/tcp_stream.cpp"
        "../src/tls_stream.cpp"
        "../src/nvs_storage.cpp"
        "../src/gpio.cpp"
        "../src/uart.cpp"
    INCLUDE_DIRS
        "../include"
        "../../../include"
    PRIV_REQUIRES
        esp_timer
        esp_system
        esp_hw_support
        esp_netif
        nvs_flash
        esp_driver_gpio
        esp_driver_uart
        esp-tls
        lwip
        freertos
        log
)

target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_20)
target_compile_options(${COMPONENT_LIB} PRIVATE
    -fno-exceptions -fno-rtti -fno-threadsafe-statics)
