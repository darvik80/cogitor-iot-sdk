if(CONFIG_COGITOR_EXTRA_GARLAND)
    idf_component_register(
        SRCS
            src/effects.cpp
            src/config_json.cpp
            src/led_strip_service.cpp
            src/garland_service.cpp
        REQUIRES cogitor-core cogitor-iot
    )
    target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_20)
    target_compile_options(${COMPONENT_LIB} PRIVATE
        $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions>
        $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>
        $<$<COMPILE_LANGUAGE:CXX>:-fno-threadsafe-statics>)
else()
    idf_component_register(REQUIRES cogitor-core cogitor-iot)
endif()
