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
    # WHOLE_ARCHIVE because the component archive is listed after cogitor-core and
    # cogitor-http in the executable link line, and its own objects only become
    # reachable from main on that last pass, so the linker never revisits the
    # providers for Sha256 or http::Client. Forcing the objects in at the first pass
    # leaves those references pending for the later archives, which resolve them.
    idf_component_register(
        SRCS ${_cogitor_ota_srcs}
        INCLUDE_DIRS "../../../../include"
        REQUIRES ${_cogitor_ota_reqs}
        WHOLE_ARCHIVE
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
