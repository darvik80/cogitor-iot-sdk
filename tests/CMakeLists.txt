find_package(Threads REQUIRED)

# ---- Header self-containment checks ---------------------------------------
set(COGITOR_HDR_CHECK_DIR "${CMAKE_CURRENT_BINARY_DIR}/header_checks")
file(MAKE_DIRECTORY "${COGITOR_HDR_CHECK_DIR}")

function(cogitor_make_header_checks out_var include_root prefix)
    set(srcs "")
    foreach(hdr IN LISTS ARGN)
        file(RELATIVE_PATH rel "${include_root}" "${hdr}")
        string(REGEX REPLACE "[^A-Za-z0-9]" "_" sym "${prefix}${rel}")
        set(src "${COGITOR_HDR_CHECK_DIR}/check_${sym}.cpp")
        file(WRITE "${src}" "#include \"${rel}\"\n")
        list(APPEND srcs "${src}")
    endforeach()
    set(${out_var} "${srcs}" PARENT_SCOPE)
endfunction()

file(GLOB_RECURSE COGITOR_PUBLIC_HEADERS
    "${CMAKE_SOURCE_DIR}/ports/esp32/components/cogitor-core/include/cogitor/*.hpp")
cogitor_make_header_checks(COGITOR_HDR_CHECK_SOURCES
    "${CMAKE_SOURCE_DIR}/ports/esp32/components/cogitor-core/include" "" ${COGITOR_PUBLIC_HEADERS})

file(GLOB_RECURSE COGITOR_HOST_HEADERS
    "${CMAKE_SOURCE_DIR}/ports/host/include/cogitor/*.hpp")
cogitor_make_header_checks(COGITOR_HOST_HDR_CHECK_SOURCES
    "${CMAKE_SOURCE_DIR}/ports/host/include" "host_" ${COGITOR_HOST_HEADERS})

# Embedded port headers are self-contained and host-compilable, so validate them here too.
set(COGITOR_EMBEDDED_PORT_HDR_CHECK_SOURCES "")
foreach(port IN ITEMS stm32 esp32)
    if(port STREQUAL "esp32")
        set(_port_include_dir "${CMAKE_SOURCE_DIR}/ports/esp32/components/cogitor-esp32/include")
    else()
        set(_port_include_dir "${CMAKE_SOURCE_DIR}/ports/${port}/include")
    endif()
    file(GLOB_RECURSE port_headers
        "${_port_include_dir}/cogitor/*.hpp")
    cogitor_make_header_checks(port_hdr_sources
        "${_port_include_dir}" "${port}_" ${port_headers})
    list(APPEND COGITOR_EMBEDDED_PORT_HDR_CHECK_SOURCES ${port_hdr_sources})
endforeach()

# ---- Optional adapter test wiring ------------------------------------------
set(COGITOR_ADAPTER_TEST_SOURCES "")
set(COGITOR_ADAPTER_TEST_LIBS "")
set(COGITOR_ADAPTER_TEST_DEFS "")
if(TARGET cogitor::adapter_alicloud)
    list(APPEND COGITOR_ADAPTER_TEST_SOURCES test_alicloud.cpp)
    list(APPEND COGITOR_ADAPTER_TEST_LIBS cogitor::adapter_alicloud)
    list(APPEND COGITOR_ADAPTER_TEST_DEFS COGITOR_TEST_ALICLOUD=1)
endif()
if(TARGET cogitor::adapter_thingsboard)
    list(APPEND COGITOR_ADAPTER_TEST_SOURCES test_thingsboard.cpp)
    list(APPEND COGITOR_ADAPTER_TEST_LIBS cogitor::adapter_thingsboard)
    list(APPEND COGITOR_ADAPTER_TEST_DEFS COGITOR_TEST_THINGSBOARD=1)
endif()

