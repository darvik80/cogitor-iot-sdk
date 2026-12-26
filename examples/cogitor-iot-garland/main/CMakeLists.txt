idf_component_register(
    SRCS "main.cpp"
    INCLUDE_DIRS ""
    EMBED_TXTFILES "certs/cogitor_ca.pem"
    REQUIRES
        cogitor-core
        cogitor-iot
        cogitor-app
        cogitor-garland
        cogitor-extensions
        cogitor-esp32
        cogitor-fs
        nvs_flash)
