set(cogitor_app_srcs
    src/iot_service.cpp
    src/metrics_service.cpp
    src/motor_service.cpp
    src/ota_service.cpp)

idf_component_register(
    SRCS ${cogitor_app_srcs}
    REQUIRES cogitor-core cogitor-iot cogitor-motor cogitor-ota
)
target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_20)
target_compile_options(${COMPONENT_LIB} PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions>
    $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>
    $<$<COMPILE_LANGUAGE:CXX>:-fno-threadsafe-statics>)
