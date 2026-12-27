set(cogitor_app_srcs
    "../../../../src/app/iot_service.cpp"
    "../../../../src/app/metrics_service.cpp"
    "../../../../src/app/motor_service.cpp")
set(cogitor_app_reqs cogitor-core cogitor-iot cogitor-motor)
if(CONFIG_COGITOR_EXTRA_OTA)
    list(APPEND cogitor_app_srcs "../../../../src/app/ota_service.cpp")
    list(APPEND cogitor_app_reqs cogitor-ota)
endif()

idf_component_register(
    SRCS ${cogitor_app_srcs}
    INCLUDE_DIRS "../../../../include"
    REQUIRES ${cogitor_app_reqs}
)
target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_20)
target_compile_options(${COMPONENT_LIB} PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions>
    $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>
    $<$<COMPILE_LANGUAGE:CXX>:-fno-threadsafe-statics>)
