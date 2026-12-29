cmake_minimum_required(VERSION 3.16)

set(COGITOR_SDK_DIR "${CMAKE_CURRENT_LIST_DIR}/../.." CACHE PATH
    "Path to the cogitor-iot-sdk repository root")

set(EXTRA_COMPONENT_DIRS "${COGITOR_SDK_DIR}/components")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(cogitor_iot_garland VERSION 1.4.5)

# GarlandApp hands OtaService an ota::HttpDownloader, and cogitor-ota compiles that
# source only under CONFIG_COGITOR_EXTRA_HTTP, so without the extra the failure surfaces
# in the linker as an undefined reference. The check sits here and not in main/: the
# component-requirements pass includes main/CMakeLists.txt before any CONFIG_ value
# exists, which would reject every profile.
if(NOT CONFIG_COGITOR_EXTRA_HTTP)
    message(FATAL_ERROR
        "The garland example needs CONFIG_COGITOR_EXTRA_HTTP=y: its OTA channel runs on "
        "ota::HttpDownloader, which cogitor-ota builds only with the HTTP extra.")
endif()