set(COGITOR_EXTRA_TEST_SOURCES "")
set(COGITOR_EXTRA_TEST_LIBS "")
set(COGITOR_EXTRA_TEST_DEFS "")
set(COGITOR_EXTRA_TEST_INCLUDES "")
if(TARGET cogitor::http)
    list(APPEND COGITOR_EXTRA_TEST_LIBS cogitor::http)
    list(APPEND COGITOR_EXTRA_TEST_DEFS COGITOR_TEST_HTTP=1)
    list(APPEND COGITOR_EXTRA_TEST_SOURCES test_http.cpp)
    # The STM32 example's web layer is board-free by design: the renderer takes a
    # struct and the routes take hal::Stream, so the firmware's status page is
    # tested here instead of on hardware that may not be attached.
    list(APPEND COGITOR_EXTRA_TEST_SOURCES
        test_stm32_web.cpp
        test_stm32_log_ring.cpp
        "${CMAKE_SOURCE_DIR}/examples/netbridge/stm32/web/status_page.cpp"
        "${CMAKE_SOURCE_DIR}/examples/netbridge/stm32/web/web_routes.cpp")
    list(APPEND COGITOR_EXTRA_TEST_INCLUDES "${CMAKE_SOURCE_DIR}/examples/netbridge/stm32")
endif()
# The example's platform-visible surface: a MetricsSource and the reported-attribute
# document, both plain data in and JSON out, so the frame the broker receives is
# pinned without a board attached.
list(APPEND COGITOR_EXTRA_TEST_SOURCES
    test_stm32_telemetry.cpp
    test_stm32_identity.cpp
    "${CMAKE_SOURCE_DIR}/examples/netbridge/stm32/iot/telemetry.cpp"
    "${CMAKE_SOURCE_DIR}/examples/netbridge/stm32/iot/identity.cpp")
list(APPEND COGITOR_EXTRA_TEST_INCLUDES "${CMAKE_SOURCE_DIR}/examples/netbridge/stm32")
if(TARGET cogitor::ota)
    list(APPEND COGITOR_EXTRA_TEST_SOURCES test_ota.cpp)
    list(APPEND COGITOR_EXTRA_TEST_LIBS cogitor::ota)
    list(APPEND COGITOR_EXTRA_TEST_DEFS COGITOR_TEST_OTA=1)
endif()
if(TARGET cogitor::ws)
    list(APPEND COGITOR_EXTRA_TEST_SOURCES test_ws.cpp)
    list(APPEND COGITOR_EXTRA_TEST_LIBS cogitor::ws)
    list(APPEND COGITOR_EXTRA_TEST_DEFS COGITOR_TEST_WS=1)
endif()
if(TARGET cogitor::garland)
    list(APPEND COGITOR_EXTRA_TEST_SOURCES test_garland.cpp)
    list(APPEND COGITOR_EXTRA_TEST_LIBS cogitor::garland)
    list(APPEND COGITOR_EXTRA_TEST_DEFS COGITOR_TEST_GARLAND=1)
endif()
if(TARGET cogitor::display)
    list(APPEND COGITOR_EXTRA_TEST_SOURCES test_display.cpp)
    list(APPEND COGITOR_EXTRA_TEST_LIBS cogitor::display)
    list(APPEND COGITOR_EXTRA_TEST_DEFS COGITOR_TEST_DISPLAY=1)
endif()
if(TARGET cogitor::extensions)
    list(APPEND COGITOR_EXTRA_TEST_SOURCES test_extensions.cpp)
    list(APPEND COGITOR_EXTRA_TEST_LIBS cogitor::extensions)
    list(APPEND COGITOR_EXTRA_TEST_DEFS COGITOR_TEST_EXTENSIONS=1)
endif()

# ---- Host (desktop) port tests --------------------------------------------
add_executable(cogitor_tests
    test_main.cpp
    test_core.cpp
    test_loop.cpp
    test_json.cpp
    test_host.cpp
    test_mem.cpp
    test_bus.cpp
    test_netlink.cpp
    test_coap.cpp
    test_state_machine.cpp
    test_mqtt.cpp
    test_session.cpp
    test_iot_service.cpp
    test_metrics.cpp
    test_motor.cpp
    test_fs.cpp
    ${COGITOR_ADAPTER_TEST_SOURCES}
    ${COGITOR_EXTRA_TEST_SOURCES}
    ${COGITOR_HDR_CHECK_SOURCES}
    ${COGITOR_HOST_HDR_CHECK_SOURCES}
    ${COGITOR_EMBEDDED_PORT_HDR_CHECK_SOURCES})
