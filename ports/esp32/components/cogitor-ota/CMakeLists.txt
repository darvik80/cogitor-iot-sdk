if(CONFIG_COGITOR_EXTRA_OTA)
    set(_cogitor_ota_srcs
        "../../../../src/ota/manifest.cpp"
        "../../../../src/ota/target.cpp"
        "../../../../src/ota/updater.cpp")
    set(_cogitor_ota_reqs cogitor-core)
    if(CONFIG_COGITOR_EXTRA_HTTP)
        list(APPEND _cogitor_ota_srcs "../../../../src/ota/http_downloader.cpp")
        list(APPEND _cogitor_ota_reqs cogitor-http)
    endif()
    idf_component_register(
        SRCS ${_cogitor_ota_srcs}
        INCLUDE_DIRS "../../../../include"
        REQUIRES ${_cogitor_ota_reqs}
    )
    if(CONFIG_COGITOR_EXTRA_HTTP)
        target_compile_definitions(${COMPONENT_LIB} PUBLIC COGITOR_OTA_HAVE_HTTP=1)
    endif()
    target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_20)
    target_compile_options(${COMPONENT_LIB} PRIVATE
        $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions>
        $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>
        $<$<COMPILE_LANGUAGE:CXX>:-fno-threadsafe-statics>)
else()
    idf_component_register(INCLUDE_DIRS "../../../../include")
endif()
