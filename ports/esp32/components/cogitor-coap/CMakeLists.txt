idf_component_register(
    SRCS
        "../../../../src/proto/coap/codec.cpp"
        "../../../../src/proto/coap/client.cpp"
    INCLUDE_DIRS "../../../../include"
    REQUIRES cogitor-core
)
target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_20)
target_compile_options(${COMPONENT_LIB} PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions>
    $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>
    $<$<COMPILE_LANGUAGE:CXX>:-fno-threadsafe-statics>)
