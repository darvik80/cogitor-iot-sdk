cmake_minimum_required(VERSION 3.16)

set(COGITOR_SDK_DIR "${CMAKE_CURRENT_LIST_DIR}/../.." CACHE PATH
    "Path to the cogitor-iot-sdk repository root")

set(EXTRA_COMPONENT_DIRS "${COGITOR_SDK_DIR}/ports/esp32/components")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(cogitor_iot_garland VERSION 1.0.0)
