# The CA bundle is needed by the MQTT/TLS transport and by the HTTPS firmware
# download; the CoAP transport itself uses DTLS or a token.
set(cogitor_garland_embed "")
if(CONFIG_COGITOR_GARLAND_TRANSPORT_MQTT OR CONFIG_COGITOR_EXTRA_OTA)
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
        cogitor-http
        cogitor-ota
        esp_timer
        esp_app_format
        nvs_flash)
