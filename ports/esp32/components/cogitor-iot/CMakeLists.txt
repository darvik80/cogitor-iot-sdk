idf_component_register(
    SRCS
        "../../../../src/iot/coap_transport.cpp"
        "../../../../src/iot/mqtt_transport.cpp"
        "../../../../src/iot/session.cpp"
    INCLUDE_DIRS "../../../../include"
    REQUIRES cogitor-core cogitor-mqtt cogitor-coap
)
target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_20)
target_compile_options(${COMPONENT_LIB} PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions>
    $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>
    $<$<COMPILE_LANGUAGE:CXX>:-fno-threadsafe-statics>)
