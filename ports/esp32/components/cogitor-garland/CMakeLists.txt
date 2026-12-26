if(CONFIG_COGITOR_EXTRA_GARLAND)
    idf_component_register(
        SRCS
            "../../../../src/garland/effects.cpp"
            "../../../../src/garland/config_json.cpp"
            "../../../../src/garland/led_strip_service.cpp"
            "../../../../src/garland/garland_service.cpp"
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
