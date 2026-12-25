cmake_minimum_required(VERSION 3.20)
project(cogitor-iot-sdk LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(COGITOR_BUILD_TESTS "Build host tests" ON)
option(COGITOR_PORT_HOST "Build the desktop host HAL port" ON)
option(COGITOR_PORT_STM32 "Build the STM32 HAL port (bare-metal or FreeRTOS)" OFF)

# ---- Memory budget configuration: single source of truth ----------------
set(COGITOR_LOOP_MAX_TIMERS 8 CACHE STRING "Max active Loop timers")
set(COGITOR_LOOP_MAX_POSTS 16 CACHE STRING "Loop post ring capacity")
set(COGITOR_LOOP_MAX_LISTENERS 8 CACHE STRING "Loop event listeners")
set(COGITOR_JSON_MAX_DEPTH 8 CACHE STRING "Max JSON nesting depth")
set(COGITOR_APP_MAX_SERVICES 12 CACHE STRING "Max services in ServiceManager")
set(COGITOR_MQTT_RX_BUF 1024 CACHE STRING "MQTT RX buffer bytes")
set(COGITOR_MQTT_TOPIC_MAX 128 CACHE STRING "MQTT topic max bytes")
set(COGITOR_MQTT_MAX_SUBS 8 CACHE STRING "MQTT subscription filters max")
set(COGITOR_IOT_MAX_RPC 16 CACHE STRING "Max registered RPC methods")
set(COGITOR_IOT_RPC_METHOD_MAX 32 CACHE STRING "RPC method name max")
set(COGITOR_IOT_RPC_PARAMS_MAX 256 CACHE STRING "RPC params JSON max")
set(COGITOR_IOT_RESP_BUF 512 CACHE STRING "RPC response buffer bytes")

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
    src/core/json.cpp)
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

add_library(cogitor_mqtt INTERFACE)
add_library(cogitor::mqtt ALIAS cogitor_mqtt)
target_link_libraries(cogitor_mqtt INTERFACE cogitor::hal)

add_library(cogitor_iot INTERFACE)
add_library(cogitor::iot ALIAS cogitor_iot)
target_link_libraries(cogitor_iot INTERFACE cogitor::hal cogitor::mqtt)

add_library(cogitor_app INTERFACE)
add_library(cogitor::app ALIAS cogitor_app)
target_link_libraries(cogitor_app INTERFACE cogitor::iot)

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

if(COGITOR_BUILD_TESTS AND COGITOR_PORT_HOST)
    enable_testing()
    add_subdirectory(tests)
endif()
