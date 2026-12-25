set(_cogitor_fs_srcs
    "../../../src/fs/sd_card.cpp"
    "../src/flash_block.cpp")
set(_cogitor_fs_incs "")
set(_cogitor_fs_defs "")

option(COGITOR_FS_SPIFFS "Build the SPIFFS filesystem backend on ESP32" ON)
option(COGITOR_FS_LITTLEFS "Build the LittleFS filesystem backend on ESP32" OFF)
option(COGITOR_EXTRA_HTTP "Build the optional native HTTP/1.1 client/server extra on ESP32" ON)
option(COGITOR_EXTRA_OTA "Build the optional OTA update extra on ESP32" ON)
option(COGITOR_EXTRA_WS "Build the optional WebSocket/SSE extra on ESP32" ON)
set(COGITOR_FS_SPIFFS_DIR "$ENV{IDF_PATH}/components/spiffs/spiffs/src"
    CACHE PATH "SPIFFS source directory containing spiffs_nucleus.c")
set(COGITOR_FS_LITTLEFS_DIR "" CACHE PATH
    "littlefs source directory containing lfs.c")

set(_cogitor_http_srcs "")
if(COGITOR_EXTRA_HTTP)
    set(_cogitor_http_srcs
        "../../../src/http/headers.cpp"
        "../../../src/http/connection.cpp"
        "../../../src/http/message.cpp"
        "../../../src/http/client.cpp"
        "../../../src/http/server.cpp")
endif()

set(_cogitor_ota_srcs "")
set(_cogitor_ota_defs "")
if(COGITOR_EXTRA_OTA)
    set(_cogitor_ota_srcs
        "../../../src/ota/manifest.cpp"
        "../../../src/ota/target.cpp"
        "../../../src/ota/updater.cpp")
    if(COGITOR_EXTRA_HTTP)
        list(APPEND _cogitor_ota_srcs "../../../src/ota/http_downloader.cpp")
        list(APPEND _cogitor_ota_defs COGITOR_OTA_HAVE_HTTP=1)
    endif()
endif()

set(_cogitor_ws_srcs "")
if(COGITOR_EXTRA_WS)
    if(NOT COGITOR_EXTRA_HTTP)
        message(FATAL_ERROR "COGITOR_EXTRA_WS on ESP32 requires COGITOR_EXTRA_HTTP=ON")
    endif()
    set(_cogitor_ws_srcs
        "../../../src/ws/base64.cpp"
        "../../../src/ws/sha1.cpp"
        "../../../src/ws/utf8.cpp"
        "../../../src/ws/authority.cpp"
        "../../../src/ws/handshake.cpp"
        "../../../src/ws/connection.cpp"
        "../../../src/ws/client.cpp"
        "../../../src/ws/server.cpp"
        "../../../src/sse/parser.cpp"
        "../../../src/sse/writer.cpp"
        "../../../src/sse/client.cpp")
endif()

if(COGITOR_FS_LITTLEFS)
    if(NOT COGITOR_FS_LITTLEFS_DIR OR NOT EXISTS "${COGITOR_FS_LITTLEFS_DIR}/lfs.c" OR NOT EXISTS "${COGITOR_FS_LITTLEFS_DIR}/lfs_util.c")
        message(FATAL_ERROR "COGITOR_FS_LITTLEFS_DIR must point to the upstream littlefs directory containing lfs.c and lfs_util.c")
    endif()
    list(APPEND _cogitor_fs_srcs
        "../../../src/fs/littlefs_volume.cpp"
        "${COGITOR_FS_LITTLEFS_DIR}/lfs.c"
        "${COGITOR_FS_LITTLEFS_DIR}/lfs_util.c")
    list(APPEND _cogitor_fs_incs "${COGITOR_FS_LITTLEFS_DIR}")
    list(APPEND _cogitor_fs_defs
        COGITOR_FS_HAVE_LITTLEFS=1
        LFS_NO_MALLOC LFS_NO_ASSERT LFS_NO_DEBUG LFS_NO_WARN LFS_NO_ERROR)
endif()

if(COGITOR_FS_SPIFFS)
    if(NOT COGITOR_FS_SPIFFS_DIR OR NOT EXISTS "${COGITOR_FS_SPIFFS_DIR}/spiffs_nucleus.c")
        message(FATAL_ERROR "COGITOR_FS_SPIFFS_DIR must point to the upstream SPIFFS src directory containing spiffs_nucleus.c")
    endif()
    list(APPEND _cogitor_fs_srcs
        "../../../src/fs/spiffs_volume.cpp"
        "${COGITOR_FS_SPIFFS_DIR}/spiffs_cache.c"
        "${COGITOR_FS_SPIFFS_DIR}/spiffs_check.c"
        "${COGITOR_FS_SPIFFS_DIR}/spiffs_gc.c"
        "${COGITOR_FS_SPIFFS_DIR}/spiffs_hydrogen.c"
        "${COGITOR_FS_SPIFFS_DIR}/spiffs_nucleus.c")
    list(APPEND _cogitor_fs_incs
        "${CMAKE_CURRENT_LIST_DIR}/../../../src/fs/spiffs_config"
        "${COGITOR_FS_SPIFFS_DIR}")
    list(APPEND _cogitor_fs_defs COGITOR_FS_HAVE_SPIFFS=1)
endif()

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
        "../../../src/motor/pid.cpp"
        "../../../src/motor/velocity_ramp.cpp"
        "../../../src/motor/dc_motor.cpp"
        "../../../src/motor/stepper_motor.cpp"
        "../../../src/motor/servo_motor.cpp"
        "../../../src/app/iot_service.cpp"
        "../../../src/app/motor_service.cpp"
        "../../common/mbedtls_dtls.cpp"
        "../src/loop_hooks.cpp"
        "../src/system.cpp"
        "../src/tcp_stream.cpp"
        "../src/tls_stream.cpp"
        "../src/udp_datagram.cpp"
        "../src/nvs_storage.cpp"
        "../src/gpio.cpp"
        "../src/uart.cpp"
        "../src/spi.cpp"
        "../src/i2c.cpp"
        "../src/pwm.cpp"
        "../src/encoder.cpp"
        "../src/sdio.cpp"
        ${_cogitor_fs_srcs}
        ${_cogitor_http_srcs}
        ${_cogitor_ota_srcs}
        ${_cogitor_ws_srcs}
    INCLUDE_DIRS
        "../include"
        "../../../include"
        ${_cogitor_fs_incs}
    PRIV_REQUIRES
        esp_timer
        esp_system
        esp_hw_support
        esp_netif
        nvs_flash
        esp_driver_gpio
        esp_driver_uart
        esp_driver_spi
        esp_driver_i2c
        esp_driver_ledc
        esp_driver_pcnt
        esp_driver_sdmmc
        esp_partition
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
if(_cogitor_fs_defs)
    target_compile_definitions(${COMPONENT_LIB} PUBLIC ${_cogitor_fs_defs})
endif()
if(_cogitor_ota_defs)
    target_compile_definitions(${COMPONENT_LIB} PUBLIC ${_cogitor_ota_defs})
endif()

idf_component_get_property(mbedtls_lib mbedtls COMPONENT_LIB)
if(mbedtls_lib)
    target_compile_definitions(${mbedtls_lib} PUBLIC MBEDTLS_PSK_MAX_LEN=64)
endif()
if(TARGET mbedtls)
    target_compile_definitions(mbedtls PUBLIC MBEDTLS_PSK_MAX_LEN=64)
endif()
