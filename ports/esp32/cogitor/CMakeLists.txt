idf_component_register(
    SRCS
        "../../../src/core/loop.cpp"
        "../../../src/core/json.cpp"
        "../../../src/core/sha256.cpp"
        "../../../src/proto/coap/codec.cpp"
        "../../../src/proto/coap/client.cpp"
        "../../../src/proto/mqtt/client.cpp"
        "../../../src/iot/coap_transport.cpp"
        "../../../src/iot/mqtt_transport.cpp"
        "../../../src/iot/session.cpp"
        "../../common/mbedtls_dtls.cpp"
        "../src/loop_hooks.cpp"
        "../src/system.cpp"
        "../src/tcp_stream.cpp"
        "../src/tls_stream.cpp"
        "../src/udp_datagram.cpp"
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
        mbedtls
        lwip
        freertos
        log
)

target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_20)
target_compile_options(${COMPONENT_LIB} PRIVATE
    -fno-exceptions -fno-rtti -fno-threadsafe-statics)

idf_component_get_property(mbedtls_lib mbedtls COMPONENT_LIB)
if(mbedtls_lib)
    target_compile_definitions(${mbedtls_lib} PUBLIC MBEDTLS_PSK_MAX_LEN=64)
endif()
if(TARGET mbedtls)
    target_compile_definitions(mbedtls PUBLIC MBEDTLS_PSK_MAX_LEN=64)
endif()
