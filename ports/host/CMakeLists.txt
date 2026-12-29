add_library(cogitor_port_host STATIC
    src/loop_hooks.cpp
    src/system.cpp
    src/mem.cpp
    src/storage.cpp
    src/block_device.cpp
    src/tcp_stream.cpp
    src/udp_datagram.cpp
    src/gpio_uart.cpp
    src/bus.cpp
    src/netlink.cpp
    src/led_strip.cpp)
add_library(cogitor::port_host ALIAS cogitor_port_host)
target_include_directories(cogitor_port_host PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_link_libraries(cogitor_port_host PUBLIC cogitor::hal)
target_compile_options(cogitor_port_host PRIVATE ${COGITOR_EMBEDDED_FLAGS})
cogitor_configure_target(cogitor_port_host)

if(COGITOR_ENABLE_DTLS)
    if(NOT COGITOR_MBEDTLS_INCLUDE_DIRS)
        message(FATAL_ERROR "COGITOR_MBEDTLS_INCLUDE_DIRS is required with COGITOR_ENABLE_DTLS=ON")
    endif()
    target_sources(cogitor_port_host PRIVATE
        ${CMAKE_SOURCE_DIR}/ports/esp32/components/cogitor-esp32/src/mbedtls_dtls.cpp)
    target_include_directories(cogitor_port_host SYSTEM PRIVATE ${COGITOR_MBEDTLS_INCLUDE_DIRS})
    if(COGITOR_MBEDTLS_LIBRARIES)
        target_link_libraries(cogitor_port_host PUBLIC ${COGITOR_MBEDTLS_LIBRARIES})
    endif()
endif()

if(WIN32)
    target_link_libraries(cogitor_port_host PUBLIC ws2_32)
elseif(UNIX)
    target_link_libraries(cogitor_port_host PUBLIC pthread)
endif()
