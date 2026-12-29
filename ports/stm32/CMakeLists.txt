set(COGITOR_STM32_MCU "H743" CACHE STRING "STM32 family to build: H743 or F407")
set(COGITOR_STM32_CMSIS_INCLUDE_DIRS "" CACHE STRING
    "Semicolon-separated include dirs providing the CMSIS device header (stm32h743xx.h / stm32f4xx.h)")
option(COGITOR_STM32_PSRAM_BSS
    "Attribute COGITOR_PSRAM_BSS to a '.psram' linker section (app maps and zeroes it)" OFF)
option(COGITOR_STM32_FREERTOS "Use FreeRTOS kernel ticks/notifications for Loop hooks" OFF)
set(COGITOR_FREERTOS_INCLUDE_DIRS "" CACHE STRING
    "FreeRTOS include dirs: kernel include plus portable/<port> (required with COGITOR_STM32_FREERTOS=ON)")
option(COGITOR_STM32_LWIP_SOCKETS "Compile lwIP socket TcpStream/UdpDatagram and net_up/net_ip" OFF)
set(COGITOR_STM32_LWIP_INCLUDE_DIRS "" CACHE STRING
    "lwIP include dirs (core include, arch, lwipopts.h) required with COGITOR_STM32_LWIP_SOCKETS=ON")
option(COGITOR_STM32_DTLS "Compile mbedTLS PSK DTLS datagram for STM32" OFF)
option(COGITOR_STM32_TLS "Compile mbedTLS TLS 1.2 client stream for STM32" OFF)
set(COGITOR_MBEDTLS_INCLUDE_DIRS "" CACHE STRING
    "Semicolon-separated mbedTLS include dirs required with COGITOR_STM32_DTLS/TLS=ON")
set(COGITOR_MBEDTLS_LIBRARIES "" CACHE STRING
    "mbedTLS libraries/targets linked by the STM32 port when COGITOR_STM32_DTLS/TLS=ON")

if(NOT COGITOR_STM32_CMSIS_INCLUDE_DIRS)
    message(FATAL_ERROR "COGITOR_STM32_CMSIS_INCLUDE_DIRS is required for ports/stm32")
endif()

set(_cogitor_stm32_sources
    src/loop_hooks.cpp
    src/system.cpp
    src/mem.cpp
    src/gpio.cpp
    src/uart.cpp
    src/spi.cpp
    src/i2c.cpp
    src/pwm.cpp
    src/encoder.cpp
    src/sdio.cpp)

if(COGITOR_STM32_LWIP_SOCKETS)
    if(NOT COGITOR_STM32_LWIP_INCLUDE_DIRS)
        message(FATAL_ERROR "COGITOR_STM32_LWIP_INCLUDE_DIRS is required with COGITOR_STM32_LWIP_SOCKETS=ON")
    endif()
    list(APPEND _cogitor_stm32_sources src/lwip_net.cpp src/lwip_stream.cpp src/lwip_datagram.cpp)
else()
    list(APPEND _cogitor_stm32_sources src/net_stub.cpp)
endif()

if(COGITOR_STM32_DTLS)
    if(NOT COGITOR_MBEDTLS_INCLUDE_DIRS)
        message(FATAL_ERROR "COGITOR_MBEDTLS_INCLUDE_DIRS is required with COGITOR_STM32_DTLS=ON")
    endif()
    list(APPEND _cogitor_stm32_sources ${CMAKE_SOURCE_DIR}/ports/esp32/components/cogitor-esp32/src/mbedtls_dtls.cpp)
endif()

if(COGITOR_STM32_TLS)
    if(NOT COGITOR_MBEDTLS_INCLUDE_DIRS)
        message(FATAL_ERROR "COGITOR_MBEDTLS_INCLUDE_DIRS is required with COGITOR_STM32_TLS=ON")
    endif()
    list(APPEND _cogitor_stm32_sources ${CMAKE_CURRENT_SOURCE_DIR}/../common/mbedtls_tls.cpp)
endif()

add_library(cogitor_port_stm32 STATIC ${_cogitor_stm32_sources})
add_library(cogitor::port_stm32 ALIAS cogitor_port_stm32)
target_include_directories(cogitor_port_stm32 PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_link_libraries(cogitor_port_stm32 PUBLIC cogitor::hal)
target_compile_options(cogitor_port_stm32 PRIVATE ${COGITOR_EMBEDDED_FLAGS})
target_include_directories(cogitor_port_stm32 SYSTEM PRIVATE ${COGITOR_STM32_CMSIS_INCLUDE_DIRS})

if(COGITOR_STM32_MCU STREQUAL "H743")
    target_compile_definitions(cogitor_port_stm32 PRIVATE STM32H743xx)
elseif(COGITOR_STM32_MCU STREQUAL "F407")
    # STM32F4XX for the family-level vendor header, STM32F407xx for the
    # per-device headers shipped by ST's cmsis_device_f4 package.
    target_compile_definitions(cogitor_port_stm32 PRIVATE STM32F4XX STM32F407xx)
else()
    message(FATAL_ERROR "Unsupported COGITOR_STM32_MCU='${COGITOR_STM32_MCU}' (expected H743 or F407)")
endif()

if(COGITOR_STM32_PSRAM_BSS)
    # INTERFACE on the HAL contract so COGITOR_PSRAM_BSS expands for every
    # translation unit (libraries and application) that includes hal/mem.hpp.
    target_compile_definitions(cogitor_hal INTERFACE COGITOR_STM32_PSRAM_BSS=1)
endif()

if(COGITOR_STM32_FREERTOS)
    if(NOT COGITOR_FREERTOS_INCLUDE_DIRS)
        message(FATAL_ERROR "COGITOR_FREERTOS_INCLUDE_DIRS is required with COGITOR_STM32_FREERTOS=ON")
    endif()
    target_compile_definitions(cogitor_port_stm32 PRIVATE COGITOR_STM32_USE_FREERTOS=1)
    target_include_directories(cogitor_port_stm32 SYSTEM PRIVATE ${COGITOR_FREERTOS_INCLUDE_DIRS})
endif()

if(COGITOR_STM32_LWIP_SOCKETS)
    target_include_directories(cogitor_port_stm32 SYSTEM PRIVATE ${COGITOR_STM32_LWIP_INCLUDE_DIRS})
endif()

if(COGITOR_STM32_DTLS OR COGITOR_STM32_TLS)
    target_include_directories(cogitor_port_stm32 SYSTEM PRIVATE ${COGITOR_MBEDTLS_INCLUDE_DIRS})
    if(COGITOR_MBEDTLS_LIBRARIES)
        target_link_libraries(cogitor_port_stm32 PUBLIC ${COGITOR_MBEDTLS_LIBRARIES})
    endif()
endif()

cogitor_configure_target(cogitor_port_stm32)