target_include_directories(cogitor_tests PRIVATE
    "${CMAKE_SOURCE_DIR}/ports/stm32/include"
    "${CMAKE_SOURCE_DIR}/ports/esp32/components/cogitor-esp32/include"
    ${COGITOR_EXTRA_TEST_INCLUDES})
target_link_libraries(cogitor_tests PRIVATE
    cogitor::app
    cogitor::port_host
    cogitor::fs
    ${COGITOR_ADAPTER_TEST_LIBS}
    ${COGITOR_EXTRA_TEST_LIBS}
    Threads::Threads)
target_compile_definitions(cogitor_tests PRIVATE
    ${COGITOR_ADAPTER_TEST_DEFS} ${COGITOR_EXTRA_TEST_DEFS})
cogitor_configure_target(cogitor_tests)
add_test(NAME cogitor_tests COMMAND cogitor_tests)

find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
    add_test(NAME cogitor_flash_secure_tool
        COMMAND Python3::Interpreter
            "${CMAKE_SOURCE_DIR}/tests/test_cogitor_flash_secure.py")
endif()

# ---- Linux (Debian/Ubuntu/Raspberry Pi OS) port tests ----------------------
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    file(GLOB_RECURSE COGITOR_LINUX_HEADERS
        "${CMAKE_SOURCE_DIR}/ports/linux/include/cogitor/*.hpp")
    cogitor_make_header_checks(COGITOR_LINUX_HDR_CHECK_SOURCES
        "${CMAKE_SOURCE_DIR}/ports/linux/include" "linux_" ${COGITOR_LINUX_HEADERS})

    add_executable(cogitor_tests_linux
        test_main_linux.cpp
        test_core.cpp
        test_loop.cpp
        test_json.cpp
        test_linux.cpp
        test_netlink.cpp
        test_coap.cpp
        test_state_machine.cpp
        test_mqtt.cpp
        test_session.cpp
        test_iot_service.cpp
        test_metrics.cpp
        test_motor.cpp
        test_fs.cpp
        "${CMAKE_SOURCE_DIR}/ports/host/src/bus.cpp"
        "${CMAKE_SOURCE_DIR}/ports/host/src/block_device.cpp"
        "${CMAKE_SOURCE_DIR}/ports/host/src/led_strip.cpp"
        "${CMAKE_SOURCE_DIR}/ports/host/src/netlink.cpp"
        ${COGITOR_ADAPTER_TEST_SOURCES}
        ${COGITOR_EXTRA_TEST_SOURCES}
        ${COGITOR_HDR_CHECK_SOURCES}
        ${COGITOR_LINUX_HDR_CHECK_SOURCES}
        ${COGITOR_EMBEDDED_PORT_HDR_CHECK_SOURCES})
    target_include_directories(cogitor_tests_linux PRIVATE
        "${CMAKE_SOURCE_DIR}/ports/host/include"
        "${CMAKE_SOURCE_DIR}/ports/stm32/include"
        "${CMAKE_SOURCE_DIR}/ports/esp32/components/cogitor-esp32/include"
        ${COGITOR_EXTRA_TEST_INCLUDES})
    target_link_libraries(cogitor_tests_linux PRIVATE
        cogitor::app
        cogitor::port_linux
        cogitor::fs
        ${COGITOR_ADAPTER_TEST_LIBS}
        ${COGITOR_EXTRA_TEST_LIBS}
        Threads::Threads)
    target_compile_definitions(cogitor_tests_linux PRIVATE
        COGITOR_TEST_LINUX_PORT=1 ${COGITOR_ADAPTER_TEST_DEFS}
        ${COGITOR_EXTRA_TEST_DEFS})
    cogitor_configure_target(cogitor_tests_linux)
    add_test(NAME cogitor_tests_linux COMMAND cogitor_tests_linux)
endif()
