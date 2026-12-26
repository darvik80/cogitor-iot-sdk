idf_component_register(
    SRCS
        "../../../../src/core/loop.cpp"
        "../../../../src/core/json.cpp"
        "../../../../src/core/sha256.cpp"
    INCLUDE_DIRS "../../../../include"
)
target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_20)
target_compile_options(${COMPONENT_LIB} PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions>
    $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>
    $<$<COMPILE_LANGUAGE:CXX>:-fno-threadsafe-statics>)
