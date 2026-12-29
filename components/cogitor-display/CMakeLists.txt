if(CONFIG_COGITOR_EXTRA_DISPLAY)
    idf_component_register(
        SRCS
            src/lcd.cpp
            src/font8x8.cpp
        REQUIRES cogitor-core
    )
    target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_20)
    target_compile_options(${COMPONENT_LIB} PRIVATE
        $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions>
        $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>
        $<$<COMPILE_LANGUAGE:CXX>:-fno-threadsafe-statics>)
else()
    idf_component_register(REQUIRES cogitor-core)
endif()
