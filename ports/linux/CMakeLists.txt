if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "ports/linux is a Linux-only HAL port")
endif()

find_package(Threads REQUIRED)

add_library(cogitor_port_linux STATIC
    src/loop_hooks.cpp
    src/system.cpp
    src/mem.cpp
    src/storage.cpp
    src/stream.cpp
    src/udp_datagram.cpp
    src/gpio.cpp
    src/uart.cpp
    src/pwm_encoder.cpp
    src/spi_i2c.cpp)
add_library(cogitor::port_linux ALIAS cogitor_port_linux)
target_include_directories(cogitor_port_linux PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_link_libraries(cogitor_port_linux PUBLIC cogitor::hal Threads::Threads)
target_compile_options(cogitor_port_linux PRIVATE ${COGITOR_EMBEDDED_FLAGS})
cogitor_configure_target(cogitor_port_linux)

if(COGITOR_ENABLE_DTLS)
    if(NOT COGITOR_MBEDTLS_INCLUDE_DIRS)
        message(FATAL_ERROR "COGITOR_MBEDTLS_INCLUDE_DIRS is required with COGITOR_ENABLE_DTLS=ON")
    endif()
    target_sources(cogitor_port_linux PRIVATE
        ${CMAKE_SOURCE_DIR}/ports/esp32/components/cogitor-esp32/src/mbedtls_dtls.cpp)
    target_include_directories(cogitor_port_linux SYSTEM PRIVATE ${COGITOR_MBEDTLS_INCLUDE_DIRS})
    if(COGITOR_MBEDTLS_LIBRARIES)
        target_link_libraries(cogitor_port_linux PUBLIC ${COGITOR_MBEDTLS_LIBRARIES})
    endif()
endif()
