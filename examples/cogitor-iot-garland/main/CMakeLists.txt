# The pinned CA bundle is used by both TLS streams: the MQTT broker connection
# and the HTTPS firmware download.
set(cogitor_garland_embed "certs/cogitor_ca.pem")
# A private platform (bench instance, own root CA) is trusted by dropping an
# untracked local_ca.pem next to the pinned bundle: the embedded file then
# holds both roots, so one binary serves either platform. The symbol name
# comes from the base name, so the generated bundle stays cogitor_ca.pem.
set(cogitor_garland_local_ca "${CMAKE_CURRENT_SOURCE_DIR}/certs/local_ca.pem")
if(EXISTS "${cogitor_garland_local_ca}")
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/certs/cogitor_ca.pem" cogitor_garland_ca_pinned)
    file(READ "${cogitor_garland_local_ca}" cogitor_garland_ca_local)
    set(cogitor_garland_bundle "${CMAKE_CURRENT_BINARY_DIR}/cogitor_ca.pem")
    file(GENERATE OUTPUT "${cogitor_garland_bundle}"
         CONTENT "${cogitor_garland_ca_pinned}\n${cogitor_garland_ca_local}\n")
    set(cogitor_garland_embed "${cogitor_garland_bundle}")
endif()

idf_component_register(
    SRCS "main.cpp" "garland_app.cpp"
    INCLUDE_DIRS ""
    EMBED_TXTFILES ${cogitor_garland_embed}
    REQUIRES
        cogitor-core
        cogitor-iot
        cogitor-app
        cogitor-garland
        cogitor-extensions
        cogitor-esp32
        cogitor-fs
        cogitor-http
        cogitor-ota
        esp_timer
        esp_app_format
        nvs_flash)
