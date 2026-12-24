if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "ports/linux is a Linux-only HAL port")
endif()

find_package(Threads REQUIRED)

add_library(cogitor_port_linux STATIC
    src/loop_hooks.cpp
    src/system.cpp
    src/storage.cpp
    src/stream.cpp
    src/gpio.cpp
    src/uart.cpp)
add_library(cogitor::port_linux ALIAS cogitor_port_linux)
target_include_directories(cogitor_port_linux PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_link_libraries(cogitor_port_linux PUBLIC cogitor::hal Threads::Threads)
target_compile_options(cogitor_port_linux PRIVATE ${COGITOR_EMBEDDED_FLAGS})
cogitor_configure_target(cogitor_port_linux)
