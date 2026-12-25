# STM32 glue between cogitor::app::IotService and netbridge.
# Requires the STM32 port with FreeRTOS and socket-capable lwIP (NO_SYS=0).

if(NOT COGITOR_NETBRIDGE_DIR)
    message(FATAL_ERROR "COGITOR_NETBRIDGE_DIR is required for COGITOR_NETBRIDGE_STM32=ON")
endif()
set(_cogitor_netbridge_root "${COGITOR_NETBRIDGE_DIR}")

if(NOT COGITOR_PORT_STM32)
    message(FATAL_ERROR "COGITOR_NETBRIDGE_STM32 requires COGITOR_PORT_STM32=ON")
endif()
if(NOT COGITOR_STM32_FREERTOS)
    message(FATAL_ERROR "COGITOR_NETBRIDGE_STM32 requires COGITOR_STM32_FREERTOS=ON")
endif()
if(NOT COGITOR_STM32_LWIP_SOCKETS)
    message(FATAL_ERROR "COGITOR_NETBRIDGE_STM32 requires COGITOR_STM32_LWIP_SOCKETS=ON")
endif()

if(COGITOR_STM32_MCU STREQUAL "H743")
    set(_cogitor_netbridge_mcu_def STM32H743xx)
elseif(COGITOR_STM32_MCU STREQUAL "F407")
    set(_cogitor_netbridge_mcu_def STM32F4XX)
else()
    message(FATAL_ERROR "Unsupported COGITOR_STM32_MCU='${COGITOR_STM32_MCU}' (expected H743 or F407)")
endif()

set(NETLINK_TRANSPORT "uart" CACHE STRING
    "netlink physical link: uart (USART3) or spi (SPI2 slave)")
if(NOT NETLINK_TRANSPORT MATCHES "^(uart|spi)$")
    message(FATAL_ERROR "NETLINK_TRANSPORT must be uart or spi")
endif()

set(_cogitor_netbridge_sources
    src/netbridge_stm32.cpp
    src/shims.cpp
    "${_cogitor_netbridge_root}/hosts/stm32/net/net_link.cpp"
    "${_cogitor_netbridge_root}/proto/netlink/net_link_codec.cpp")

if(NETLINK_TRANSPORT STREQUAL "spi")
    list(APPEND _cogitor_netbridge_sources
        "${_cogitor_netbridge_root}/hosts/stm32/net/net_link_spi.cpp")
    set(NETLINK_SPI_CLOCK_HZ "5000000" CACHE STRING
        "SPI SCK Hz; must match the bridge NETLINK_SPI_CLOCK_HZ")
else()
    list(APPEND _cogitor_netbridge_sources
        "${_cogitor_netbridge_root}/hosts/stm32/net/net_link_uart.cpp")
endif()

add_library(cogitor_netbridge_stm32 STATIC ${_cogitor_netbridge_sources})
add_library(cogitor::netbridge_stm32 ALIAS cogitor_netbridge_stm32)

target_include_directories(cogitor_netbridge_stm32 PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_include_directories(cogitor_netbridge_stm32 PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/shims"
    "${_cogitor_netbridge_root}/hosts/stm32"
    "${_cogitor_netbridge_root}/proto")
target_include_directories(cogitor_netbridge_stm32 SYSTEM PRIVATE
    ${COGITOR_STM32_CMSIS_INCLUDE_DIRS}
    ${COGITOR_FREERTOS_INCLUDE_DIRS}
    ${COGITOR_STM32_LWIP_INCLUDE_DIRS})

target_link_libraries(cogitor_netbridge_stm32 PUBLIC
    cogitor::app cogitor::port_stm32)

target_compile_definitions(cogitor_netbridge_stm32 PRIVATE
    ${_cogitor_netbridge_mcu_def})
if(NETLINK_TRANSPORT STREQUAL "spi")
    target_compile_definitions(cogitor_netbridge_stm32 PRIVATE
        NETLINK_TRANSPORT_SPI=1
        NETLINK_SPI_CLOCK_HZ=${NETLINK_SPI_CLOCK_HZ})
else()
    target_compile_definitions(cogitor_netbridge_stm32 PRIVATE
        NETLINK_TRANSPORT_SPI=0)
endif()

target_compile_options(cogitor_netbridge_stm32 PRIVATE ${COGITOR_EMBEDDED_FLAGS})
cogitor_configure_target(cogitor_netbridge_stm32)
