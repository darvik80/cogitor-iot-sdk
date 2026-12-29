idf_component_register(
    SRCS
        src/coap_transport.cpp
        src/mqtt_transport.cpp
        src/session.cpp
    REQUIRES cogitor-core cogitor-mqtt cogitor-coap
)
target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_20)
target_compile_options(${COMPONENT_LIB} PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions>
    $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>
    $<$<COMPILE_LANGUAGE:CXX>:-fno-threadsafe-statics>)
