# Live platform checks are manual tools, not ctest cases: they need network
# access and take device credentials from the environment only.
add_executable(cogitor_coap_live coap_live_check.cpp)
target_link_libraries(cogitor_coap_live PRIVATE
    cogitor::iot
    cogitor::port_host)
if(COGITOR_ENABLE_DTLS)
    target_compile_definitions(cogitor_coap_live PRIVATE COGITOR_LIVE_HAVE_DTLS=1)
endif()
cogitor_configure_target(cogitor_coap_live)
