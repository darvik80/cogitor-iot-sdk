# The CA bundle is only needed by the MQTT/TLS transport.
set(cogitor_garland_embed "")
if(CONFIG_COGITOR_GARLAND_TRANSPORT_MQTT)
    set(cogitor_garland_embed "certs/cogitor_ca.pem")
endif()

idf_component_register(
    SRCS "main.cpp"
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
        esp_timer
        esp_app_format
        nvs_flash)
