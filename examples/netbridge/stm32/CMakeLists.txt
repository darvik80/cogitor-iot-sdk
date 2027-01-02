# STM32H743 netbridge example: a standalone project, exactly like a product
# firmware would be. It configures the SDK with add_subdirectory(), so every
# COGITOR_* knob below is one a real application sets the same way.
#
# The three third-party trees are passed in by path rather than fetched: the
# example is meant to build against the same sources the SDK was developed and
# hardware-tested with, and a silently downloaded TLS library is not a thing an
# embedded build should do on its own.
#
#   cmake -S examples/netbridge/stm32 -B build/stm32-netbridge \
#     -DCOGITOR_FREERTOS_DIR=.../FreeRTOS-Kernel \
#     -DCOGITOR_LWIP_DIR=.../lwip \
#     -DCOGITOR_MBEDTLS_DIR=.../mbedtls \
#     -DCOGITOR_STM32_CMSIS_INCLUDE_DIRS=".../cmsis/h7;.../cmsis"
#   cmake --build build/stm32-netbridge

cmake_minimum_required(VERSION 3.21)

set(COGITOR_SDK_DIR "${CMAKE_CURRENT_LIST_DIR}/../../.." CACHE PATH
    "cogitor-iot-sdk repository root")
if(NOT EXISTS "${COGITOR_SDK_DIR}/CMakeLists.txt")
    message(FATAL_ERROR
        "COGITOR_SDK_DIR='${COGITOR_SDK_DIR}' has no CMakeLists.txt - point it at the "
        "cogitor-iot-sdk repository root")
endif()

# The port must know the family before the toolchain picks the FPU flags, and the
# linker script, startup file and CMSIS device macro below are H743-specific.
set(COGITOR_STM32_MCU "H743" CACHE STRING "STM32 family this example builds for")
if(NOT COGITOR_STM32_MCU STREQUAL "H743")
    message(FATAL_ERROR
        "this example is written for the STM32H743 (board/STM32H743VI.ld, "
        "board/startup_h743.c). Port the board layer before changing COGITOR_STM32_MCU.")
endif()

if(NOT CMAKE_TOOLCHAIN_FILE)
    set(CMAKE_TOOLCHAIN_FILE "${COGITOR_SDK_DIR}/ports/stm32/cmake/arm-none-eabi.cmake"
        CACHE FILEPATH "Cross toolchain")
endif()

