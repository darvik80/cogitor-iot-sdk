idf_component_register(
    SRCS
        "../../../../src/app/iot_service.cpp"
        "../../../../src/app/metrics_service.cpp"
        "../../../../src/app/motor_service.cpp"
    INCLUDE_DIRS "../../../../include"
    REQUIRES cogitor-core cogitor-iot cogitor-motor
)
target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_20)
target_compile_options(${COMPONENT_LIB} PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions>
    $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>
    $<$<COMPILE_LANGUAGE:CXX>:-fno-threadsafe-statics>)
