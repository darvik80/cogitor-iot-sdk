add_library(cogitor_port_host STATIC
    src/loop_hooks.cpp
    src/system.cpp
    src/storage.cpp
    src/tcp_stream.cpp
    src/gpio_uart.cpp)
add_library(cogitor::port_host ALIAS cogitor_port_host)
target_include_directories(cogitor_port_host PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_link_libraries(cogitor_port_host PUBLIC cogitor::hal)
target_compile_options(cogitor_port_host PRIVATE ${COGITOR_EMBEDDED_FLAGS})
cogitor_configure_target(cogitor_port_host)

if(WIN32)
    target_link_libraries(cogitor_port_host PUBLIC ws2_32)
elseif(UNIX)
    target_link_libraries(cogitor_port_host PUBLIC pthread)
endif()