# ---- what the SDK has to compile ----------------------------------------
set(COGITOR_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(COGITOR_PORT_HOST OFF CACHE BOOL "" FORCE)
set(COGITOR_PORT_STM32 ON CACHE BOOL "" FORCE)
set(COGITOR_STM32_FREERTOS ON CACHE BOOL "" FORCE)
set(COGITOR_STM32_LWIP_SOCKETS ON CACHE BOOL "" FORCE)
set(COGITOR_STM32_TLS ON CACHE BOOL "" FORCE)
set(COGITOR_NETBRIDGE_STM32 ON CACHE BOOL "" FORCE)
set(COGITOR_EXTRA_HTTP ON CACHE BOOL "" FORCE)

project(cogitor_netbridge_stm32_example VERSION 1.0.0 LANGUAGES C CXX ASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# ---- third-party trees ---------------------------------------------------
set(COGITOR_FREERTOS_DIR "" CACHE PATH
    "FreeRTOS-Kernel root (directory containing tasks.c and portable/GCC/ARM_CM4F)")
set(COGITOR_LWIP_DIR "" CACHE PATH
    "lwIP root (directory containing src/include/lwip and contrib/ports/freertos)")
set(COGITOR_MBEDTLS_DIR "" CACHE PATH
    "mbedTLS root (3.6 series; directory containing include/mbedtls and library)")
set(COGITOR_STM32_CMSIS_INCLUDE_DIRS "" CACHE STRING
    "Semicolon-separated dirs providing core_cm7.h and stm32h743xx.h")
set(COGITOR_NETBRIDGE_DIR "" CACHE PATH
    "netbridge repository root (hosts/stm32/net/net_link.cpp)")

set(_missing "")
foreach(_dep IN ITEMS COGITOR_FREERTOS_DIR COGITOR_LWIP_DIR COGITOR_MBEDTLS_DIR
                     COGITOR_STM32_CMSIS_INCLUDE_DIRS COGITOR_NETBRIDGE_DIR)
    if(NOT ${_dep})
        list(APPEND _missing ${_dep})
    endif()
endforeach()
if(_missing)
    message(FATAL_ERROR
        "Required cache variables are empty: ${_missing}\n"
        "Configure with -D<VAR>=<path> for each (see the header of this file), or let the "
        "SDK's provisioner bring the pinned trees:\n"
        "  sh ${COGITOR_SDK_DIR}/tools/ci/deps.sh ensure example\n"
        "  -D<VAR>=\"$(sh ${COGITOR_SDK_DIR}/tools/ci/deps.sh path <id>)\"")
endif()

set(_freertos_port "${COGITOR_FREERTOS_DIR}/portable/GCC/ARM_CM4F")
foreach(_probe IN ITEMS
        "${COGITOR_FREERTOS_DIR}/tasks.c"
        "${_freertos_port}/port.c"
        "${COGITOR_LWIP_DIR}/src/include/lwip/opt.h"
        "${COGITOR_LWIP_DIR}/contrib/ports/freertos/sys_arch.c"
        "${COGITOR_MBEDTLS_DIR}/library/ssl_tls12_client.c"
        "${COGITOR_NETBRIDGE_DIR}/hosts/stm32/net/net_link.cpp")
    if(NOT EXISTS "${_probe}")
        message(FATAL_ERROR "dependency tree incomplete: ${_probe} not found")
    endif()
endforeach()

# board/ is an include root: FreeRTOS.h, lwIP's arch/cc.h and mbedTLS's config
# header are all found by name, so it must come first wherever those are
# included - otherwise contrib/ports/freertos/include/arch/cc.h quietly wins.
set(_board_include "${CMAKE_CURRENT_SOURCE_DIR}/board")

# ---- FreeRTOS kernel -----------------------------------------------------
# V11 without timers: this kernel copy ships no timers.c, and lwIP's sys_arch.c
# only needs delay, suspend, recursive mutexes and semaphores (see
# board/FreeRTOSConfig.h). The ISR names are bound by macros in that same file,
# because port.c defines them naked and a C wrapper would depend on tail calls.
add_library(cogitor_example_freertos STATIC
    "${COGITOR_FREERTOS_DIR}/tasks.c"
    "${COGITOR_FREERTOS_DIR}/queue.c"
    "${COGITOR_FREERTOS_DIR}/list.c"
    "${COGITOR_FREERTOS_DIR}/portable/MemMang/heap_4.c"
    "${_freertos_port}/port.c")
target_include_directories(cogitor_example_freertos SYSTEM PUBLIC
    "${_board_include}"
    "${COGITOR_FREERTOS_DIR}/include"
    "${_freertos_port}")
target_compile_options(cogitor_example_freertos PRIVATE
    -ffunction-sections -fdata-sections)

# ---- lwIP 2.2, NO_SYS=0 --------------------------------------------------
# The socket API and netconn layer are what both the SDK port (hal::stm32::
# TcpStream) and this example's listener use, so contrib's FreeRTOS sys_arch.c
# is required; appcore's NO_SYS=1 list would link but never answer select().
file(GLOB _cogitor_lwip_api "${COGITOR_LWIP_DIR}/src/api/*.c")
add_library(cogitor_example_lwip STATIC
    "${COGITOR_LWIP_DIR}/src/core/init.c"
    "${COGITOR_LWIP_DIR}/src/core/def.c"
    "${COGITOR_LWIP_DIR}/src/core/dns.c"
    "${COGITOR_LWIP_DIR}/src/core/inet_chksum.c"
    "${COGITOR_LWIP_DIR}/src/core/ip.c"
    "${COGITOR_LWIP_DIR}/src/core/mem.c"
    "${COGITOR_LWIP_DIR}/src/core/memp.c"
    "${COGITOR_LWIP_DIR}/src/core/netif.c"
    "${COGITOR_LWIP_DIR}/src/core/pbuf.c"
    "${COGITOR_LWIP_DIR}/src/core/raw.c"
    "${COGITOR_LWIP_DIR}/src/core/stats.c"
    "${COGITOR_LWIP_DIR}/src/core/sys.c"
    "${COGITOR_LWIP_DIR}/src/core/tcp.c"
    "${COGITOR_LWIP_DIR}/src/core/tcp_in.c"
    "${COGITOR_LWIP_DIR}/src/core/tcp_out.c"
    "${COGITOR_LWIP_DIR}/src/core/timeouts.c"
    "${COGITOR_LWIP_DIR}/src/core/udp.c"
    "${COGITOR_LWIP_DIR}/src/core/ipv4/dhcp.c"
    "${COGITOR_LWIP_DIR}/src/core/ipv4/etharp.c"
    "${COGITOR_LWIP_DIR}/src/core/ipv4/icmp.c"
    "${COGITOR_LWIP_DIR}/src/core/ipv4/ip4.c"
    "${COGITOR_LWIP_DIR}/src/core/ipv4/ip4_addr.c"
    "${COGITOR_LWIP_DIR}/src/netif/ethernet.c"
    ${_cogitor_lwip_api}
    "${COGITOR_LWIP_DIR}/contrib/ports/freertos/sys_arch.c")
target_include_directories(cogitor_example_lwip SYSTEM PUBLIC
    "${_board_include}"
    "${COGITOR_LWIP_DIR}/src/include"
    "${COGITOR_LWIP_DIR}/contrib/ports/freertos/include")
target_link_libraries(cogitor_example_lwip PUBLIC cogitor_example_freertos)
# lwIP's own comments trip -Wunused-parameter more than this project's code does;
# the SDK keeps third-party warnings off the same way appcore does.
target_compile_options(cogitor_example_lwip PRIVATE
    -w -ffunction-sections -fdata-sections)

# ---- mbedTLS 3.6, TLS 1.2 client only ------------------------------------
# Only the sources board/cogitor_mbedtls_config.h actually enables are compiled: adding
# the whole library would pull RSA, PKCS#5, CMAC and the PSA layer into a 1.9 MiB
# image for no benefit. X.509 + ECP are here because server verification is the
# point of the example.
add_library(cogitor_example_mbedtls STATIC
    "${COGITOR_MBEDTLS_DIR}/library/aes.c"
    "${COGITOR_MBEDTLS_DIR}/library/asn1parse.c"
    "${COGITOR_MBEDTLS_DIR}/library/asn1write.c"
    "${COGITOR_MBEDTLS_DIR}/library/base64.c"
    "${COGITOR_MBEDTLS_DIR}/library/bignum.c"
    "${COGITOR_MBEDTLS_DIR}/library/bignum_core.c"
    "${COGITOR_MBEDTLS_DIR}/library/bignum_mod.c"
    "${COGITOR_MBEDTLS_DIR}/library/bignum_mod_raw.c"
    "${COGITOR_MBEDTLS_DIR}/library/ccm.c"
    "${COGITOR_MBEDTLS_DIR}/library/cipher.c"
    "${COGITOR_MBEDTLS_DIR}/library/cipher_wrap.c"
    "${COGITOR_MBEDTLS_DIR}/library/constant_time.c"
    "${COGITOR_MBEDTLS_DIR}/library/ctr_drbg.c"
    "${COGITOR_MBEDTLS_DIR}/library/ecdh.c"
    "${COGITOR_MBEDTLS_DIR}/library/ecdsa.c"
    "${COGITOR_MBEDTLS_DIR}/library/ecp.c"
    "${COGITOR_MBEDTLS_DIR}/library/ecp_curves.c"
    "${COGITOR_MBEDTLS_DIR}/library/entropy.c"
    "${COGITOR_MBEDTLS_DIR}/library/entropy_poll.c"
    "${COGITOR_MBEDTLS_DIR}/library/error.c"
    "${COGITOR_MBEDTLS_DIR}/library/gcm.c"
    "${COGITOR_MBEDTLS_DIR}/library/md.c"
    "${COGITOR_MBEDTLS_DIR}/library/memory_buffer_alloc.c"
    "${COGITOR_MBEDTLS_DIR}/library/oid.c"
    "${COGITOR_MBEDTLS_DIR}/library/pem.c"
    "${COGITOR_MBEDTLS_DIR}/library/pk.c"
    "${COGITOR_MBEDTLS_DIR}/library/pk_ecc.c"
    "${COGITOR_MBEDTLS_DIR}/library/pk_wrap.c"
    "${COGITOR_MBEDTLS_DIR}/library/pkparse.c"
    "${COGITOR_MBEDTLS_DIR}/library/platform.c"
    "${COGITOR_MBEDTLS_DIR}/library/platform_util.c"
    "${COGITOR_MBEDTLS_DIR}/library/sha256.c"
    "${COGITOR_MBEDTLS_DIR}/library/ssl_ciphersuites.c"
    "${COGITOR_MBEDTLS_DIR}/library/ssl_client.c"
    "${COGITOR_MBEDTLS_DIR}/library/ssl_msg.c"
    "${COGITOR_MBEDTLS_DIR}/library/ssl_tls.c"
    "${COGITOR_MBEDTLS_DIR}/library/ssl_tls12_client.c"
    "${COGITOR_MBEDTLS_DIR}/library/x509.c"
    "${COGITOR_MBEDTLS_DIR}/library/x509_crt.c")
target_include_directories(cogitor_example_mbedtls SYSTEM PUBLIC
    "${_board_include}"
    "${COGITOR_MBEDTLS_DIR}/include"
    "${COGITOR_MBEDTLS_DIR}/library")
# PUBLIC on purpose: hal::mbedtls::TlsStream inside the SDK port compiles the same
# headers, and a mismatched config is an ABI break, not a warning.
# The file name is unique because mbedTLS includes MBEDTLS_CONFIG_FILE with quotes:
# a plain "mbedtls_config.h" is matched by the vendor's own
# include/mbedtls/mbedtls_config.h first, which silently replaces this config with
# the full desktop one whenever the tree has not been trimmed.
target_compile_definitions(cogitor_example_mbedtls PUBLIC
    MBEDTLS_CONFIG_FILE="cogitor_mbedtls_config.h")
target_compile_options(cogitor_example_mbedtls PRIVATE
    -w -ffunction-sections -fdata-sections)

# ---- the SDK, configured as above ---------------------------------------
set(COGITOR_FREERTOS_INCLUDE_DIRS
    "${_board_include};${COGITOR_FREERTOS_DIR}/include;${_freertos_port}"
    CACHE STRING "FreeRTOS include dirs for the SDK port" FORCE)
set(COGITOR_STM32_LWIP_INCLUDE_DIRS
    "${_board_include};${COGITOR_LWIP_DIR}/src/include;${COGITOR_LWIP_DIR}/contrib/ports/freertos/include"
    CACHE STRING "lwIP include dirs for the SDK port" FORCE)
set(COGITOR_MBEDTLS_INCLUDE_DIRS
    "${COGITOR_MBEDTLS_DIR}/include;${COGITOR_MBEDTLS_DIR}/library"
    CACHE STRING "mbedTLS include dirs for the SDK port" FORCE)
set(COGITOR_MBEDTLS_LIBRARIES cogitor_example_mbedtls
    CACHE STRING "mbedTLS target linked by the SDK port" FORCE)

add_subdirectory("${COGITOR_SDK_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/sdk")

# ---- firmware -----------------------------------------------------------
add_executable(netbridge_stm32
    main.cpp
    board/board.cpp
    board/mbedtls_port.cpp
    board/startup_h743.c
    iot/identity.cpp
    iot/telemetry.cpp
    net/tcp_listener.cpp
    web/status_page.cpp
    web/web_routes.cpp)
set_target_properties(netbridge_stm32 PROPERTIES SUFFIX ".elf")

target_include_directories(netbridge_stm32 PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/.."
    "${CMAKE_CURRENT_BINARY_DIR}"
    "${_board_include}")
# The board layer is register-level, so it needs the device header the same way
# the SDK port does. It is not exposed through cogitor::port_stm32 on purpose:
# a product should decide for itself which CMSIS tree it compiles against.
target_include_directories(netbridge_stm32 SYSTEM PRIVATE
    "${COGITOR_STM32_CMSIS_INCLUDE_DIRS}")
target_compile_definitions(netbridge_stm32 PRIVATE STM32H743xx)

# Which physical link the bridge hangs off, reported as a device attribute. Read
# back from the netbridge integration instead of a second example-level switch:
# two knobs that can disagree would make the attribute a guess.
if(NETLINK_TRANSPORT STREQUAL "spi")
    set(_cogitor_example_netlink "spi2")
else()
    set(_cogitor_example_netlink "usart3")
endif()
target_compile_definitions(netbridge_stm32 PRIVATE
    COGITOR_EXAMPLE_NETLINK="${_cogitor_example_netlink}")

target_link_libraries(netbridge_stm32 PRIVATE
    cogitor::app
    cogitor::extensions
    cogitor::http
    cogitor::netbridge_stm32
    cogitor::port_stm32
    cogitor_example_lwip)

target_compile_options(netbridge_stm32 PRIVATE
    -g3 -ffunction-sections -fdata-sections
    $<$<COMPILE_LANGUAGE:C>:-Wall -Wextra>
    $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -fno-exceptions -fno-rtti
       -fno-threadsafe-statics>)

target_link_options(netbridge_stm32 PRIVATE
    "-T${CMAKE_CURRENT_SOURCE_DIR}/board/STM32H743VI.ld"
    -nostartfiles
    -specs=nano.specs
    -specs=nosys.specs
    -Wl,--gc-sections
    -Wl,--print-memory-usage
    "-Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/netbridge_stm32.map")
set_property(TARGET netbridge_stm32 APPEND PROPERTY
    LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/board/STM32H743VI.ld")

# ---- how the node finds the platform ------------------------------------
# Everything below is a string so an empty value means "not configured" and
# main.cpp can refuse to connect instead of dialling a placeholder host.
set(COGITOR_EXAMPLE_HOST "" CACHE STRING "platform MQTT host, e.g. iot.example.test")
set(COGITOR_EXAMPLE_PORT "8883" CACHE STRING "platform MQTT TLS port")
set(COGITOR_EXAMPLE_PRODUCT_ID "" CACHE STRING "product the device is registered under")
set(COGITOR_EXAMPLE_DEVICE_ID "" CACHE STRING "device id inside that product")
set(COGITOR_EXAMPLE_ACCESS_TOKEN "" CACHE STRING "device access token (secret)")
set(COGITOR_EXAMPLE_FW_VERSION "1.0.0" CACHE STRING "firmware version reported to the platform")
set(COGITOR_EXAMPLE_WIFI_SSID "" CACHE STRING "ESP32 bridge Wi-Fi SSID")
set(COGITOR_EXAMPLE_WIFI_PASSWORD "" CACHE STRING "ESP32 bridge Wi-Fi password (secret)")
set(COGITOR_EXAMPLE_HTTP_PORT "80" CACHE STRING "port of the on-board status page")
set(COGITOR_EXAMPLE_CA_FILE "" CACHE FILEPATH
    "PEM file with the CA that signed the platform certificate")

# Secrets come from the environment in CI; a cache entry lands in CMakeCache.txt,
# which is why the build directory stays out of git.
foreach(_var IN ITEMS COGITOR_EXAMPLE_HOST COGITOR_EXAMPLE_PORT
                     COGITOR_EXAMPLE_PRODUCT_ID COGITOR_EXAMPLE_DEVICE_ID
                     COGITOR_EXAMPLE_ACCESS_TOKEN COGITOR_EXAMPLE_FW_VERSION
                     COGITOR_EXAMPLE_WIFI_SSID COGITOR_EXAMPLE_WIFI_PASSWORD
                     COGITOR_EXAMPLE_HTTP_PORT COGITOR_EXAMPLE_CA_FILE)
    if("${${_var}}" STREQUAL "" AND NOT "$ENV{${_var}}" STREQUAL "")
        set(${_var} "$ENV{${_var}}")
    endif()
endforeach()

if(COGITOR_EXAMPLE_CA_FILE)
    if(NOT EXISTS "${COGITOR_EXAMPLE_CA_FILE}")
        message(FATAL_ERROR "COGITOR_EXAMPLE_CA_FILE='${COGITOR_EXAMPLE_CA_FILE}' not found")
    endif()
    file(READ "${COGITOR_EXAMPLE_CA_FILE}" _cogitor_example_ca_pem)
    string(APPEND _cogitor_example_ca_pem "\n")
    # A raw string keeps the PEM readable in the preprocessor output and needs no
    # escaping; base64 certificate text cannot contain the )CA_PEM) delimiter.
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/platform_ca_pem.h"
         "#pragma once\n"
         "#define COGITOR_EXAMPLE_CA_PEM R\"CA_PEM(${_cogitor_example_ca_pem})CA_PEM\"\n")
endif()

foreach(_str IN ITEMS COGITOR_EXAMPLE_HOST COGITOR_EXAMPLE_PRODUCT_ID
                     COGITOR_EXAMPLE_DEVICE_ID COGITOR_EXAMPLE_ACCESS_TOKEN
                     COGITOR_EXAMPLE_FW_VERSION COGITOR_EXAMPLE_WIFI_SSID
                     COGITOR_EXAMPLE_WIFI_PASSWORD)
    target_compile_definitions(netbridge_stm32 PRIVATE ${_str}="${${_str}}")
endforeach()
foreach(_num IN ITEMS COGITOR_EXAMPLE_PORT COGITOR_EXAMPLE_HTTP_PORT)
    if(NOT "${${_num}}" MATCHES "^[0-9]+$")
        message(FATAL_ERROR "${_num}='${${_num}}' is not a number")
    endif()
    target_compile_definitions(netbridge_stm32 PRIVATE ${_num}=${${_num}})
endforeach()

if(COGITOR_EXAMPLE_HOST STREQUAL "")
    message(WARNING
        "COGITOR_EXAMPLE_HOST is empty: the firmware will build and serve its status "
        "page, then log that no platform is configured. Set host, product, device, "
        "token and COGITOR_EXAMPLE_CA_FILE for a working uplink.")
endif()

if(CMAKE_SIZE)
    add_custom_command(TARGET netbridge_stm32 POST_BUILD
        COMMAND "${CMAKE_SIZE}" "$<TARGET_FILE:netbridge_stm32>")
endif()
if(CMAKE_OBJCOPY)
    add_custom_command(TARGET netbridge_stm32 POST_BUILD
        COMMAND "${CMAKE_OBJCOPY}" -O binary "$<TARGET_FILE:netbridge_stm32>"
                "${CMAKE_CURRENT_BINARY_DIR}/netbridge_stm32.bin"
        COMMAND "${CMAKE_OBJCOPY}" -O ihex "$<TARGET_FILE:netbridge_stm32>"
                "${CMAKE_CURRENT_BINARY_DIR}/netbridge_stm32.hex")
endif()

# ---- flashing -----------------------------------------------------------
# `flash` writes only what the image covers, and the linker script caps FLASH at
# 1920 KiB so the image can never reach 0x081E0000, where the device certificate
# and provisioning config live. A full-chip erase would destroy them, so there is
# deliberately no target that does one.
#
# The connect options are spelled out instead of left to defaults because that is
# what this board needs: on H743 + ST-Link V2 the shipped `reset_config srst_only`
# loses the access port during programming ("Fail reading CTRL/STAT register"), and
# `program <elf>` fails verification here, so the write goes through
# `flash write_image erase` on the .bin.
set(OPENOCD_PATH "" CACHE FILEPATH "OpenOCD executable, for the flash target")
if(NOT OPENOCD_PATH)
    find_program(OPENOCD_PATH NAMES openocd openocd.exe)
endif()
if(OPENOCD_PATH AND CMAKE_OBJCOPY)
    add_custom_target(flash
        COMMAND "${OPENOCD_PATH}"
                -f interface/stlink.cfg -f target/stm32h7x.cfg
                -c "adapter speed 240" -c "transport select swd"
                -c "reset_config none separate"
                -c "init; reset halt; flash write_image erase ${CMAKE_CURRENT_BINARY_DIR}/netbridge_stm32.bin 0x08000000; reset run; shutdown"
        DEPENDS netbridge_stm32
        USES_TERMINAL)
endif()
