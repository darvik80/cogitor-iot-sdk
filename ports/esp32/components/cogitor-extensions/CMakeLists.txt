if(CONFIG_COGITOR_EXTRA_EXTENSIONS)
    idf_component_register(
        SRCS "../../../../src/extensions/extension_service.cpp"
        INCLUDE_DIRS "../../../../include"
        REQUIRES cogitor-core cogitor-iot
    )
    target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_20)
    target_compile_options(${COMPONENT_LIB} PRIVATE
        $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions>
        $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>
        $<$<COMPILE_LANGUAGE:CXX>:-fno-threadsafe-statics>)
else()
    idf_component_register(INCLUDE_DIRS "../../../../include")
endif()
