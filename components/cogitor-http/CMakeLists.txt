if(CONFIG_COGITOR_EXTRA_HTTP)
    idf_component_register(
        SRCS
            src/headers.cpp
            src/connection.cpp
            src/message.cpp
            src/client.cpp
            src/server.cpp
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
