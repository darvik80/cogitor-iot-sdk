cmake_minimum_required(VERSION 3.16)

set(COGITOR_SDK_DIR "${CMAKE_CURRENT_LIST_DIR}/../../.." CACHE PATH
    "Path to the cogitor-iot-sdk repository root")
set(COGITOR_NETBRIDGE_DIR "" CACHE PATH
    "Path to the netbridge repository root")
if(NOT COGITOR_NETBRIDGE_DIR)
    message(FATAL_ERROR "Set COGITOR_NETBRIDGE_DIR to the netbridge repository root")
endif()

set(EXTRA_COMPONENT_DIRS
    "${COGITOR_SDK_DIR}/ports/esp32/components"
    "${COGITOR_SDK_DIR}/integrations/netbridge/esp32"
    "${COGITOR_NETBRIDGE_DIR}/hosts/esp32")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(cogitor_netbridge_esp32_example VERSION 1.0.0)
