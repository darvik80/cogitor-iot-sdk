if(CONFIG_COGITOR_EXTRA_WS)
    idf_component_register(
        SRCS
            "../../../../src/ws/base64.cpp"
            "../../../../src/ws/sha1.cpp"
            "../../../../src/ws/utf8.cpp"
            "../../../../src/ws/authority.cpp"
            "../../../../src/ws/handshake.cpp"
            "../../../../src/ws/connection.cpp"
            "../../../../src/ws/client.cpp"
            "../../../../src/ws/server.cpp"
            "../../../../src/sse/parser.cpp"
            "../../../../src/sse/writer.cpp"
            "../../../../src/sse/client.cpp"
        INCLUDE_DIRS "../../../../include"
        REQUIRES cogitor-core cogitor-http
    )
    target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_20)
    target_compile_options(${COMPONENT_LIB} PRIVATE
        $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions>
        $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>
        $<$<COMPILE_LANGUAGE:CXX>:-fno-threadsafe-statics>)
else()
    idf_component_register(INCLUDE_DIRS "../../../../include")
endif()
