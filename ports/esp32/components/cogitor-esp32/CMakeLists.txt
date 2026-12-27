set(_cogitor_port_srcs
    "../../src/loop_hooks.cpp"
    "../../src/system.cpp"
    "../../src/mem.cpp"
    "../../src/tcp_stream.cpp"
    "../../src/tls_stream.cpp"
    "../../src/udp_datagram.cpp"
    "../../src/nvs_storage.cpp"
    "../../src/flash_block.cpp"
    "../../src/gpio.cpp"
    "../../src/uart.cpp"
    "../../src/spi.cpp"
    "../../src/i2c.cpp"
    "../../src/pwm.cpp"
    "../../src/encoder.cpp"
    "../../src/sdio.cpp"
    "../../src/wifi_sta.cpp"
    "../../src/metrics.cpp")
if(CONFIG_MBEDTLS_KEY_EXCHANGE_PSK AND CONFIG_MBEDTLS_SSL_PROTO_DTLS)
    list(APPEND _cogitor_port_srcs "../../../common/mbedtls_dtls.cpp")
endif()
if(CONFIG_COGITOR_EXTRA_GARLAND)
    list(APPEND _cogitor_port_srcs "../../src/led_strip.cpp")
endif()
if(CONFIG_COGITOR_EXTRA_DISPLAY)
    list(APPEND _cogitor_port_srcs "../../src/esp32_lcd.cpp")
endif()
set(_cogitor_port_reqs cogitor-core)
if(CONFIG_COGITOR_EXTRA_OTA)
    list(APPEND _cogitor_port_srcs "../../src/esp_ota_target.cpp")
    list(APPEND _cogitor_port_reqs cogitor-ota)
endif()

idf_component_register(
    SRCS ${_cogitor_port_srcs}
    INCLUDE_DIRS "../../include" "../../../../include"
    REQUIRES ${_cogitor_port_reqs}
    PRIV_REQUIRES
        esp_timer
        esp_system
        esp_hw_support
        esp_netif
        esp_wifi
        esp_event
        nvs_flash
        esp_driver_gpio
        esp_driver_uart
        esp_driver_spi
        esp_driver_i2c
        esp_driver_ledc
        esp_driver_pcnt
        esp_driver_sdmmc
        esp_driver_rmt
        esp_partition
        app_update
        heap
        esp-tls
        mbedtls
        lwip
        freertos
        log
)
target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_20)
target_compile_options(${COMPONENT_LIB} PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions>
    $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>
    $<$<COMPILE_LANGUAGE:CXX>:-fno-threadsafe-statics>)

foreach(_mbedtls_target mbedtls mbedcrypto mbedx509 everest p256m)
    if(TARGET ${_mbedtls_target})
        target_compile_definitions(${_mbedtls_target} PUBLIC MBEDTLS_PSK_MAX_LEN=64)
    endif()
endforeach()
