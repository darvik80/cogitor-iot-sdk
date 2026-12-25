cmake_minimum_required(VERSION 3.20)
project(cogitor-iot-sdk LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(COGITOR_BUILD_TESTS "Build host tests" ON)
option(COGITOR_PORT_HOST "Build the desktop host HAL port" ON)
option(COGITOR_PORT_STM32 "Build the STM32 HAL port (bare-metal or FreeRTOS)" OFF)
option(COGITOR_ENABLE_DTLS "Compile mbedTLS PSK DTLS datagram support in host/Linux ports" OFF)
option(COGITOR_ADAPTER_ALICLOUD "Build optional Alibaba Cloud IoT (Alink) compatibility adapter" OFF)
option(COGITOR_ADAPTER_THINGSBOARD "Build optional ThingsBoard compatibility adapter" OFF)
option(COGITOR_NETBRIDGE_STM32 "Build the STM32 netbridge integration target" OFF)
option(COGITOR_FS_LITTLEFS "Build the LittleFS filesystem backend" OFF)
option(COGITOR_FS_SPIFFS "Build the SPIFFS filesystem backend" OFF)
option(COGITOR_EXTRA_HTTP "Build the optional native HTTP/1.1 client/server extra" ON)
option(COGITOR_EXTRA_OTA "Build the optional OTA update extra" ON)
option(COGITOR_EXTRA_WS "Build the optional WebSocket/SSE extra" ON)
set(COGITOR_LITTLEFS_DIR "" CACHE PATH
    "littlefs source directory containing lfs.c (required with COGITOR_FS_LITTLEFS=ON)")
set(COGITOR_SPIFFS_DIR "" CACHE PATH
    "SPIFFS source directory containing spiffs_nucleus.c (required with COGITOR_FS_SPIFFS=ON)")
set(COGITOR_NETBRIDGE_DIR "" CACHE PATH
    "netbridge repository root (required with COGITOR_NETBRIDGE_STM32=ON)")
set(COGITOR_MBEDTLS_INCLUDE_DIRS "" CACHE STRING
    "Semicolon-separated mbedTLS include dirs (required with COGITOR_ENABLE_DTLS=ON)")
set(COGITOR_MBEDTLS_LIBRARIES "" CACHE STRING
    "mbedTLS libraries/targets to link when DTLS support is enabled")

# ---- Memory budget configuration: single source of truth ----------------
set(COGITOR_LOOP_MAX_TIMERS 8 CACHE STRING "Max active Loop timers")
set(COGITOR_LOOP_MAX_POSTS 16 CACHE STRING "Loop post ring capacity")
set(COGITOR_LOOP_MAX_LISTENERS 8 CACHE STRING "Loop event listeners")
set(COGITOR_JSON_MAX_DEPTH 8 CACHE STRING "Max JSON nesting depth")
set(COGITOR_APP_MAX_SERVICES 12 CACHE STRING "Max services in ServiceManager")
set(COGITOR_MQTT_RX_BUF 1024 CACHE STRING "MQTT RX buffer bytes")
set(COGITOR_MQTT_TX_BUF 1536 CACHE STRING "MQTT TX control packet buffer bytes")
set(COGITOR_MQTT_TOPIC_MAX 128 CACHE STRING "MQTT topic max bytes")
set(COGITOR_MQTT_MAX_SUBS 8 CACHE STRING "MQTT subscription filters max")
set(COGITOR_IOT_MAX_RPC 16 CACHE STRING "Max registered RPC methods")
set(COGITOR_IOT_RPC_METHOD_MAX 32 CACHE STRING "RPC method name max")
set(COGITOR_IOT_RPC_PARAMS_MAX 256 CACHE STRING "RPC params JSON max")
set(COGITOR_IOT_RESP_BUF 512 CACHE STRING "RPC response buffer bytes")
set(COGITOR_IOT_JSON_BUF 1024 CACHE STRING "Session uplink JSON buffer bytes")
set(COGITOR_IOT_ID_MAX 64 CACHE STRING "Request/response id max bytes")
set(COGITOR_COAP_PACKET_MAX 640 CACHE STRING "CoAP UDP datagram buffer bytes")
set(COGITOR_COAP_PAYLOAD_MAX 512 CACHE STRING "CoAP outbound request payload bytes")
set(COGITOR_COAP_MAX_PENDING 24 CACHE STRING "CoAP in-flight requests max")
set(COGITOR_COAP_MAX_OBSERVES 8 CACHE STRING "CoAP active observes max")
set(COGITOR_COAP_PATH_MAX 64 CACHE STRING "CoAP Uri-Path max bytes")
set(COGITOR_COAP_QUERY_MAX 256 CACHE STRING "CoAP Uri-Query max bytes")
set(COGITOR_COAP_BLOCKWISE_MAX 1024 CACHE STRING "CoAP assembled Block2 response max bytes")
set(COGITOR_MOTOR_MAX_MOTORS 4 CACHE STRING "Max motors registered in MotorService")
set(COGITOR_MOTOR_ID_MAX 16 CACHE STRING "Motor id max bytes including terminator")
set(COGITOR_FS_PATH_MAX 128 CACHE STRING "Filesystem path max bytes including terminator")
set(COGITOR_FS_MAX_OPEN_FILES 4 CACHE STRING "Max open files per filesystem volume")
set(COGITOR_HTTP_HOST_MAX 128 CACHE STRING "HTTP Host header/client host max bytes")
set(COGITOR_HTTP_METHOD_MAX 16 CACHE STRING "HTTP custom method max bytes")
set(COGITOR_HTTP_MAX_TARGET 256 CACHE STRING "HTTP request target max bytes")
set(COGITOR_HTTP_MAX_REASON 64 CACHE STRING "HTTP status reason phrase max bytes")
set(COGITOR_HTTP_MAX_LINE 512 CACHE STRING "HTTP start/header line max bytes")
set(COGITOR_HTTP_MAX_HEADERS 16 CACHE STRING "HTTP max headers per message")
set(COGITOR_HTTP_MAX_HEADER_BYTES 1024 CACHE STRING "HTTP raw header block max bytes")
set(COGITOR_HTTP_MAX_CHUNK_LINE 64 CACHE STRING "HTTP chunk-size line max bytes")
set(COGITOR_HTTP_RX_BUF 256 CACHE STRING "HTTP connection receive buffer bytes")
set(COGITOR_HTTP_MAX_ROUTES 8 CACHE STRING "HTTP server routes max")
set(COGITOR_OTA_VERSION_MAX 32 CACHE STRING "OTA manifest version max bytes")
set(COGITOR_OTA_MODULE_MAX 16 CACHE STRING "OTA module name max bytes")
set(COGITOR_OTA_URL_MAX 512 CACHE STRING "OTA firmware URL max bytes")
set(COGITOR_OTA_SHA256_MAX 64 CACHE STRING "OTA SHA-256 hex digest max bytes")
set(COGITOR_WS_MAX_MESSAGE 1024 CACHE STRING "WebSocket assembled message max bytes")
set(COGITOR_WS_CLOSE_REASON_MAX 123 CACHE STRING "WebSocket close reason max bytes (<=123)")
set(COGITOR_SSE_LINE_MAX 768 CACHE STRING "SSE input line max bytes")
set(COGITOR_SSE_EVENT_MAX 64 CACHE STRING "SSE event type max bytes")
set(COGITOR_SSE_DATA_MAX 512 CACHE STRING "SSE event data max bytes")
set(COGITOR_SSE_ID_MAX 128 CACHE STRING "SSE event id max bytes")

if(COGITOR_FS_LITTLEFS OR COGITOR_FS_SPIFFS)
    enable_language(C)
endif()

file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/generated/cogitor/core")
configure_file(cmake/cogitor_config.hpp.in
               "${CMAKE_CURRENT_BINARY_DIR}/generated/cogitor/core/config_generated.hpp"
               @ONLY)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    set(COGITOR_WARN_FLAGS -Wall -Wextra -Wpedantic)
    set(COGITOR_EMBEDDED_FLAGS -fno-exceptions -fno-rtti -fno-threadsafe-statics)
elseif(MSVC)
    set(COGITOR_WARN_FLAGS /W4)
    set(COGITOR_EMBEDDED_FLAGS /EHs-c- /GR-)
endif()

function(cogitor_configure_target target)
    target_compile_features(${target} PUBLIC cxx_std_20)
    target_compile_options(${target} PRIVATE ${COGITOR_WARN_FLAGS})
endfunction()

# ---- core ---------------------------------------------------------------
add_library(cogitor_core STATIC
    src/core/loop.cpp
    src/core/json.cpp
    src/core/sha256.cpp)
add_library(cogitor::core ALIAS cogitor_core)
target_include_directories(cogitor_core PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/generated>)
target_compile_options(cogitor_core PRIVATE ${COGITOR_EMBEDDED_FLAGS})
cogitor_configure_target(cogitor_core)

# ---- contract-only layers (implementations land incrementally) ----------
add_library(cogitor_hal INTERFACE)
add_library(cogitor::hal ALIAS cogitor_hal)
target_include_directories(cogitor_hal INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(cogitor_hal INTERFACE cogitor::core)

add_library(cogitor_mqtt STATIC
    src/proto/mqtt/client.cpp)
add_library(cogitor::mqtt ALIAS cogitor_mqtt)
target_link_libraries(cogitor_mqtt PUBLIC cogitor::hal)
target_compile_options(cogitor_mqtt PRIVATE ${COGITOR_EMBEDDED_FLAGS})
cogitor_configure_target(cogitor_mqtt)

add_library(cogitor_coap STATIC
    src/proto/coap/codec.cpp
    src/proto/coap/client.cpp)
add_library(cogitor::coap ALIAS cogitor_coap)
target_link_libraries(cogitor_coap PUBLIC cogitor::hal)
target_compile_options(cogitor_coap PRIVATE ${COGITOR_EMBEDDED_FLAGS})
cogitor_configure_target(cogitor_coap)

add_library(cogitor_iot STATIC
    src/iot/coap_transport.cpp
    src/iot/mqtt_transport.cpp
    src/iot/session.cpp)
add_library(cogitor::iot ALIAS cogitor_iot)
target_link_libraries(cogitor_iot PUBLIC cogitor::hal cogitor::mqtt cogitor::coap)
target_compile_options(cogitor_iot PRIVATE ${COGITOR_EMBEDDED_FLAGS})
cogitor_configure_target(cogitor_iot)

add_library(cogitor_motor STATIC
    src/motor/pid.cpp
    src/motor/velocity_ramp.cpp
    src/motor/dc_motor.cpp
    src/motor/stepper_motor.cpp
    src/motor/servo_motor.cpp)
add_library(cogitor::motor ALIAS cogitor_motor)
target_link_libraries(cogitor_motor PUBLIC cogitor::hal)
target_compile_options(cogitor_motor PRIVATE ${COGITOR_EMBEDDED_FLAGS})
cogitor_configure_target(cogitor_motor)

# ---- optional compatibility adapters (outside the core SDK) --------------
if(COGITOR_ADAPTER_ALICLOUD)
    add_library(cogitor_adapter_alicloud STATIC
        src/adapters/alicloud.cpp)
    add_library(cogitor::adapter_alicloud ALIAS cogitor_adapter_alicloud)
    target_link_libraries(cogitor_adapter_alicloud PUBLIC cogitor::iot)
    target_compile_options(cogitor_adapter_alicloud PRIVATE ${COGITOR_EMBEDDED_FLAGS})
    cogitor_configure_target(cogitor_adapter_alicloud)
endif()

if(COGITOR_ADAPTER_THINGSBOARD)
    add_library(cogitor_adapter_thingsboard STATIC
        src/adapters/thingsboard.cpp)
    add_library(cogitor::adapter_thingsboard ALIAS cogitor_adapter_thingsboard)
    target_link_libraries(cogitor_adapter_thingsboard PUBLIC cogitor::iot)
    target_compile_options(cogitor_adapter_thingsboard PRIVATE ${COGITOR_EMBEDDED_FLAGS})
    cogitor_configure_target(cogitor_adapter_thingsboard)
endif()

# ---- optional extras (outside the core SDK) ------------------------------
if(COGITOR_EXTRA_HTTP)
    add_library(cogitor_http STATIC
        src/http/headers.cpp
        src/http/connection.cpp
        src/http/message.cpp
        src/http/client.cpp
        src/http/server.cpp)
    add_library(cogitor::http ALIAS cogitor_http)
    target_link_libraries(cogitor_http PUBLIC cogitor::hal)
    target_compile_options(cogitor_http PRIVATE ${COGITOR_EMBEDDED_FLAGS})
    cogitor_configure_target(cogitor_http)
endif()

if(COGITOR_EXTRA_OTA)
    set(_cogitor_ota_srcs
        src/ota/manifest.cpp
        src/ota/target.cpp
        src/ota/updater.cpp)
    if(COGITOR_EXTRA_HTTP)
        list(APPEND _cogitor_ota_srcs src/ota/http_downloader.cpp)
    endif()
    add_library(cogitor_ota STATIC ${_cogitor_ota_srcs})
    add_library(cogitor::ota ALIAS cogitor_ota)
    target_link_libraries(cogitor_ota PUBLIC cogitor::hal)
    if(COGITOR_EXTRA_HTTP)
        target_link_libraries(cogitor_ota PUBLIC cogitor::http)
        target_compile_definitions(cogitor_ota PUBLIC COGITOR_OTA_HAVE_HTTP=1)
    endif()
    target_compile_options(cogitor_ota PRIVATE ${COGITOR_EMBEDDED_FLAGS})
    cogitor_configure_target(cogitor_ota)
endif()

if(COGITOR_EXTRA_WS)
    if(NOT COGITOR_EXTRA_HTTP)
        message(FATAL_ERROR "COGITOR_EXTRA_WS requires COGITOR_EXTRA_HTTP=ON")
    endif()
    add_library(cogitor_ws STATIC
        src/ws/base64.cpp
        src/ws/sha1.cpp
        src/ws/utf8.cpp
        src/ws/authority.cpp
        src/ws/handshake.cpp
        src/ws/connection.cpp
        src/ws/client.cpp
        src/ws/server.cpp
        src/sse/parser.cpp
        src/sse/writer.cpp
        src/sse/client.cpp)
    add_library(cogitor::ws ALIAS cogitor_ws)
    target_link_libraries(cogitor_ws PUBLIC cogitor::http)
    target_compile_options(cogitor_ws PRIVATE ${COGITOR_EMBEDDED_FLAGS})
    cogitor_configure_target(cogitor_ws)
endif()

add_library(cogitor_app STATIC
    src/app/iot_service.cpp
    src/app/motor_service.cpp)
add_library(cogitor::app ALIAS cogitor_app)
target_link_libraries(cogitor_app PUBLIC cogitor::iot cogitor::motor)
target_compile_options(cogitor_app PRIVATE ${COGITOR_EMBEDDED_FLAGS})
cogitor_configure_target(cogitor_app)

# ---- filesystem and storage ------------------------------------------------
add_library(cogitor_fs STATIC
    src/fs/sd_card.cpp)
add_library(cogitor::fs ALIAS cogitor_fs)
target_link_libraries(cogitor_fs PUBLIC cogitor::hal)
target_compile_options(cogitor_fs PRIVATE ${COGITOR_EMBEDDED_FLAGS})
cogitor_configure_target(cogitor_fs)

if(COGITOR_FS_LITTLEFS)
    if(NOT COGITOR_LITTLEFS_DIR OR NOT EXISTS "${COGITOR_LITTLEFS_DIR}/lfs.c" OR NOT EXISTS "${COGITOR_LITTLEFS_DIR}/lfs_util.c")
        message(FATAL_ERROR "COGITOR_LITTLEFS_DIR must point to the upstream littlefs directory containing lfs.c and lfs_util.c")
    endif()
    add_library(cogitor_littlefs STATIC
        "${COGITOR_LITTLEFS_DIR}/lfs.c"
        "${COGITOR_LITTLEFS_DIR}/lfs_util.c")
    target_include_directories(cogitor_littlefs PUBLIC "${COGITOR_LITTLEFS_DIR}")
    target_compile_definitions(cogitor_littlefs PUBLIC
        LFS_NO_MALLOC LFS_NO_ASSERT LFS_NO_DEBUG LFS_NO_WARN LFS_NO_ERROR)
    set_target_properties(cogitor_littlefs PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
    target_link_libraries(cogitor_fs PUBLIC cogitor_littlefs)
    target_compile_definitions(cogitor_fs PUBLIC COGITOR_FS_HAVE_LITTLEFS=1)
    target_sources(cogitor_fs PRIVATE src/fs/littlefs_volume.cpp)
endif()

if(COGITOR_FS_SPIFFS)
    if(NOT COGITOR_SPIFFS_DIR OR NOT EXISTS "${COGITOR_SPIFFS_DIR}/spiffs_nucleus.c")
        message(FATAL_ERROR "COGITOR_SPIFFS_DIR must point to the upstream SPIFFS src directory containing spiffs_nucleus.c")
    endif()
    add_library(cogitor_spiffs STATIC
        "${COGITOR_SPIFFS_DIR}/spiffs_cache.c"
        "${COGITOR_SPIFFS_DIR}/spiffs_check.c"
        "${COGITOR_SPIFFS_DIR}/spiffs_gc.c"
        "${COGITOR_SPIFFS_DIR}/spiffs_hydrogen.c"
        "${COGITOR_SPIFFS_DIR}/spiffs_nucleus.c")
    target_include_directories(cogitor_spiffs PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/src/fs/spiffs_config"
        "${COGITOR_SPIFFS_DIR}")
    set_target_properties(cogitor_spiffs PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
    target_link_libraries(cogitor_fs PUBLIC cogitor_spiffs)
    target_compile_definitions(cogitor_fs PUBLIC COGITOR_FS_HAVE_SPIFFS=1)
    target_sources(cogitor_fs PRIVATE src/fs/spiffs_volume.cpp)
endif()

# ---- ports --------------------------------------------------------------
if(COGITOR_PORT_HOST)
    add_subdirectory(ports/host)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_subdirectory(ports/linux)
endif()
if(COGITOR_PORT_STM32)
    add_subdirectory(ports/stm32)
endif()
if(COGITOR_NETBRIDGE_STM32)
    add_subdirectory(integrations/netbridge/stm32)
endif()

if(COGITOR_BUILD_TESTS AND COGITOR_PORT_HOST)
    enable_testing()
    add_subdirectory(tests)
endif()
